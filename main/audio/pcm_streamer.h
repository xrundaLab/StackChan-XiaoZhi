#ifndef PCM_STREAMER_H
#define PCM_STREAMER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "pcm_ring_buffer.h"
#include "pcm_tap.h"

// PCM 网络发送抽象（测试用假实现；设备用 TCP）。
class IPcmSink {
public:
    virtual ~IPcmSink() = default;
    virtual bool Connect() = 0;
    virtual bool Send(const int16_t* pcm, size_t frames, int channels) = 0;
    virtual void Close() = 0;
};

struct PcmStreamerStats {
    uint64_t frames_in = 0;       // 提交到环形缓冲的帧
    uint64_t frames_sent = 0;     // 已发送帧
    uint64_t frames_dropped = 0;  // 环形缓冲溢出丢弃帧
    size_t queue_peak = 0;        // 队列高水位
    bool send_error = false;      // 发送失败
};

// 流式上传（POC）：PcmTap → 有界环形缓冲 → 独立发送（不阻塞读麦，丢帧可见）。
// 纯 C++ 状态机，可在宿主机用假 sink 测试。
class PcmStreamer {
public:
    // 打开：连接 sink，初始化环形缓冲。channels 为发送通道数（麦克风单声道）。
    bool Start(IPcmSink* sink, int channels, size_t ring_frames);

    // PcmTap sink：拷入环形缓冲，绝不阻塞。
    void OnPcm(const PcmFrame& frame);

    // 发送一步：取至多 max_frames 帧交给 sink。返回发送帧数。
    size_t PumpOnce(size_t max_frames = 1024);

    // 停止：截止输入 → 排空 → 关闭 sink。
    void Stop();

    PcmStreamerStats GetStats() const;
    bool IsRunning() const { return running_.load(); }

private:
    IPcmSink* sink_ = nullptr;
    PcmRingBuffer ring_;
    std::vector<int16_t> ring_storage_;
    std::vector<int16_t> pop_buf_;
    std::vector<int16_t> mono_buf_;
    int channels_ = 1;
    std::atomic<bool> running_{false};
    PcmStreamerStats stats_;
};

#ifdef ESP_PLATFORM
// 设备侧：TCP 发送（POSIX socket）。
class TcpPcmSink : public IPcmSink {
public:
    TcpPcmSink(const char* ip, int port) : ip_(ip), port_(port) {}
    bool Connect() override;
    bool Send(const int16_t* pcm, size_t frames, int channels) override;
    void Close() override;

private:
    const char* ip_;
    int port_;
    int sock_ = -1;
};

// 设备侧封装：注册 PcmTap + 独立发送任务。
class PcmStreamerService {
public:
    ~PcmStreamerService();
    bool Start(class AudioService* audio, IPcmSink* sink, size_t ring_frames);
    bool Stop();
    bool IsRunning() const { return streamer_.IsRunning(); }
    PcmStreamerStats GetStats() const { return stats_; }
    bool HasSendError() const { return streamer_.GetStats().send_error; }

private:
    static void TaskFunc(void* arg);
    void TaskLoop();

    PcmStreamer streamer_;
    class AudioService* audio_ = nullptr;
    void* task_ = nullptr;  // TaskHandle_t
    std::atomic<bool> stop_{false};
    PcmStreamerStats stats_;
};
#endif  // ESP_PLATFORM

#endif  // PCM_STREAMER_H
