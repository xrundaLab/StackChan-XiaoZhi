#ifndef LOCAL_RECORDER_H
#define LOCAL_RECORDER_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "pcm_ring_buffer.h"
#include "pcm_tap.h"
#include "recording_sink.h"
#include "storage.h"
#include "wav_writer.h"

// 本地录音服务：把 PcmTap 分流 → 有界环形缓冲 → 独立写卡 → WAV 文件 串起来。
// 纯 C++ 状态机，可在宿主机用假输入 + 假文件系统跑完整会话（M2.6 集成测试）。
class LocalRecorder {
public:
    struct Stats {
        uint64_t frames_in = 0;       // 提交到环形缓冲的帧
        uint64_t frames_written = 0;  // 成功写盘帧
        uint64_t frames_dropped = 0;  // 环形缓冲溢出丢弃帧
        uint64_t frames_write_failed = 0;     // 写盘失败丢失帧
        uint64_t frames_channel_mismatch = 0;  // 声道不匹配丢弃帧
        size_t queue_peak = 0;        // 队列高水位
        bool storage_error = false;   // 写盘/存储错误
    };
    using FaultCallback = std::function<void(const std::string&)>;

    LocalRecorder() = default;
    ~LocalRecorder() = default;
    LocalRecorder(const LocalRecorder&) = delete;
    LocalRecorder& operator=(const LocalRecorder&) = delete;

    // 打开会话：挂载存储（幂等）→ 可写探测 → 临时文件 + WAV 头 → 初始化环形缓冲。
    bool Start(Storage* storage, const std::string& dir, const std::string& session_id,
               const WavFormat& format, bool time_synced, int64_t start_ms, size_t ring_frames);

    // 采集回调（PcmTap sink）：拷入环形缓冲，绝不阻塞（满了计数丢弃）。
    void OnPcm(const PcmFrame& frame);

    // 写卡步进：取至多 max_frames 帧写盘。返回写入帧数。设备侧由独立任务循环调用。
    size_t PumpOnce(int64_t now_ms, size_t max_frames = 1024);

    // 停止：先截止输入 → 排空 → 校验 + 重命名。返回会话元数据。
    SessionMetadata Stop();

    Stats GetStats() const;
    void SetFaultCallback(FaultCallback cb) { fault_cb_ = std::move(cb); }
    bool IsRecording() const { return recording_; }
    const std::string& final_path() const;

private:
    void ReportFault(const std::string& msg);

    Storage* storage_ = nullptr;
    PcmRingBuffer ring_;
    std::vector<int16_t> ring_storage_;
    std::unique_ptr<RecordingSink> sink_;
    WavFormat format_;
    std::atomic<bool> recording_{false};
    std::atomic<bool> accepting_{false};
    Stats stats_;
    FaultCallback fault_cb_;
    std::vector<int16_t> pop_buf_;
    std::vector<int16_t> mono_buf_;  // 双声道→单声道抽取缓冲
};

#ifdef ESP_PLATFORM
// 设备侧封装：注册 PcmTap + 独立写卡任务 + 开始/停止入口（本地测试入口默认关闭）。
class LocalRecorderService {
public:
    ~LocalRecorderService();
    bool Start(class AudioService* audio, Storage* storage, const std::string& dir,
               const std::string& session_id, const WavFormat& format, bool time_synced,
               int64_t start_ms, size_t ring_frames);
    SessionMetadata Stop();
    bool IsRecording() const { return recorder_.IsRecording(); }
    const LocalRecorder::Stats& GetStats() const { return stats_; }

private:
    static void TaskFunc(void* arg);
    void TaskLoop();

    LocalRecorder recorder_;
    class AudioService* audio_ = nullptr;
    void* task_ = nullptr;  // TaskHandle_t
    std::atomic<bool> stop_{false};
    LocalRecorder::Stats stats_;
};
#endif  // ESP_PLATFORM

#endif  // LOCAL_RECORDER_H
