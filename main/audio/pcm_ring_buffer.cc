#include "pcm_ring_buffer.h"

#include <algorithm>
#include <cstring>

bool PcmRingBuffer::Initialize(int16_t* storage, size_t capacity_frames, int channels) {
    if (storage == nullptr || capacity_frames == 0 || channels <= 0) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    storage_ = storage;
    capacity_frames_ = capacity_frames;
    channels_ = channels;
    head_ = tail_ = count_ = 0;
    closed_ = false;
    stats_ = Stats{};
    return true;
}

void PcmRingBuffer::Close() {
    std::lock_guard<std::mutex> lock(mutex_);
    closed_ = true;
}

bool PcmRingBuffer::IsClosed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return closed_;
}

size_t PcmRingBuffer::Push(const int16_t* interleaved, size_t frames) {
    if (interleaved == nullptr || frames == 0) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    stats_.offered_frames += frames;

    if (closed_) {
        stats_.dropped_frames += frames;
        stats_.dropped_chunks++;
        return 0;
    }

    const size_t free_frames = capacity_frames_ - count_;
    const size_t to_write = std::min(frames, free_frames);

    // 逐段拷贝，处理回绕（按整帧拷贝，保证通道对齐）。
    for (size_t written = 0; written < to_write;) {
        const size_t contiguous = std::min(to_write - written, capacity_frames_ - tail_);
        std::memcpy(storage_ + tail_ * static_cast<size_t>(channels_),
                    interleaved + (written * static_cast<size_t>(channels_)),
                    contiguous * static_cast<size_t>(channels_) * sizeof(int16_t));
        tail_ = (tail_ + contiguous) % capacity_frames_;
        written += contiguous;
    }

    count_ += to_write;
    stats_.pushed_frames += to_write;
    if (count_ > stats_.high_water_frames) {
        stats_.high_water_frames = count_;
    }

    if (to_write < frames) {
        // 满：丢弃剩余整帧并计数，绝不静默覆盖。
        stats_.dropped_frames += frames - to_write;
        stats_.dropped_chunks++;
    }
    return to_write;
}

size_t PcmRingBuffer::Pop(int16_t* out, size_t max_frames) {
    if (out == nullptr || max_frames == 0) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t to_read = std::min(max_frames, count_);

    for (size_t read = 0; read < to_read;) {
        const size_t contiguous = std::min(to_read - read, capacity_frames_ - head_);
        std::memcpy(out + (read * static_cast<size_t>(channels_)),
                    storage_ + head_ * static_cast<size_t>(channels_),
                    contiguous * static_cast<size_t>(channels_) * sizeof(int16_t));
        head_ = (head_ + contiguous) % capacity_frames_;
        read += contiguous;
    }

    count_ -= to_read;
    stats_.popped_frames += to_read;
    return to_read;
}

size_t PcmRingBuffer::Available() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
}

size_t PcmRingBuffer::Free() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return capacity_frames_ - count_;
}

size_t PcmRingBuffer::Capacity() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return capacity_frames_;
}

int PcmRingBuffer::Channels() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return channels_;
}

void PcmRingBuffer::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    head_ = tail_ = count_ = 0;
    closed_ = false;
    stats_ = Stats{};
}

PcmRingBuffer::Stats PcmRingBuffer::GetStats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}
