#include "recording_sink.h"

#include <cstring>

namespace {

bool IsWavHeader(const uint8_t* h, size_t len, uint16_t* channels, uint16_t* bits) {
    if (len < 44) return false;
    if (std::memcmp(h + 0, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVE", 4) != 0 ||
        std::memcmp(h + 12, "fmt ", 4) != 0 || std::memcmp(h + 36, "data", 4) != 0) {
        return false;
    }
    *channels = static_cast<uint16_t>(h[22] | (h[23] << 8));
    *bits = static_cast<uint16_t>(h[34] | (h[35] << 8));
    return *channels > 0 && *bits == 16;
}

void PutU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

}  // namespace

RecordingSink::~RecordingSink() {
    if (open_ && file_) {
        // 未 Finalize 就析构：关闭句柄，保留 .tmp 供 Recover 处理。
        file_->Close();
    }
}

bool RecordingSink::Open(Storage* storage, const std::string& dir, const std::string& session_id,
                         const WavFormat& format, bool time_synced, int64_t start_epoch_ms,
                         int64_t sync_interval_ms) {
    if (storage == nullptr || !format.IsValid() || session_id.empty()) {
        return false;
    }
    storage_ = storage;
    sync_interval_ms_ = sync_interval_ms > 0 ? sync_interval_ms : kDefaultSyncIntervalMs;
    temp_path_ = dir.empty() ? (session_id + ".wav.tmp") : (dir + "/" + session_id + ".wav.tmp");
    final_path_ = temp_path_.substr(0, temp_path_.size() - 4);  // 去掉 ".tmp"

    file_ = storage_->Open(temp_path_);
    if (!file_) {
        return false;
    }
    sink_ = std::make_unique<StorageFileSink>(file_.get());
    if (!writer_.Open(sink_.get(), format, session_id, time_synced, start_epoch_ms)) {
        file_->Close();
        return false;
    }
    last_sync_ms_ = start_epoch_ms;
    open_ = true;
    return true;
}

bool RecordingSink::WriteSamples(const int16_t* interleaved, size_t frames) {
    if (!open_) return false;
    return writer_.WriteSamples(interleaved, frames);
}

bool RecordingSink::MaybeSync(int64_t now_ms) {
    if (!open_ || sync_interval_ms_ <= 0 || file_ == nullptr) return false;
    if (now_ms - last_sync_ms_ < sync_interval_ms_) return false;
    last_sync_ms_ = now_ms;
    return file_->Sync();
}

SessionMetadata RecordingSink::Finalize() {
    if (!open_) {
        SessionMetadata meta;
        meta.status = WavStatus::kNotOpened;
        return meta;
    }
    SessionMetadata meta = writer_.Finalize();  // 关闭 sink_ → 底层 StorageFile::Close
    open_ = false;
    if (meta.status == WavStatus::kOk || meta.status == WavStatus::kEmptyRecording) {
        const StorageStatus rs = storage_->Rename(temp_path_, final_path_);
        if (rs != StorageStatus::kOk) {
            meta.status = WavStatus::kRenameFailed;
        }
    }
    return meta;
}

RecoveryResult RecordingSink::Recover(Storage* storage, const std::string& dir,
                                      const std::string& tmp_suffix) {
    RecoveryResult result;
    if (storage == nullptr || !storage->IsMounted()) {
        result.status = StorageStatus::kNotMounted;
        return result;
    }

    const auto temps = storage->List(dir, tmp_suffix);
    for (const auto& tmp : temps) {
        auto file = storage->OpenExisting(tmp);
        if (!file) {
            result.corrupted.push_back(tmp);
            continue;
        }
        const uint64_t size = file->Size();
        uint8_t header[44] = {};
        uint16_t channels = 0;
        uint16_t bits = 0;
        bool ok = size >= 44 && file->Seek(0) && file->Read(header, sizeof(header)) == sizeof(header) &&
                  IsWavHeader(header, sizeof(header), &channels, &bits);
        if (!ok) {
            // 头损坏：原样保留，标记异常（不删除、不覆盖）。
            file->Close();
            result.corrupted.push_back(tmp);
            continue;
        }

        const uint32_t block_align = static_cast<uint32_t>(channels) * (bits / 8);
        const uint64_t data_bytes = size - 44;
        const uint64_t valid_bytes = (data_bytes / block_align) * block_align;

        if (valid_bytes != data_bytes) {
            // 按完整样本恢复声明长度（尾部残帧被 WAV 声明忽略）。
            uint8_t b4[4];
            PutU32(b4, static_cast<uint32_t>(36 + valid_bytes));
            file->Seek(4);
            file->Write(b4, sizeof(b4));
            PutU32(b4, static_cast<uint32_t>(valid_bytes));
            file->Seek(40);
            file->Write(b4, sizeof(b4));
            result.truncated.push_back(tmp);
        }
        file->Sync();
        file->Close();

        // 重命名为 .wav（去掉 ".tmp"）。
        const std::string final = tmp.substr(0, tmp.size() - 4);
        if (storage->Rename(tmp, final) == StorageStatus::kOk) {
            result.recovered.push_back(final);
        } else {
            result.corrupted.push_back(tmp);
        }
    }
    return result;
}
