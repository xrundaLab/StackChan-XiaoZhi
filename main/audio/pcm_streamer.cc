#include "pcm_streamer.h"

#include <algorithm>

bool PcmStreamer::Start(IPcmSink* sink, int channels, size_t ring_frames) {
    if (running_ || sink == nullptr || channels <= 0 || ring_frames == 0) return false;
    sink_ = sink;
    channels_ = channels;
    ring_storage_.assign(ring_frames * static_cast<size_t>(channels), 0);
    if (!ring_.Initialize(ring_storage_.data(), ring_frames, channels)) return false;
    if (!sink_->Connect()) return false;
    running_ = true;
    return true;
}

void PcmStreamer::OnPcm(const PcmFrame& frame) {
    if (!running_ || frame.samples == nullptr || frame.frames == 0) return;
    stats_.frames_in += frame.frames;

    const int dst = channels_;
    size_t written = 0;
    if (frame.channels == dst) {
        written = ring_.Push(frame.samples, frame.frames);
    } else if (frame.channels == 2 && dst == 1) {
        // 双声道（麦 + AEC 参考）→ 单声道：抽取麦克风声道（偶数索引）。
        mono_buf_.resize(frame.frames);
        for (size_t i = 0; i < frame.frames; ++i) mono_buf_[i] = frame.samples[2 * i];
        written = ring_.Push(mono_buf_.data(), frame.frames);
    } else {
        stats_.send_error = true;  // 不支持的声道组合
        return;
    }
    if (written < frame.frames) {
        // 网络慢导致环形缓冲满：计数丢弃，绝不阻塞读麦。
    }
}

size_t PcmStreamer::PumpOnce(size_t max_frames) {
    if (sink_ == nullptr || max_frames == 0) return 0;
    pop_buf_.resize(max_frames * static_cast<size_t>(channels_));
    const size_t got = ring_.Pop(pop_buf_.data(), max_frames);
    if (got == 0) return 0;
    if (!sink_->Send(pop_buf_.data(), got, channels_)) {
        stats_.send_error = true;
        return got;
    }
    stats_.frames_sent += got;
    return got;
}

void PcmStreamer::Stop() {
    if (!running_.exchange(false)) return;
    while (PumpOnce(4096) > 0) {
    }
    if (sink_ != nullptr) sink_->Close();
    const PcmRingBuffer::Stats rs = ring_.GetStats();
    stats_.frames_dropped = rs.dropped_frames;
    stats_.queue_peak = rs.high_water_frames;
}

PcmStreamerStats PcmStreamer::GetStats() const {
    PcmStreamerStats s = stats_;
    s.frames_dropped = ring_.GetStats().dropped_frames;
    s.queue_peak = ring_.GetStats().high_water_frames;
    return s;
}

#ifdef ESP_PLATFORM

#include <arpa/inet.h>
#include <netdb.h>
#include <lwip/sockets.h>
#include <sys/socket.h>
#include <unistd.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "audio_service.h"

bool TcpPcmSink::Connect() {
    struct addrinfo hints = {};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    char port_str[8];
    snprintf(port_str, sizeof(port_str), "%d", port_);
    if (getaddrinfo(ip_, port_str, &hints, &res) != 0 || res == nullptr) {
        return false;
    }
    sock_ = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock_ < 0) {
        freeaddrinfo(res);
        return false;
    }
    if (connect(sock_, res->ai_addr, res->ai_addrlen) != 0) {
        close(sock_);
        sock_ = -1;
        freeaddrinfo(res);
        return false;
    }
    freeaddrinfo(res);
    return true;
}

bool TcpPcmSink::Send(const int16_t* pcm, size_t frames, int channels) {
    if (sock_ < 0) return false;
    const size_t bytes = frames * static_cast<size_t>(channels) * sizeof(int16_t);
    const uint8_t* p = reinterpret_cast<const uint8_t*>(pcm);
    size_t sent = 0;
    while (sent < bytes) {
        const int n = send(sock_, p + sent, bytes - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

void TcpPcmSink::Close() {
    if (sock_ >= 0) {
        close(sock_);
        sock_ = -1;
    }
}

PcmStreamerService::~PcmStreamerService() { Stop(); }

bool PcmStreamerService::Start(AudioService* audio, IPcmSink* sink, size_t ring_frames) {
    if (audio == nullptr || audio_ != nullptr) return false;
    if (!streamer_.Start(sink, /*channels=*/1, ring_frames)) return false;
    audio_ = audio;
    stop_ = false;
    if (!audio_->StartPcmTap([this](const PcmFrame& frame) { streamer_.OnPcm(frame); })) {
        streamer_.Stop();
        audio_ = nullptr;
        return false;
    }
    if (xTaskCreate(&PcmStreamerService::TaskFunc, "pcm_stream", 4096, this, 4, nullptr) != pdPASS) {
        audio_->StopPcmTap();
        streamer_.Stop();
        audio_ = nullptr;
        return false;
    }
    return true;
}

bool PcmStreamerService::Stop() {
    if (audio_ == nullptr) return false;
    audio_->StopPcmTap();  // 先截止输入
    stop_ = true;
    while (stop_) {
        vTaskDelay(pdMS_TO_TICKS(5));  // 等发送任务退出
    }
    streamer_.Stop();  // 排空 + 关闭
    stats_ = streamer_.GetStats();
    audio_ = nullptr;
    return true;
}

void PcmStreamerService::TaskFunc(void* arg) {
    static_cast<PcmStreamerService*>(arg)->TaskLoop();
}

void PcmStreamerService::TaskLoop() {
    while (true) {
        streamer_.PumpOnce(1024);
        if (stop_) break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    stop_ = false;  // 通知 Stop() 任务已退出
    vTaskDelete(nullptr);
}

#endif  // ESP_PLATFORM
