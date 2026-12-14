#ifndef PCM_RING_BUFFER_H
#define PCM_RING_BUFFER_H

#include <cstddef>
#include <cstdint>
#include <mutex>

// 有界 PCM 环形缓冲：单消费者录音路径的「入队所有权」与「不静默覆盖」保证。
//
// 生产者（audio_input 任务，见 PcmTap 回调）**拷贝**入队，非阻塞；缓冲满时只写入
// 能容纳的整帧，其余**计入丢帧**并返回实际写入数，绝不静默覆盖已缓冲数据。
// 消费者（M2.6 的写卡任务）在锁内拷出到自有缓冲，**锁外**再做磁盘 I/O，因此生产者
// 不会因磁盘慢而阻塞（「生产者不等待磁盘」）。
//
// 存储由调用方提供（ESP 上可放 PSRAM），本组件不负责分配。
//
// 线程安全：Push/Pop/Available/Free/Close/Reset/GetStats 均加锁，可跨任务调用。
class PcmRingBuffer {
public:
    struct Stats {
        uint64_t offered_frames = 0;   // 提交入队的总帧数（= pushed + dropped）
        uint64_t pushed_frames = 0;    // 成功入队帧数
        uint64_t popped_frames = 0;    // 已交付消费者帧数
        uint64_t dropped_frames = 0;   // 因满/关闭被丢弃帧数
        uint64_t dropped_chunks = 0;   // 发生丢弃的 Push 调用次数
        size_t high_water_frames = 0;  // 历史最高占用（高水位）
    };

    PcmRingBuffer() = default;
    PcmRingBuffer(const PcmRingBuffer&) = delete;
    PcmRingBuffer& operator=(const PcmRingBuffer&) = delete;

    // storage 必须至少 capacity_frames * channels 个 int16 样本，由调用方持有。
    // 返回 false 表示参数非法（storage 为空、容量或通道为 0）。
    bool Initialize(int16_t* storage, size_t capacity_frames, int channels);

    // 停止接收：此后 Push 一律丢弃并计数；已缓冲数据仍可 Pop 排空。
    void Close();
    bool IsClosed() const;

    // 非阻塞入队（交错 int16）。返回实际写入的帧数（0 表示整段被丢弃）。
    size_t Push(const int16_t* interleaved, size_t frames);

    // 取出至多 max_frames 帧（交错 int16）。返回实际取出的帧数。
    size_t Pop(int16_t* out, size_t max_frames);

    size_t Available() const;  // 当前缓冲帧数
    size_t Free() const;       // 剩余可写帧数
    size_t Capacity() const;   // 容量帧数
    int Channels() const;

    // 清空缓冲并复位统计（用于「重复会话」）。Close 后需 Reset 才能重新入队。
    void Reset();

    Stats GetStats() const;

    // 内存预算：capacity_frames 帧、channels 路所需的字节数。
    static size_t BytesFor(size_t capacity_frames, int channels) {
        return capacity_frames * static_cast<size_t>(channels) * sizeof(int16_t);
    }

private:
    mutable std::mutex mutex_;
    int16_t* storage_ = nullptr;
    size_t capacity_frames_ = 0;
    int channels_ = 1;
    size_t head_ = 0;   // 读索引（帧）
    size_t tail_ = 0;   // 写索引（帧）
    size_t count_ = 0;  // 已缓冲帧数
    bool closed_ = false;
    Stats stats_;
};

#endif  // PCM_RING_BUFFER_H
