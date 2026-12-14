#ifndef WAV_WRITER_H
#define WAV_WRITER_H

#include <cstddef>
#include <cstdint>
#include <string>

// 可替换文件接口：WavWriter 只依赖这些原语。
// 测试用内存实现；M2.6 用 SD 文件实现（fwrite/fseek/ftell/fclose）。
class WavFileSink {
public:
    virtual ~WavFileSink() = default;
    // 写入 len 字节，返回实际写入字节数（< len 视为短写）。
    virtual size_t Write(const void* data, size_t len) = 0;
    // 定位到绝对偏移（用于回填 WAV 头）。
    virtual bool Seek(uint32_t offset) = 0;
    // 当前偏移。
    virtual uint32_t Tell() const = 0;
    // 关闭并刷新，成功返回 true。
    virtual bool Close() = 0;
};

struct WavFormat {
    int sample_rate = 16000;
    int channels = 1;
    int bits_per_sample = 16;  // 仅支持 16
    bool IsValid() const { return sample_rate > 0 && channels > 0 && bits_per_sample == 16; }
};

enum class WavStatus {
    kOk,
    kNotOpened,
    kInvalidFormat,
    kEmptyRecording,
    kShortWrite,
    kCloseFailed,
    kRenameFailed,
};

const char* WavStatusName(WavStatus status);

// 会话元数据（脱敏：不含路径/密钥；时间为不可靠时显式为 0 + time_synced=false）。
struct SessionMetadata {
    std::string session_id;      // 唯一会话 ID（同秒不冲突）
    bool time_synced = false;    // 时钟是否可靠
    int64_t start_epoch_ms = 0;  // 未同步时为 0
    int64_t end_epoch_ms = 0;
    uint64_t duration_ms = 0;
    WavFormat format;
    uint64_t frames_written = 0;
    uint64_t data_bytes = 0;
    uint32_t payload_crc32 = 0;  // PCM 载荷 CRC32，可独立校验
    WavStatus status = WavStatus::kNotOpened;
};

// 可校验的 PCM WAV 写入器。RIFF 头先写占位，Finalize 时回填大小。
// 线程模型：非线程安全，由单一写卡任务调用（M2.6）。
class WavWriter {
public:
    WavWriter() = default;
    ~WavWriter() = default;
    WavWriter(const WavWriter&) = delete;
    WavWriter& operator=(const WavWriter&) = delete;

    // 开始一次录音并写占位头。sink 生命周期由调用方管理（Finalize 会 Close）。
    bool Open(WavFileSink* sink, const WavFormat& format, const std::string& session_id,
              bool time_synced, int64_t start_epoch_ms);

    // 追加交错 int16 PCM。返回 false 表示短写（status 置 kShortWrite）。
    bool WriteSamples(const int16_t* interleaved, size_t frames);

    // 结束：回填头、关闭 sink、产出元数据（含时长/CRC/状态）。
    SessionMetadata Finalize();

    bool IsOpen() const { return sink_ != nullptr; }
    const SessionMetadata& metadata() const { return meta_; }

    // 生成唯一会话 ID：时间可靠时含 epoch，不可靠时以 unsynced 前缀；均带单调序号，
    // 保证「同秒两次录音不覆盖」。
    static std::string MakeSessionId(bool time_synced, int64_t epoch_ms);

private:
    bool WriteHeader();
    bool PatchSizes();
    static uint32_t Crc32Update(uint32_t crc, const uint8_t* data, size_t len);

    WavFileSink* sink_ = nullptr;
    WavFormat format_;
    SessionMetadata meta_;
    bool header_written_ = false;
    bool failed_ = false;
    uint32_t crc_ = 0xFFFFFFFFu;
};

#endif  // WAV_WRITER_H
