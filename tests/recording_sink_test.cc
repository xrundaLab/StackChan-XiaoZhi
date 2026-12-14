// M2.5 录音写入器 / 周期同步 / 崩溃恢复的宿主机测试（MemoryStorage 替身）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/recording_sink_test.cc main/audio/recording_sink.cc main/audio/storage.cc \
//       main/audio/wav_writer.cc -o /tmp/recording_sink_test
//   /tmp/recording_sink_test

#include "recording_sink.h"
#include "storage.h"
#include "wav_writer.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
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

void PutU16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
void PutU32(uint8_t* p, uint32_t v) {
    p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}

struct ParsedWav {
    bool ok = false;
    uint32_t data_size = 0;
    std::vector<int16_t> samples;
};

ParsedWav ParseWav(const std::vector<uint8_t>& b) {
    ParsedWav p;
    if (b.size() < 44) return p;
    if (std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4) ||
        std::memcmp(b.data() + 12, "fmt ", 4) || std::memcmp(b.data() + 36, "data", 4)) {
        return p;
    }
    p.data_size = static_cast<uint32_t>(b[40]) | (static_cast<uint32_t>(b[41]) << 8) |
                  (static_cast<uint32_t>(b[42]) << 16) | (static_cast<uint32_t>(b[43]) << 24);
    if (b.size() < 44 + p.data_size) return p;
    p.samples.resize(p.data_size / 2);
    std::memcpy(p.samples.data(), b.data() + 44, p.data_size);
    p.ok = true;
    return p;
}

// 模拟崩溃：写占位头 + 原始 PCM + 可选残帧（头大小保持 0，未 Finalize）。
void WriteTempWav(MemoryStorage& s, const std::string& path, const std::vector<int16_t>& pcm,
                  size_t extra_bytes = 0, bool corrupt = false) {
    auto f = s.Open(path);
    uint8_t h[44] = {};
    if (!corrupt) {
        std::memcpy(h + 0, "RIFF", 4);
        std::memcpy(h + 8, "WAVE", 4);
        std::memcpy(h + 12, "fmt ", 4);
        PutU32(h + 16, 16);
        PutU16(h + 20, 1);
        PutU16(h + 22, 1);
        PutU32(h + 24, 16000);
        PutU32(h + 28, 32000);
        PutU16(h + 32, 2);
        PutU16(h + 34, 16);
        std::memcpy(h + 36, "data", 4);
        // 大小留 0（崩溃发生在 Finalize 回填前）
    } else {
        std::memset(h, 0xAB, sizeof(h));
    }
    f->Write(h, sizeof(h));
    if (!pcm.empty()) f->Write(pcm.data(), pcm.size() * sizeof(int16_t));
    if (extra_bytes > 0) {
        std::vector<uint8_t> z(extra_bytes, 0);
        f->Write(z.data(), z.size());
    }
    f->Close();
}

void TestNormalSession() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    RecordingSink rs;
    CHECK(rs.Open(&s, "dir", "sess1", {16000, 1, 16}, true, 1700000000000LL));

    std::vector<int16_t> pcm(160000);
    for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = static_cast<int16_t>((i * 13) % 2000 - 1000);
    CHECK(rs.WriteSamples(pcm.data(), pcm.size()));

    // 周期同步：未到周期不同步，到周期同步
    CHECK(rs.MaybeSync(1700000000000LL + 1000) == false);
    CHECK(rs.MaybeSync(1700000000000LL + 6000) == true);

    const SessionMetadata meta = rs.Finalize();
    CHECK(meta.status == WavStatus::kOk);
    CHECK(meta.frames_written == 160000);
    CHECK(s.Exists("dir/sess1.wav"));
    CHECK(!s.Exists("dir/sess1.wav.tmp"));

    std::vector<uint8_t> bytes;
    CHECK(s.ReadFile("dir/sess1.wav", &bytes));
    const ParsedWav p = ParseWav(bytes);
    CHECK(p.ok);
    CHECK(p.data_size == 320000);
    CHECK(p.samples == pcm);
}

void TestRecoverEmptyHeaderOnly() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    WriteTempWav(s, "dir/a.wav.tmp", {}, 0);
    const RecoveryResult r = RecordingSink::Recover(&s, "dir");
    CHECK(r.recovered.size() == 1);
    CHECK(r.truncated.empty());
    CHECK(s.Exists("dir/a.wav"));
    CHECK(!s.Exists("dir/a.wav.tmp"));
}

void TestRecoverTruncatesPartialFrame() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    std::vector<int16_t> pcm(100, 7);  // 200 字节
    WriteTempWav(s, "dir/b.wav.tmp", pcm, /*extra_bytes=*/1);  // +1 残帧
    const RecoveryResult r = RecordingSink::Recover(&s, "dir");
    CHECK(r.recovered.size() == 1);
    CHECK(r.truncated.size() == 1);
    std::vector<uint8_t> bytes;
    CHECK(s.ReadFile("dir/b.wav", &bytes));
    const ParsedWav p = ParseWav(bytes);
    CHECK(p.ok);
    CHECK(p.data_size == 200);  // 截断到完整样本
    CHECK(p.samples == pcm);
}

void TestRecoverCorruptedKept() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    WriteTempWav(s, "dir/bad.wav.tmp", {}, 0, /*corrupt=*/true);
    const RecoveryResult r = RecordingSink::Recover(&s, "dir");
    CHECK(r.recovered.empty());
    CHECK(r.corrupted.size() == 1);
    CHECK(s.Exists("dir/bad.wav.tmp"));  // 损坏文件原样保留
    CHECK(!s.Exists("dir/bad.wav"));
}

void TestRecoverIdempotentAndIsolated() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    WriteTempWav(s, "dir/c.wav.tmp", std::vector<int16_t>(10, 1), 0);
    // 其它文件不应受影响
    auto other = s.Open("dir/other.txt");
    const char t[] = "keep";
    other->Write(t, 4);
    other->Close();
    auto keep = s.Open("dir/keep.wav");
    keep->Write(t, 4);
    keep->Close();

    const RecoveryResult r1 = RecordingSink::Recover(&s, "dir");
    CHECK(r1.recovered.size() == 1);
    const RecoveryResult r2 = RecordingSink::Recover(&s, "dir");  // 幂等
    CHECK(r2.recovered.empty());
    CHECK(s.Exists("dir/other.txt"));
    CHECK(s.Exists("dir/keep.wav"));
    std::vector<uint8_t> o;
    CHECK(s.ReadFile("dir/other.txt", &o) && o.size() == 4);
}

void TestFinalizeRenameFailureKeepsTemp() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    s.fail_rename = true;
    RecordingSink rs;
    CHECK(rs.Open(&s, "dir", "sess2", {16000, 1, 16}, false, 0));
    CHECK(rs.WriteSamples(nullptr, 0) == true);  // 空写非错误
    const SessionMetadata meta = rs.Finalize();
    CHECK(meta.status == WavStatus::kRenameFailed);
    CHECK(s.Exists("dir/sess2.wav.tmp"));  // 保留供恢复
}

}  // namespace

int main() {
    TestNormalSession();
    TestRecoverEmptyHeaderOnly();
    TestRecoverTruncatesPartialFrame();
    TestRecoverCorruptedKept();
    TestRecoverIdempotentAndIsolated();
    TestFinalizeRenameFailureKeepsTemp();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
