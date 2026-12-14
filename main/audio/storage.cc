#include "storage.h"

#include <algorithm>
#include <cstring>

const char* StorageStatusName(StorageStatus status) {
    switch (status) {
        case StorageStatus::kOk: return "ok";
        case StorageStatus::kNotMounted: return "not_mounted";
        case StorageStatus::kNoCard: return "no_card";
        case StorageStatus::kReadOnly: return "read_only";
        case StorageStatus::kNoSpace: return "no_space";
        case StorageStatus::kRemoved: return "removed";
        case StorageStatus::kIoError: return "io_error";
        case StorageStatus::kAlreadyMounted: return "already_mounted";
        case StorageStatus::kNotSupported: return "not_supported";
        case StorageStatus::kNotFound: return "not_found";
    }
    return "unknown";
}

// ---------------------------------------------------------------------------
// MemoryStorage / MemoryFile（测试替身 + 故障注入）
// ---------------------------------------------------------------------------

class MemoryFile : public StorageFile {
public:
    MemoryFile(MemoryStorage* storage, std::string path)
        : storage_(storage), path_(std::move(path)) {}

    size_t Write(const void* data, size_t len) override {
        if (!open_ || data == nullptr || len == 0) return 0;
        if (storage_->card_removed) { storage_->last_ = StorageStatus::kRemoved; return 0; }
        auto* buf = Find();
        if (buf == nullptr) { storage_->last_ = StorageStatus::kIoError; return 0; }
        const uint64_t growth = (pos_ + len > buf->size()) ? (pos_ + len - buf->size()) : 0;
        if (storage_->UsedBytes() + growth > storage_->capacity_bytes) {
            storage_->last_ = StorageStatus::kNoSpace;
            return 0;
        }
        if (pos_ + len > buf->size()) buf->resize(pos_ + len);
        std::memcpy(buf->data() + pos_, data, len);
        pos_ += len;
        storage_->last_ = StorageStatus::kOk;
        return len;
    }

    size_t Read(void* data, size_t len) override {
        if (!open_ || data == nullptr || len == 0) return 0;
        if (storage_->card_removed) { storage_->last_ = StorageStatus::kRemoved; return 0; }
        auto* buf = Find();
        if (buf == nullptr) { storage_->last_ = StorageStatus::kIoError; return 0; }
        const size_t avail = (pos_ < buf->size()) ? buf->size() - pos_ : 0;
        const size_t n = std::min(len, avail);
        std::memcpy(data, buf->data() + pos_, n);
        pos_ += n;
        return n;
    }

    bool Seek(uint32_t offset) override {
        if (!open_) return false;
        pos_ = offset;
        return true;
    }
    uint32_t Tell() const override { return static_cast<uint32_t>(pos_); }
    bool Sync() override {
        if (!open_) return false;
        if (storage_->fail_sync) { storage_->last_ = StorageStatus::kIoError; return false; }
        return true;
    }
    bool Close() override {
        open_ = false;
        return true;
    }
    uint64_t Size() const override {
        auto* buf = const_cast<MemoryFile*>(this)->Find();
        return buf ? buf->size() : 0;
    }
    bool IsOpen() const override { return open_; }

private:
    std::vector<uint8_t>* Find() {
        for (auto& kv : storage_->files_) {
            if (kv.first == path_) return &kv.second;
        }
        return nullptr;
    }

    MemoryStorage* storage_;
    std::string path_;
    size_t pos_ = 0;
    bool open_ = true;
};

StorageStatus MemoryStorage::Mount() {
    if (no_card) { last_ = StorageStatus::kNoCard; return last_; }
    mounted_ = true;
    last_ = StorageStatus::kOk;
    return last_;
}

StorageStatus MemoryStorage::Unmount() {
    mounted_ = false;
    last_ = StorageStatus::kOk;
    return last_;
}

bool MemoryStorage::IsMounted() const { return mounted_; }

StorageStatus MemoryStorage::ProbeWritable() {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    if (read_only) { last_ = StorageStatus::kReadOnly; return last_; }
    if (card_removed) { last_ = StorageStatus::kRemoved; return last_; }
    last_ = StorageStatus::kOk;
    return last_;
}

StorageStatus MemoryStorage::FreeBytes(uint64_t* free_bytes) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    if (free_bytes != nullptr) {
        const uint64_t used = UsedBytes();
        *free_bytes = (used >= capacity_bytes) ? 0 : capacity_bytes - used;
    }
    last_ = StorageStatus::kOk;
    return last_;
}

uint64_t MemoryStorage::UsedBytes() const {
    uint64_t total = 0;
    for (const auto& kv : files_) total += kv.second.size();
    return total;
}

std::unique_ptr<StorageFile> MemoryStorage::Open(const std::string& path) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return nullptr; }
    if (read_only) { last_ = StorageStatus::kReadOnly; return nullptr; }
    if (card_removed) { last_ = StorageStatus::kRemoved; return nullptr; }
    for (auto& kv : files_) {
        if (kv.first == path) { kv.second.clear(); return std::make_unique<MemoryFile>(this, path); }
    }
    files_.emplace_back(path, std::vector<uint8_t>{});
    last_ = StorageStatus::kOk;
    return std::make_unique<MemoryFile>(this, path);
}

std::unique_ptr<StorageFile> MemoryStorage::OpenExisting(const std::string& path) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return nullptr; }
    if (card_removed) { last_ = StorageStatus::kRemoved; return nullptr; }
    for (auto& kv : files_) {
        if (kv.first == path) { last_ = StorageStatus::kOk; return std::make_unique<MemoryFile>(this, path); }
    }
    last_ = StorageStatus::kNotFound;
    return nullptr;
}

bool MemoryStorage::Exists(const std::string& path) {
    for (const auto& kv : files_) {
        if (kv.first == path) return true;
    }
    return false;
}

StorageStatus MemoryStorage::Rename(const std::string& from, const std::string& to) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    if (card_removed) { last_ = StorageStatus::kRemoved; return last_; }
    if (fail_rename) { last_ = StorageStatus::kIoError; return last_; }
    for (auto it = files_.begin(); it != files_.end(); ++it) {
        if (it->first == from) {
            std::vector<uint8_t> payload = std::move(it->second);
            files_.erase(it);
            for (auto& kv : files_) {
                if (kv.first == to) { kv.second = std::move(payload); last_ = StorageStatus::kOk; return last_; }
            }
            files_.emplace_back(to, std::move(payload));
            last_ = StorageStatus::kOk;
            return last_;
        }
    }
    last_ = StorageStatus::kNotFound;
    return last_;
}

StorageStatus MemoryStorage::Remove(const std::string& path) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    for (auto it = files_.begin(); it != files_.end(); ++it) {
        if (it->first == path) { files_.erase(it); last_ = StorageStatus::kOk; return last_; }
    }
    last_ = StorageStatus::kNotFound;
    return last_;
}

std::vector<std::string> MemoryStorage::List(const std::string& dir, const std::string& suffix) {
    std::vector<std::string> out;
    for (const auto& kv : files_) {
        if (kv.first.size() < suffix.size()) continue;
        if (kv.first.compare(0, dir.size(), dir) != 0) continue;
        if (kv.first.compare(kv.first.size() - suffix.size(), suffix.size(), suffix) == 0) {
            out.push_back(kv.first);
        }
    }
    return out;
}

bool MemoryStorage::ReadFile(const std::string& path, std::vector<uint8_t>* out) const {
    for (const auto& kv : files_) {
        if (kv.first == path) {
            if (out != nullptr) *out = kv.second;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// SdSpiStorage（真实 microSD，仅固件）
// ---------------------------------------------------------------------------

#ifdef ESP_PLATFORM

#include <esp_err.h>
#include <esp_vfs_fat.h>
#include <sdmmc_cmd.h>
#include <driver/sdspi_host.h>
#include <driver/spi_common.h>
#include <dirent.h>

namespace {

class SdFile : public StorageFile {
public:
    explicit SdFile(FILE* fp) : fp_(fp) {}
    ~SdFile() override {
        if (fp_ != nullptr) std::fclose(fp_);
    }
    size_t Write(const void* data, size_t len) override {
        return fp_ ? std::fwrite(data, 1, len, fp_) : 0;
    }
    size_t Read(void* data, size_t len) override { return fp_ ? std::fread(data, 1, len, fp_) : 0; }
    bool Seek(uint32_t offset) override { return fp_ && std::fseek(fp_, static_cast<long>(offset), SEEK_SET) == 0; }
    uint32_t Tell() const override { return fp_ ? static_cast<uint32_t>(std::ftell(fp_)) : 0; }
    bool Sync() override { return fp_ && std::fflush(fp_) == 0; }
    bool Close() override {
        if (fp_ == nullptr) return true;
        const bool ok = (std::fclose(fp_) == 0);
        fp_ = nullptr;
        return ok;
    }
    uint64_t Size() const override {
        if (fp_ == nullptr) return 0;
        const long cur = std::ftell(fp_);
        std::fseek(fp_, 0, SEEK_END);
        const long end = std::ftell(fp_);
        std::fseek(fp_, cur, SEEK_SET);
        return end < 0 ? 0 : static_cast<uint64_t>(end);
    }
    bool IsOpen() const override { return fp_ != nullptr; }

private:
    FILE* fp_ = nullptr;
};

}  // namespace

SdSpiStorage::~SdSpiStorage() { Unmount(); }

std::string SdSpiStorage::FullPath(const std::string& path) const {
    if (!path.empty() && path[0] == '/') return path;
    return std::string(config_.mount_point) + "/" + path;
}

StorageStatus SdSpiStorage::Mount() {
    if (mounted_) { last_ = StorageStatus::kOk; return last_; }

    spi_bus_config_t bus = {};
    bus.mosi_io_num = config_.pin_mosi;
    bus.miso_io_num = config_.pin_miso;
    bus.sclk_io_num = config_.pin_clk;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4000;
    esp_err_t err = spi_bus_initialize(static_cast<spi_host_device_t>(config_.spi_host), &bus,
                                       SPI_DMA_CH_AUTO);
    if (err != ESP_OK) { last_ = StorageStatus::kIoError; return last_; }
    bus_initialized_ = true;

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = static_cast<spi_host_device_t>(config_.spi_host);
    host.max_freq_khz = config_.frequency_khz;

    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.gpio_cs = static_cast<gpio_num_t>(config_.pin_cs);
    slot.host_id = static_cast<spi_host_device_t>(config_.spi_host);

    esp_vfs_fat_sdmmc_mount_config_t mcfg = {};
    mcfg.format_if_mount_failed = false;  // 禁止自动格式化
    mcfg.max_files = config_.max_files;
    mcfg.allocation_unit_size = 16 * 1024;

    sdmmc_card_t* card = nullptr;
    err = esp_vfs_fat_sdspi_mount(config_.mount_point, &host, &slot, &mcfg, &card);
    if (err != ESP_OK) {
        // 失败时释放总线，否则插卡后重试会因 spi_bus_initialize 返回 INVALID_STATE 永久失败。
        if (bus_initialized_) {
            spi_bus_free(static_cast<spi_host_device_t>(config_.spi_host));
            bus_initialized_ = false;
        }
        last_ = (err == ESP_ERR_NOT_FOUND) ? StorageStatus::kNoCard : StorageStatus::kIoError;
        return last_;
    }
    card_ = card;
    mounted_ = true;
    last_ = StorageStatus::kOk;
    return last_;
}

StorageStatus SdSpiStorage::Unmount() {
    if (!mounted_) { last_ = StorageStatus::kOk; return last_; }
    esp_err_t err = esp_vfs_fat_sdcard_unmount(config_.mount_point, static_cast<sdmmc_card_t*>(card_));
    card_ = nullptr;
    if (bus_initialized_) {
        spi_bus_free(static_cast<spi_host_device_t>(config_.spi_host));
        bus_initialized_ = false;
    }
    mounted_ = false;
    last_ = (err == ESP_OK) ? StorageStatus::kOk : StorageStatus::kIoError;
    return last_;
}

StorageStatus SdSpiStorage::ProbeWritable() {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    const std::string probe = FullPath(".probe.tmp");
    FILE* fp = std::fopen(probe.c_str(), "wb");
    if (fp == nullptr) { last_ = StorageStatus::kReadOnly; return last_; }
    std::fclose(fp);
    std::remove(probe.c_str());
    last_ = StorageStatus::kOk;
    return last_;
}

StorageStatus SdSpiStorage::FreeBytes(uint64_t* free_bytes) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    uint64_t total = 0;
    uint64_t freeb = 0;
    const esp_err_t err = esp_vfs_fat_info(config_.mount_point, &total, &freeb);
    if (err != ESP_OK) { last_ = StorageStatus::kIoError; return last_; }
    if (free_bytes != nullptr) *free_bytes = freeb;
    last_ = StorageStatus::kOk;
    return last_;
}

std::unique_ptr<StorageFile> SdSpiStorage::Open(const std::string& path) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return nullptr; }
    FILE* fp = std::fopen(FullPath(path).c_str(), "wb");
    if (fp == nullptr) { last_ = StorageStatus::kIoError; return nullptr; }
    last_ = StorageStatus::kOk;
    return std::make_unique<SdFile>(fp);
}

bool SdSpiStorage::Exists(const std::string& path) {
    FILE* fp = std::fopen(FullPath(path).c_str(), "rb");
    if (fp == nullptr) return false;
    std::fclose(fp);  // 关闭，避免耗尽 FATFS 文件描述符
    return true;
}

std::unique_ptr<StorageFile> SdSpiStorage::OpenExisting(const std::string& path) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return nullptr; }
    FILE* fp = std::fopen(FullPath(path).c_str(), "r+b");
    if (fp == nullptr) { last_ = StorageStatus::kNotFound; return nullptr; }
    last_ = StorageStatus::kOk;
    return std::make_unique<SdFile>(fp);
}

StorageStatus SdSpiStorage::Rename(const std::string& from, const std::string& to) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    last_ = (std::rename(FullPath(from).c_str(), FullPath(to).c_str()) == 0) ? StorageStatus::kOk
                                                                             : StorageStatus::kIoError;
    return last_;
}

StorageStatus SdSpiStorage::Remove(const std::string& path) {
    if (!mounted_) { last_ = StorageStatus::kNotMounted; return last_; }
    last_ = (std::remove(FullPath(path).c_str()) == 0) ? StorageStatus::kOk
                                                        : StorageStatus::kNotFound;
    return last_;
}

std::vector<std::string> SdSpiStorage::List(const std::string& dir, const std::string& suffix) {
    std::vector<std::string> out;
    DIR* d = opendir(FullPath(dir).c_str());
    if (d == nullptr) return out;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        const std::string name = ent->d_name;
        if (name.size() >= suffix.size() &&
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            out.push_back(FullPath(dir) + "/" + name);
        }
    }
    closedir(d);
    return out;
}

#endif  // ESP_PLATFORM
