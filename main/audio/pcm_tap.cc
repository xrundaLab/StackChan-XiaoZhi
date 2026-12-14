#include "pcm_tap.h"

#include <utility>

bool PcmTap::Register(Sink sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sink || sink_) {
        return false;
    }
    sink_ = std::move(sink);
    sequence_ = 0;
    stats_ = PcmTapStats{};
    return true;
}

bool PcmTap::Unregister() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sink_) {
        return false;
    }
    sink_ = nullptr;
    return true;
}

bool PcmTap::IsActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<bool>(sink_);
}

bool PcmTap::Push(const int16_t* interleaved, size_t frames, int channels, int sample_rate) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!sink_) {
        return false;
    }
    PcmFrame frame;
    frame.samples = interleaved;
    frame.frames = frames;
    frame.channels = channels;
    frame.sample_rate = sample_rate;
    frame.sequence = sequence_++;
    // 持有锁调用回调：Unregister() 因而会等待进行中的帧完成，保证「返回后不再回调」。
    sink_(frame);
    stats_.delivered++;
    return true;
}

void PcmTap::NoteReadError() {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_.read_errors++;
}

void PcmTap::NoteWarmupSkip() {
    std::lock_guard<std::mutex> lock(mutex_);
    stats_.warmup_skips++;
}

PcmTapStats PcmTap::GetStats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}
