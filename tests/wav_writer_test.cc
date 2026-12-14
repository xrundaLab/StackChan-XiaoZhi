// M2.3 可校验 WAV 写入的宿主机测试（不依赖 ESP-IDF / 硬件 / SD 驱动）。
//
// 构建与运行：
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/wav_writer_test.cc main/audio/wav_writer.cc -o /tmp/wav_writer_test
//   /tmp/wav_writer_test

#include "wav_writer.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool cond, const char* what, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL (line %d): %s\n", line, what);
    }
}

#define CHECK(cond) Check((cond), #cond, __LINE__)

// 可替换文件接口的内存实现（测试替身）。
class MemorySink : public WavFileSink {
public:
    std::vector<uint8_t> data;
    size_t pos = 0;
    size_t max_write = std::numeric_limits<size_t>::max();
    bool close_ok = true;

    size_t Write(const void* p, size_t len) override {
        if (len > max_write) len = max_write;
        if (pos + len > data.size()) data.resize(pos + len);
        std::memcpy(data.data() + pos, p, len);
        pos += len;
        return len;
    }
    bool Seek(uint32_t offset) override {
        pos = offset;
        if (pos > data.size()) data.resize(pos);
        return true;
    }
    uint32_t Tell() const override { return static_cast<uint32_t>(pos); }
    bool Close() override { return close_ok; }
};

// 独立 WAV 解析器（与写入器无共享代码）。
struct ParsedWav {
    bool ok = false;
    const char* err = "";
    uint32_t riff_size = 0;
    uint32_t data_size = 0;
    uint16_t audio_format = 0;
    uint16_t channels = 0;
    uint16_t bits = 0;
    uint32_t sample_rate = 0;
    std::vector<int16_t> samples;
};

uint16_t U16(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint16_t>(b[o] | (b[o + 1] << 8));
}
uint32_t U32(const std::vector<uint8_t>& b, size_t o) {
    return static_cast<uint32_t>(b[o]) | (static_cast<uint32_t>(b[o + 1]) << 8) |
           (static_cast<uint32_t>(b[o + 2]) << 16) | (static_cast<uint32_t>(b[o + 3]) << 24);
}

ParsedWav ParseWav(const std::vector<uint8_t>& b) {
    ParsedWav p;
    if (b.size() < 44) { p.err = "too small"; return p; }
    if (std::memcmp(b.data() + 0, "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0) {
        p.err = "riff/wave";
        return p;
    }
    if (std::memcmp(b.data() + 12, "fmt ", 4) != 0) { p.err = "fmt"; return p; }
    p.riff_size = U32(b, 4);
    p.audio_format = U16(b, 20);
    p.channels = U16(b, 22);
    p.sample_rate = U32(b, 24);
    p.bits = U16(b, 34);
    if (std::memcmp(b.data() + 36, "data", 4) != 0) { p.err = "data"; return p; }
    p.data_size = U32(b, 40);
    if (b.size() != 44 + p.data_size) { p.err = "size mismatch"; return p; }
    p.samples.resize(p.data_size / sizeof(int16_t));
    std::memcpy(p.samples.data(), b.data() + 44, p.data_size);
    p.ok = true;
    return p;
}

// 表驱动 CRC32（与写入器的逐位实现不同结构，作为独立校验）。
uint32_t Crc32Ref(const std::vector<uint8_t>& data) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (uint8_t byte : data) crc = table[(crc ^ byte) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

std::vector<uint8_t> ToBytes(const std::vector<int16_t>& pcm) {
    std::vector<uint8_t> bytes(pcm.size() * sizeof(int16_t));
    std::memcpy(bytes.data(), pcm.data(), bytes.size());
    return bytes;
}

void TestTenSecondsMono() {
    MemorySink sink;
    WavWriter w;
    const int64_t start = 1700000000000LL;
    const std::string id = WavWriter::MakeSessionId(true, start);
    CHECK(w.Open(&sink, {16000, 1, 16}, id, true, start));

    std::vector<int16_t> pcm(160000);  // 10 s
    for (size_t i = 0; i < pcm.size(); ++i) {
        pcm[i] = static_cast<int16_t>(static_cast<int>(i * 7 % 1000) - 500);
    }
    CHECK(w.WriteSamples(pcm.data(), pcm.size()));

    const SessionMetadata meta = w.Finalize();
    CHECK(meta.status == WavStatus::kOk);
    CHECK(meta.frames_written == 160000);
    CHECK(meta.data_bytes == 320000);
    CHECK(meta.duration_ms == 10000);
    CHECK(meta.time_synced);
    CHECK(meta.end_epoch_ms == meta.start_epoch_ms + 10000);
    CHECK(meta.session_id == id);

    const ParsedWav p = ParseWav(sink.data);
    CHECK(p.ok);
    CHECK(p.audio_format == 1);
    CHECK(p.channels == 1);
    CHECK(p.bits == 16);
    CHECK(p.sample_rate == 16000);
    CHECK(p.data_size == 320000);
    CHECK(p.samples.size() == 160000);
    CHECK(p.samples == pcm);
    CHECK(p.riff_size == 320000u + 36u);

    // 独立 CRC 校验
    CHECK(meta.payload_crc32 == Crc32Ref(ToBytes(pcm)));
}

void TestStereo() {
    MemorySink sink;
    WavWriter w;
    CHECK(w.Open(&sink, {16000, 2, 16}, "stereo", false, 0));
    std::vector<int16_t> pcm(320 * 2);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = static_cast<int16_t>(i % 300);
    CHECK(w.WriteSamples(pcm.data(), 320));
    const SessionMetadata meta = w.Finalize();
    CHECK(meta.data_bytes == 320u * 2u * 2u);
    const ParsedWav p = ParseWav(sink.data);
    CHECK(p.ok && p.channels == 2 && p.data_size == 1280);
    CHECK(p.samples == pcm);
}

void TestEmptyRecording() {
    MemorySink sink;
    WavWriter w;
    CHECK(w.Open(&sink, {16000, 1, 16}, "empty", false, 0));
    const SessionMetadata meta = w.Finalize();
    CHECK(meta.status == WavStatus::kEmptyRecording);
    CHECK(meta.frames_written == 0);
    CHECK(meta.data_bytes == 0);
    const ParsedWav p = ParseWav(sink.data);
    CHECK(p.ok && p.data_size == 0 && p.samples.empty());
}

void TestShortWrite() {
    MemorySink sink;
    WavWriter w;
    CHECK(w.Open(&sink, {16000, 1, 16}, "short", false, 0));
    sink.max_write = 1000;  // 人为短写
    std::vector<int16_t> pcm(160000, 1);
    CHECK(w.WriteSamples(pcm.data(), pcm.size()) == false);
    const SessionMetadata meta = w.Finalize();
    CHECK(meta.status == WavStatus::kShortWrite);
    CHECK(meta.frames_written == 500);  // 只承认完整帧（1000 字节 / 2）
    CHECK(meta.data_bytes == 1000);
}

void TestCloseFailure() {
    MemorySink sink;
    sink.close_ok = false;
    WavWriter w;
    CHECK(w.Open(&sink, {16000, 1, 16}, "close", false, 0));
    std::vector<int16_t> pcm(10, 0);
    CHECK(w.WriteSamples(pcm.data(), pcm.size()));
    const SessionMetadata meta = w.Finalize();
    CHECK(meta.status == WavStatus::kCloseFailed);
}

void TestTimeNotSynced() {
    MemorySink sink;
    WavWriter w;
    CHECK(w.Open(&sink, {16000, 1, 16}, "unsync", false, 123456));
    std::vector<int16_t> pcm(100, 0);
    CHECK(w.WriteSamples(pcm.data(), pcm.size()));
    const SessionMetadata meta = w.Finalize();
    CHECK(!meta.time_synced);
    CHECK(meta.start_epoch_ms == 0);
    CHECK(meta.end_epoch_ms == 0);
    CHECK(meta.duration_ms == 6);  // 100 帧 / 16kHz = 6.25ms
}

void TestSameSecondUniqueIds() {
    const std::string a = WavWriter::MakeSessionId(true, 1700000000000LL);
    const std::string b = WavWriter::MakeSessionId(true, 1700000000000LL);
    CHECK(a != b);  // 同秒两次录音不覆盖
    const std::string c = WavWriter::MakeSessionId(false, 0);
    const std::string d = WavWriter::MakeSessionId(false, 0);
    CHECK(c != d);
    CHECK(c.rfind("U", 0) == 0);
    CHECK(c.size() >= 10);  // U + 8 位随机盐 + "-" + 序号，降低跨重启重名
    CHECK(a.rfind("S", 0) == 0);
}

void TestInvalidAndNotOpened() {
    MemorySink sink;
    WavWriter w;
    CHECK(w.Open(nullptr, {16000, 1, 16}, "x", false, 0) == false);
    CHECK(w.Open(&sink, {16000, 1, 8}, "x", false, 0) == false);  // 仅支持 16bit

    WavWriter w2;
    const SessionMetadata meta = w2.Finalize();
    CHECK(meta.status == WavStatus::kNotOpened);
    CHECK(w2.WriteSamples(nullptr, 0) == false);
}

}  // namespace

int main() {
    TestTenSecondsMono();
    TestStereo();
    TestEmptyRecording();
    TestShortWrite();
    TestCloseFailure();
    TestTimeNotSynced();
    TestSameSecondUniqueIds();
    TestInvalidAndNotOpened();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
