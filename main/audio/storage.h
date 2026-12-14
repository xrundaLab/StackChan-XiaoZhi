#ifndef STORAGE_H
#define STORAGE_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// 存储层错误状态（挂载/探测/IO/拔卡等），供上层显式上报，不静默。
enum class StorageStatus {
    kOk,
    kNotMounted,
    kNoCard,
    kReadOnly,
    kNoSpace,
    kRemoved,
    kIoError,
    kAlreadyMounted,
    kNotSupported,
    kNotFound,
};

const char* StorageStatusName(StorageStatus status);

// 可替换文件句柄：与 WavFileSink 同形，便于直接对接 WavWriter。
class StorageFile {
public:
    virtual ~StorageFile() = default;
    virtual size_t Write(const void* data, size_t len) = 0;
    virtual size_t Read(void* data, size_t len) = 0;
    virtual bool Seek(uint32_t offset) = 0;
    virtual uint32_t Tell() const = 0;
    virtual bool Sync() = 0;       // 刷盘（周期同步）
    virtual bool Close() = 0;
    virtual uint64_t Size() const = 0;
    virtual bool IsOpen() const = 0;
};

// 存储适配层：隔离板级总线，禁止自动格式化、禁止回退内部 Flash。
class Storage {
public:
    virtual ~Storage() = default;

    virtual StorageStatus Mount() = 0;      // 幂等；已挂载返回 kOk
    virtual StorageStatus Unmount() = 0;
    virtual bool IsMounted() const = 0;
    virtual StorageStatus ProbeWritable() = 0;  // 创建+删除探针文件
    virtual StorageStatus FreeBytes(uint64_t* free_bytes) = 0;

    virtual std::unique_ptr<StorageFile> Open(const std::string& path) = 0;  // 创建/截断写
    // 打开已存在文件（读+写，不截断）；不存在返回 nullptr。恢复时回填头用。
    virtual std::unique_ptr<StorageFile> OpenExisting(const std::string& path) = 0;
    virtual bool Exists(const std::string& path) = 0;
    virtual StorageStatus Rename(const std::string& from, const std::string& to) = 0;
    virtual StorageStatus Remove(const std::string& path) = 0;

    // 列出 dir 下以 suffix 结尾的文件（恢复遗留 .tmp 用）。
    virtual std::vector<std::string> List(const std::string& dir, const std::string& suffix) = 0;

    virtual StorageStatus last_status() const = 0;
};

// 内存实现：测试替身 + 故障注入（无卡/只读/空间不足/拔卡/写失败）。
class MemoryStorage : public Storage {
public:
    // 故障注入开关
    bool no_card = false;       // Mount 返回 kNoCard
    bool read_only = false;     // Open 返回 kReadOnly、ProbeWritable 失败
    bool card_removed = false;  // 已挂载后拔卡：IO 返回 kRemoved
    bool fail_sync = false;     // Sync 失败
    bool fail_rename = false;   // Rename 失败
    uint64_t capacity_bytes = 1u << 20;  // 默认 1 MB

    StorageStatus Mount() override;
    StorageStatus Unmount() override;
    bool IsMounted() const override;
    StorageStatus ProbeWritable() override;
    StorageStatus FreeBytes(uint64_t* free_bytes) override;
    std::unique_ptr<StorageFile> Open(const std::string& path) override;
    std::unique_ptr<StorageFile> OpenExisting(const std::string& path) override;
    bool Exists(const std::string& path) override;
    StorageStatus Rename(const std::string& from, const std::string& to) override;
    StorageStatus Remove(const std::string& path) override;
    std::vector<std::string> List(const std::string& dir, const std::string& suffix) override;
    StorageStatus last_status() const override { return last_; }

    // 测试辅助：直接读取文件内容。
    bool ReadFile(const std::string& path, std::vector<uint8_t>* out) const;

private:
    friend class MemoryFile;
    uint64_t UsedBytes() const;
    bool mounted_ = false;
    StorageStatus last_ = StorageStatus::kOk;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> files_;
};

// 真实 microSD（SDSPI）。板级总线依赖隔离在 SdSpiConfig 中。
// 注意：CoreS3 microSD 官方走 SPI3（与 LCD 共享 G35/36/37），默认改用 SPI2 独立总线，
// 引脚仍为 G4/G35/G37/G36，需实机核对共享与初始化顺序（见 M1.3 §5.1）。
#ifdef ESP_PLATFORM
struct SdSpiConfig {
    int spi_host = 2;  // SPI2_HOST（2）
    int pin_cs = 4;
    int pin_miso = 35;
    int pin_mosi = 37;
    int pin_clk = 36;
    const char* mount_point = "/sdcard";
    int max_files = 4;
    int frequency_khz = 20000;
};

class SdSpiStorage : public Storage {
public:
    explicit SdSpiStorage(const SdSpiConfig& config) : config_(config) {}
    ~SdSpiStorage() override;

    StorageStatus Mount() override;
    StorageStatus Unmount() override;
    bool IsMounted() const override { return mounted_; }
    StorageStatus ProbeWritable() override;
    StorageStatus FreeBytes(uint64_t* free_bytes) override;
    std::unique_ptr<StorageFile> Open(const std::string& path) override;
    std::unique_ptr<StorageFile> OpenExisting(const std::string& path) override;
    bool Exists(const std::string& path) override;
    StorageStatus Rename(const std::string& from, const std::string& to) override;
    StorageStatus Remove(const std::string& path) override;
    std::vector<std::string> List(const std::string& dir, const std::string& suffix) override;
    StorageStatus last_status() const override { return last_; }

private:
    std::string FullPath(const std::string& path) const;

    SdSpiConfig config_;
    bool mounted_ = false;
    bool bus_initialized_ = false;
    StorageStatus last_ = StorageStatus::kNotMounted;
    void* card_ = nullptr;  // sdmmc_card_t*
};
#endif  // ESP_PLATFORM

#endif  // STORAGE_H
