#include "wav_writer.h"

#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstring>

#ifdef ESP_PLATFORM
#include <esp_random.h>
#else
#include <random>
#endif

namespace {

// 进程级随机盐：未同步时钟下用于降低跨重启会话 ID 重名（否则 U000000 会覆盖旧录音）。
uint32_t SessionSalt() {
#ifdef ESP_PLATFORM
    return esp_random();
#else
    std::random_device rd;
    return rd();
#endif
}

void PutU16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
}

void PutU32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFF);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFF);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFF);
}

constexpr size_t kHeaderSize = 44;

}  // namespace

const char* WavStatusName(WavStatus status) {
    switch (status) {
        case WavStatus::kOk: return "ok";
        case WavStatus::kNotOpened: return "not_opened";
        case WavStatus::kInvalidFormat: return "invalid_format";
        case WavStatus::kEmptyRecording: return "empty_recording";
        case WavStatus::kShortWrite: return "short_write";
        case WavStatus::kCloseFailed: return "close_failed";
        case WavStatus::kRenameFailed: return "rename_failed";
    }
    return "unknown";
}

uint32_t WavWriter::Crc32Update(uint32_t crc, const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc;
}

std::string WavWriter::MakeSessionId(bool time_synced, int64_t epoch_ms) {
    static std::atomic<uint32_t> seq{0};
    const unsigned n = static_cast<unsigned>(seq.fetch_add(1, std::memory_order_relaxed) % 1000000u);
    static const uint32_t salt = SessionSalt();
    char buf[48];
    if (time_synced) {
        // 用 32 位秒级时间戳，避免 nano printf 不支持 %lld 的问题。
        std::snprintf(buf, sizeof(buf), "S%010u-%06u",
                      static_cast<unsigned>(epoch_ms / 1000), n);
    } else {
        // 未同步时钟：加运行时随机盐，降低跨重启重名覆盖已录音文件的概率。
        std::snprintf(buf, sizeof(buf), "U%08x-%06u", static_cast<unsigned>(salt), n);
    }
    return std::string(buf);
}

bool WavWriter::Open(WavFileSink* sink, const WavFormat& format, const std::string& session_id,
                     bool time_synced, int64_t start_epoch_ms) {
    if (sink == nullptr || !format.IsValid()) {
        meta_ = SessionMetadata{};
        meta_.status = WavStatus::kInvalidFormat;
        return false;
    }
    sink_ = sink;
    format_ = format;
    meta_ = SessionMetadata{};
    meta_.session_id = session_id;
    meta_.time_synced = time_synced;
    meta_.start_epoch_ms = time_synced ? start_epoch_ms : 0;
    meta_.format = format;
    crc_ = 0xFFFFFFFFu;
    failed_ = false;

    header_written_ = WriteHeader();
    if (!header_written_) {
        failed_ = true;
        meta_.status = WavStatus::kShortWrite;
    }
    return header_written_;
}

bool WavWriter::WriteHeader() {
    const uint16_t block_align = static_cast<uint16_t>(format_.channels * format_.bits_per_sample / 8);
    const uint32_t byte_rate = static_cast<uint32_t>(format_.sample_rate) * block_align;

    uint8_t h[kHeaderSize];
    std::memset(h, 0, sizeof(h));
    std::memcpy(h + 0, "RIFF", 4);
    PutU32(h + 4, 0);  // 回填
    std::memcpy(h + 8, "WAVE", 4);
    std::memcpy(h + 12, "fmt ", 4);
    PutU32(h + 16, 16);                                          // fmt chunk size
    PutU16(h + 20, 1);                                           // PCM
    PutU16(h + 22, static_cast<uint16_t>(format_.channels));
    PutU32(h + 24, static_cast<uint32_t>(format_.sample_rate));
    PutU32(h + 28, byte_rate);
    PutU16(h + 32, block_align);
    PutU16(h + 34, static_cast<uint16_t>(format_.bits_per_sample));
    std::memcpy(h + 36, "data", 4);
    PutU32(h + 40, 0);  // 回填

    return sink_->Write(h, sizeof(h)) == sizeof(h);
}

bool WavWriter::WriteSamples(const int16_t* interleaved, size_t frames) {
    if (sink_ == nullptr || !header_written_) {
        meta_.status = WavStatus::kNotOpened;
        return false;
    }
    if (interleaved == nullptr || frames == 0) {
        return true;  // 空写非错误
    }
    const size_t block_align = static_cast<size_t>(format_.channels) * (format_.bits_per_sample / 8);
    const size_t bytes = frames * block_align;

    const size_t written = sink_->Write(interleaved, bytes);
    const size_t complete_frames = written / block_align;
    if (complete_frames > 0) {
        crc_ = Crc32Update(crc_, reinterpret_cast<const uint8_t*>(interleaved), complete_frames * block_align);
        meta_.frames_written += complete_frames;
    }
    if (written < bytes) {
        // 短写：只承认完整帧，标记失败，不静默继续。
        failed_ = true;
        meta_.status = WavStatus::kShortWrite;
        return false;
    }
    return true;
}

bool WavWriter::PatchSizes() {
    const uint32_t data_bytes =
        static_cast<uint32_t>(meta_.frames_written) * static_cast<uint32_t>(format_.channels) *
        static_cast<uint32_t>(format_.bits_per_sample / 8);
    meta_.data_bytes = data_bytes;

    uint8_t b4[4];
    if (!sink_->Seek(4)) return false;
    PutU32(b4, 36u + data_bytes);
    if (sink_->Write(b4, sizeof(b4)) != sizeof(b4)) return false;

    if (!sink_->Seek(40)) return false;
    PutU32(b4, data_bytes);
    if (sink_->Write(b4, sizeof(b4)) != sizeof(b4)) return false;
    return true;
}

SessionMetadata WavWriter::Finalize() {
    if (sink_ == nullptr) {
        meta_.status = WavStatus::kNotOpened;
        return meta_;
    }

    if (failed_) {
        meta_.status = WavStatus::kShortWrite;
    } else if (meta_.frames_written == 0) {
        meta_.status = WavStatus::kEmptyRecording;
    } else {
        meta_.status = WavStatus::kOk;
    }

    if (format_.sample_rate > 0) {
        meta_.duration_ms = static_cast<uint64_t>(meta_.frames_written) * 1000u /
                            static_cast<uint64_t>(format_.sample_rate);
    }
    if (meta_.time_synced) {
        meta_.end_epoch_ms = meta_.start_epoch_ms + static_cast<int64_t>(meta_.duration_ms);
    }
    meta_.payload_crc32 = ~crc_;

    if (header_written_ && !PatchSizes()) {
        if (meta_.status == WavStatus::kOk) {
            meta_.status = WavStatus::kShortWrite;
        }
    }

    const bool closed = sink_->Close();
    if (!closed) {
        meta_.status = WavStatus::kCloseFailed;
    }
    sink_ = nullptr;
    return meta_;
}
