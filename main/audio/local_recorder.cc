#include "local_recorder.h"

#include <utility>

void LocalRecorder::ReportFault(const std::string& msg) {
    if (fault_cb_) {
        fault_cb_(msg);
    }
}

const std::string& LocalRecorder::final_path() const {
    static const std::string kEmpty;
    return sink_ ? sink_->final_path() : kEmpty;
}

bool LocalRecorder::Start(Storage* storage, const std::string& dir, const std::string& session_id,
                          const WavFormat& format, bool time_synced, int64_t start_ms,
                          size_t ring_frames) {
    if (recording_ || storage == nullptr || !format.IsValid() || ring_frames == 0) {
        return false;
    }
    storage_ = storage;
    format_ = format;

    if (!storage_->IsMounted() && storage_->Mount() != StorageStatus::kOk) {
        ReportFault("mount_failed");
        return false;
    }
    if (storage_->ProbeWritable() != StorageStatus::kOk) {
        ReportFault("storage_not_writable");
        return false;
    }

    ring_storage_.assign(ring_frames * static_cast<size_t>(format.channels), 0);
    if (!ring_.Initialize(ring_storage_.data(), ring_frames, format.channels)) {
        ReportFault("ring_init_failed");
        return false;
    }

    sink_ = std::make_unique<RecordingSink>();
    if (!sink_->Open(storage_, dir, session_id, format, time_synced, start_ms)) {
        ReportFault("open_failed");
        return false;
    }

    stats_ = Stats{};
    recording_ = true;
    accepting_ = true;
    return true;
}

void LocalRecorder::OnPcm(const PcmFrame& frame) {
    if (!accepting_ || frame.samples == nullptr || frame.frames == 0) {
        return;
    }
    stats_.frames_in += frame.frames;

    const int dst_channels = format_.channels;
    size_t written = 0;
    if (frame.channels == dst_channels) {
        // 声道一致：直接入队。
        written = ring_.Push(frame.samples, frame.frames);
    } else if (frame.channels == 2 && dst_channels == 1) {
        // 双声道源（麦 + AEC 参考）→ 单声道：抽取麦克风声道（通道 0，偶数索引）。
        mono_buf_.resize(frame.frames);
        for (size_t i = 0; i < frame.frames; ++i) {
            mono_buf_[i] = frame.samples[2 * i];
        }
        written = ring_.Push(mono_buf_.data(), frame.frames);
    } else {
        // 不支持的声道组合（如单声道源写双声道 WAV）：丢弃并计数，绝不越界读。
        stats_.frames_channel_mismatch += frame.frames;
        ReportFault("channel_mismatch");
        return;
    }

    if (written < frame.frames) {
        // 生产者不阻塞的代价：计数 + 上报，绝不静默。
        ReportFault("ring_overflow");
    }
}

size_t LocalRecorder::PumpOnce(int64_t now_ms, size_t max_frames) {
    if (!sink_ || !recording_) {
        return 0;
    }
    if (max_frames == 0) max_frames = 1024;
    pop_buf_.resize(max_frames * static_cast<size_t>(format_.channels));
    const size_t got = ring_.Pop(pop_buf_.data(), max_frames);
    if (got == 0) {
        return 0;
    }
    if (!sink_->WriteSamples(pop_buf_.data(), got)) {
        stats_.storage_error = true;
        stats_.frames_write_failed += got;  // 已出队但写失败：计入丢失，保持守恒
        ReportFault("write_failed");
        return got;  // 已消费但写失败
    }
    stats_.frames_written += got;
    sink_->MaybeSync(now_ms);
    return got;
}

SessionMetadata LocalRecorder::Stop() {
    if (!recording_) {
        SessionMetadata meta;
        meta.status = WavStatus::kNotOpened;
        return meta;
    }
    // 1) 先截止输入：此后 OnPcm 不再入队。
    accepting_ = false;
    // 2) 排空环形缓冲。
    while (PumpOnce(0, 4096) > 0) {
    }
    // 3) 校验 + 重命名。
    SessionMetadata meta = sink_->Finalize();
    recording_ = false;

    const PcmRingBuffer::Stats rs = ring_.GetStats();
    stats_.frames_dropped = rs.dropped_frames;
    stats_.queue_peak = rs.high_water_frames;
    return meta;
}

LocalRecorder::Stats LocalRecorder::GetStats() const {
    Stats s = stats_;
    s.frames_dropped = ring_.GetStats().dropped_frames;
    s.queue_peak = ring_.GetStats().high_water_frames;
    return s;
}

#ifdef ESP_PLATFORM

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_timer.h>

#include "audio_service.h"

LocalRecorderService::~LocalRecorderService() { Stop(); }

bool LocalRecorderService::Start(AudioService* audio, Storage* storage, const std::string& dir,
                                 const std::string& session_id, const WavFormat& format,
                                 bool time_synced, int64_t start_ms, size_t ring_frames) {
    if (audio == nullptr || audio_ != nullptr) {
        return false;
    }
    if (!recorder_.Start(storage, dir, session_id, format, time_synced, start_ms, ring_frames)) {
        return false;
    }
    audio_ = audio;
    stop_ = false;
    // 注册分流点：回调拷贝进环形缓冲，不阻塞读麦。
    if (!audio_->StartPcmTap([this](const PcmFrame& frame) { recorder_.OnPcm(frame); })) {
        recorder_.Stop();
        audio_ = nullptr;
        return false;
    }
    if (xTaskCreate(&LocalRecorderService::TaskFunc, "local_rec", 4096, this, 4, nullptr) != pdPASS) {
        audio_->StopPcmTap();
        recorder_.Stop();
        audio_ = nullptr;
        return false;
    }
    return true;
}

SessionMetadata LocalRecorderService::Stop() {
    if (audio_ == nullptr) {
        SessionMetadata meta;
        meta.status = WavStatus::kNotOpened;
        return meta;
    }
    // 先截止输入，再等写卡任务退出，最后排空 + 校验。
    audio_->StopPcmTap();
    stop_ = true;
    // 等待任务退出（简单轮询 stop 标志；任务自行 vTaskDelete）。
    while (stop_) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    SessionMetadata meta = recorder_.Stop();
    stats_ = recorder_.GetStats();
    audio_ = nullptr;
    return meta;
}

void LocalRecorderService::TaskFunc(void* arg) {
    static_cast<LocalRecorderService*>(arg)->TaskLoop();
}

void LocalRecorderService::TaskLoop() {
    while (true) {
        recorder_.PumpOnce(static_cast<int64_t>(esp_timer_get_time() / 1000), 1024);
        if (stop_) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    stop_ = false;  // 通知 Stop() 任务已退出
    vTaskDelete(nullptr);
}

#endif  // ESP_PLATFORM
