// M2.6 采集→队列→写卡→安全停止 的宿主机集成测试（假输入 + MemoryStorage）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/local_recorder_test.cc main/audio/local_recorder.cc main/audio/recording_sink.cc \
//       main/audio/storage.cc main/audio/wav_writer.cc main/audio/pcm_ring_buffer.cc \
//       -o /tmp/local_recorder_test
//   /tmp/local_recorder_test

#include "local_recorder.h"
#include "pcm_tap.h"
#include "storage.h"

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

void FeedFrames(LocalRecorder& rec, int16_t start, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        int16_t sample = static_cast<int16_t>(start + static_cast<int16_t>(i));
        PcmFrame f;
        f.samples = &sample;
        f.frames = 1;
        f.channels = 1;
        f.sample_rate = 16000;
        rec.OnPcm(f);
    }
}

void TestFullSessionSampleCompare() {
    MemoryStorage s;
    LocalRecorder rec;
    int faults = 0;
    rec.SetFaultCallback([&](const std::string&) { ++faults; });
    CHECK(rec.Start(&s, "dir", "session-1", {16000, 1, 16}, true, 1700000000000LL,
                    /*ring_frames=*/4096));

    const size_t total = 2000;
    // 交替：喂 1000 帧，排空一步，再喂 1000 帧（模拟写卡任务）。
    FeedFrames(rec, 0, 1000);
    CHECK(rec.PumpOnce(1700000000000LL, 1024) > 0);
    FeedFrames(rec, 1000, 1000);

    const SessionMetadata meta = rec.Stop();
    CHECK(meta.status == WavStatus::kOk);
    CHECK(meta.frames_written == total);
    CHECK(faults == 0);

    const auto st = rec.GetStats();
    CHECK(st.frames_in == total);
    CHECK(st.frames_written == total);
    CHECK(st.frames_dropped == 0);

    std::vector<uint8_t> bytes;
    CHECK(s.ReadFile("dir/session-1.wav", &bytes));
    const ParsedWav p = ParseWav(bytes);
    CHECK(p.ok);
    CHECK(p.samples.size() == total);
    bool match = true;
    for (size_t i = 0; i < p.samples.size(); ++i) {
        if (p.samples[i] != static_cast<int16_t>(i)) { match = false; break; }
    }
    CHECK(match);
    // 无残留临时文件
    CHECK(!s.Exists("dir/session-1.wav.tmp"));
}

void TestSlowWriteDoesNotBlockAndCountsDrops() {
    MemoryStorage s;
    LocalRecorder rec;
    int overflow_faults = 0;
    rec.SetFaultCallback([&](const std::string& m) {
        if (m == "ring_overflow") ++overflow_faults;
    });
    CHECK(rec.Start(&s, "dir", "session-2", {16000, 1, 16}, false, 0, /*ring_frames=*/64));

    // 暂停写卡（模拟慢写）：喂 200 帧，环形缓冲只有 64 → 立即返回、计数丢弃。
    FeedFrames(rec, 0, 200);
    auto st = rec.GetStats();
    CHECK(st.frames_in == 200);
    CHECK(st.frames_dropped == 200 - 64);
    CHECK(st.queue_peak == 64);
    CHECK(overflow_faults > 0);

    const SessionMetadata meta = rec.Stop();
    CHECK(meta.status == WavStatus::kOk);
    // 只写出缓冲内的 64 帧（其余已计丢）
    CHECK(meta.frames_written == 64);
}

void TestStorageErrorReported() {
    MemoryStorage s;
    LocalRecorder rec;
    int write_faults = 0;
    rec.SetFaultCallback([&](const std::string& m) {
        if (m == "write_failed") ++write_faults;
    });
    CHECK(rec.Start(&s, "dir", "session-3", {16000, 1, 16}, false, 0, 256));
    FeedFrames(rec, 0, 100);
    s.card_removed = true;  // 拔卡
    rec.PumpOnce(0, 1024);
    CHECK(write_faults > 0);
    CHECK(rec.GetStats().storage_error);
    rec.Stop();
}

void TestConsecutiveSessionsNoResidue() {
    MemoryStorage s;
    for (int i = 0; i < 2; ++i) {
        LocalRecorder rec;
        const std::string id = "sess-" + std::to_string(i);
        CHECK(rec.Start(&s, "dir", id, {16000, 1, 16}, false, 0, 1024));
        FeedFrames(rec, 0, 500);
        const SessionMetadata meta = rec.Stop();
        CHECK(meta.status == WavStatus::kOk);
        CHECK(s.Exists("dir/" + id + ".wav"));
        CHECK(!s.Exists("dir/" + id + ".wav.tmp"));
    }
    // 两个会话文件都在
    CHECK(s.Exists("dir/sess-0.wav"));
    CHECK(s.Exists("dir/sess-1.wav"));
}

void TestMountFailures() {
    {
        MemoryStorage s;
        s.no_card = true;
        LocalRecorder rec;
        int mount_faults = 0;
        rec.SetFaultCallback([&](const std::string& m) {
            if (m == "mount_failed") ++mount_faults;
        });
        CHECK(rec.Start(&s, "dir", "x", {16000, 1, 16}, false, 0, 64) == false);
        CHECK(mount_faults == 1);
    }
    {
        MemoryStorage s;
        s.Mount();
        s.read_only = true;
        LocalRecorder rec;
        int ro_faults = 0;
        rec.SetFaultCallback([&](const std::string& m) {
            if (m == "storage_not_writable") ++ro_faults;
        });
        CHECK(rec.Start(&s, "dir", "x", {16000, 1, 16}, false, 0, 64) == false);
        CHECK(ro_faults == 1);
    }
}

void TestStopBeforeStart() {
    LocalRecorder rec;
    const SessionMetadata meta = rec.Stop();
    CHECK(meta.status == WavStatus::kNotOpened);
}

void TestChannelDownmixToMono() {
    // 双声道源（麦 + AEC 参考）写单声道 WAV → 抽取麦克风声道。
    MemoryStorage s;
    LocalRecorder rec;
    CHECK(rec.Start(&s, "dir", "downmix", {16000, 1, 16}, false, 0, 1024));
    for (size_t i = 0; i < 100; ++i) {
        int16_t buf[2] = {static_cast<int16_t>(i), static_cast<int16_t>(1000 + i)};
        PcmFrame f;
        f.samples = buf;
        f.frames = 1;
        f.channels = 2;
        f.sample_rate = 16000;
        rec.OnPcm(f);
    }
    const SessionMetadata meta = rec.Stop();
    CHECK(meta.status == WavStatus::kOk);
    CHECK(meta.frames_written == 100);
    std::vector<uint8_t> bytes;
    CHECK(s.ReadFile("dir/downmix.wav", &bytes));
    const ParsedWav p = ParseWav(bytes);
    CHECK(p.ok && p.samples.size() == 100);
    bool ok = true;
    for (size_t i = 0; i < p.samples.size(); ++i) {
        if (p.samples[i] != static_cast<int16_t>(i)) { ok = false; break; }
    }
    CHECK(ok);  // 录到的是麦克风声道，而非交错的参考声道
}

void TestChannelMismatchRejected() {
    // 单声道源写双声道 WAV → 拒绝（不越界读），计入 channel_mismatch。
    MemoryStorage s;
    LocalRecorder rec;
    CHECK(rec.Start(&s, "dir", "mismatch", {16000, 2, 16}, false, 0, 1024));
    int16_t mono = 5;
    PcmFrame f;
    f.samples = &mono;
    f.frames = 1;
    f.channels = 1;
    f.sample_rate = 16000;
    rec.OnPcm(f);
    CHECK(rec.GetStats().frames_channel_mismatch == 1);
    rec.Stop();
}

void TestWriteFailureCounted() {
    MemoryStorage s;
    LocalRecorder rec;
    CHECK(rec.Start(&s, "dir", "wfail", {16000, 1, 16}, false, 0, 256));
    FeedFrames(rec, 0, 100);
    s.card_removed = true;  // 写盘失败
    rec.PumpOnce(0, 1024);
    const auto st = rec.GetStats();
    CHECK(st.storage_error);
    CHECK(st.frames_write_failed >= 100);  // 出队但写失败的帧被计入丢失
    rec.Stop();
}

}  // namespace

int main() {
    TestFullSessionSampleCompare();
    TestSlowWriteDoesNotBlockAndCountsDrops();
    TestStorageErrorReported();
    TestConsecutiveSessionsNoResidue();
    TestMountFailures();
    TestStopBeforeStart();
    TestChannelDownmixToMono();
    TestChannelMismatchRejected();
    TestWriteFailureCounted();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
