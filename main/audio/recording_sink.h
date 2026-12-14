#ifndef RECORDING_SINK_H
#define RECORDING_SINK_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "storage.h"
#include "wav_writer.h"

// 适配 StorageFile → WavFileSink（WavWriter 只认 WavFileSink）。
class StorageFileSink : public WavFileSink {
public:
    explicit StorageFileSink(StorageFile* file) : file_(file) {}
    size_t Write(const void* data, size_t len) override { return file_->Write(data, len); }
    bool Seek(uint32_t offset) override { return file_->Seek(offset); }
    uint32_t Tell() const override { return file_->Tell(); }
    bool Close() override { return file_->Close(); }

private:
    StorageFile* file_;
};

struct RecoveryResult {
    std::vector<std::string> recovered;  // 已恢复为 .wav
    std::vector<std::string> truncated;  // 因不完整样本被修正长度
    std::vector<std::string> corrupted;  // 头损坏、原样保留（仍为 .tmp）
    StorageStatus status = StorageStatus::kOk;
};

// 录音写入器：临时文件 + 周期同步 + 成功后重命名。
// 掉电最大损失窗口 ≈ 同步周期 + 缓冲（同步周期与「真实掉电损失」是两件事，见文档）。
class RecordingSink {
public:
    static constexpr int64_t kDefaultSyncIntervalMs = 5000;

    RecordingSink() = default;
    ~RecordingSink();
    RecordingSink(const RecordingSink&) = delete;
    RecordingSink& operator=(const RecordingSink&) = delete;

    // 打开 <dir>/<session_id>.wav.tmp 并写 WAV 占位头。
    bool Open(Storage* storage, const std::string& dir, const std::string& session_id,
              const WavFormat& format, bool time_synced, int64_t start_epoch_ms,
              int64_t sync_interval_ms = kDefaultSyncIntervalMs);

    bool WriteSamples(const int16_t* interleaved, size_t frames);

    // 周期同步：距上次刷盘 >= 周期时 Sync()。返回是否执行了同步。
    bool MaybeSync(int64_t now_ms);

    // 结束：Finalize + 重命名 .tmp → .wav。失败保留 .tmp 供恢复。
    SessionMetadata Finalize();

    const std::string& temp_path() const { return temp_path_; }
    const std::string& final_path() const { return final_path_; }
    bool IsOpen() const { return open_; }

    // 启动恢复：处理 dir 下遗留的 *.wav.tmp（幂等，仅处理本应用后缀，不动其它文件）。
    static RecoveryResult Recover(Storage* storage, const std::string& dir,
                                  const std::string& tmp_suffix = ".wav.tmp");

private:
    Storage* storage_ = nullptr;
    std::unique_ptr<StorageFile> file_;
    std::unique_ptr<StorageFileSink> sink_;
    WavWriter writer_;
    std::string temp_path_;
    std::string final_path_;
    int64_t sync_interval_ms_ = kDefaultSyncIntervalMs;
    int64_t last_sync_ms_ = 0;
    bool open_ = false;
};

#endif  // RECORDING_SINK_H
