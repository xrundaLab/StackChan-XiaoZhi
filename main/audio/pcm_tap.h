#ifndef PCM_TAP_H
#define PCM_TAP_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>

// 一个交给录音消费者的 16 kHz PCM 帧。
//
// 所有权（frame ownership）：`samples` 是**借用**的交错 int16 缓冲区，只在回调
// 执行期间有效。需要保留音频的消费者**必须在返回前拷贝**（例如写入有界环形缓冲）。
// 回调运行在 audio_input 任务上，必须快速返回，**不得阻塞**，也**不得**在回调内
// 重入 PcmTap（Register/Unregister/Push）。
//
// 采样格式（sample format）：交错（interleaved）int16，16 kHz，`channels` 路。
// M5Stack CoreS3 上 channels == 2 表示「麦克风 + AEC 参考」，不是双麦克风。
struct PcmFrame {
    const int16_t* samples = nullptr;  // interleaved
    size_t frames = 0;                 // 每声道采样数
    int channels = 1;                  // 1 = 麦克风；2 = 麦克风 + AEC 参考
    int sample_rate = 16000;           // 分流点固定 16 kHz
    uint32_t sequence = 0;             // 单调序号，Register() 后从 0 开始
};

// 观测计数。错误被计数而非静默丢弃。
struct PcmTapStats {
    uint32_t delivered = 0;     // 已交给消费者的帧数
    uint32_t read_errors = 0;   // 录音期间 ReadAudioData() 失败次数
    uint32_t warmup_skips = 0;  // 暖机期间跳过的采集次数
};

// 单消费者分流点：挂在唯一读麦路径上，把每一帧 PCM 交给注册的录音消费者。
class PcmTap {
public:
    using Sink = std::function<void(const PcmFrame&)>;

    PcmTap() = default;
    PcmTap(const PcmTap&) = delete;
    PcmTap& operator=(const PcmTap&) = delete;

    // 安装消费者并把序号重置为 0。已有消费者时返回 false（需先 Unregister）。
    bool Register(Sink sink);

    // 注销消费者。返回后**不再**触发回调（会等待进行中的帧完成）。
    // 曾有消费者时返回 true。
    bool Unregister();

    bool IsActive() const;

    // 交付一帧。有消费者消费时返回 true；无消费者时为空操作并返回 false。
    bool Push(const int16_t* interleaved, size_t frames, int channels, int sample_rate);

    // 录音期间读失败 / 暖机跳过的可见错误。
    void NoteReadError();
    void NoteWarmupSkip();

    PcmTapStats GetStats() const;

private:
    mutable std::mutex mutex_;
    Sink sink_;
    uint32_t sequence_ = 0;
    PcmTapStats stats_;
};

// 采集任务与测试共用的读麦判定：任一消费者活跃就必须读取；只开录音也足以持续读取。
inline bool PcmReadRequired(bool wake_word, bool audio_processor, bool recording) {
    return wake_word || audio_processor || recording;
}

#endif  // PCM_TAP_H
