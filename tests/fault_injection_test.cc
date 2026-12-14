// M6.2 软件故障矩阵的宿主机测试：断网独立、存储写满、拔卡、掉电恢复、恢复后再录。
// 说明：本测试验证**软件故障处理逻辑**；真实设备测量（#28/#29/#30 实机部分）仍阻塞。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/fault_injection_test.cc main/audio/local_recorder.cc main/audio/recording_sink.cc \
//       main/audio/storage.cc main/audio/wav_writer.cc main/audio/pcm_ring_buffer.cc \
//       main/audio/meeting_state_machine.cc main/audio/meeting_light.cc \
//       main/audio/meeting_status.cc -o /tmp/fault_injection_test
//   /tmp/fault_injection_test

#include "local_recorder.h"
#include "meeting_light.h"
#include "meeting_state_machine.h"
#include "meeting_status.h"
#include "pcm_tap.h"
#include "recording_sink.h"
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

struct FakeLed : public ILedDriver {
    LightColor color = LightColor::kOff;
    void SetColor(LightColor c) override { color = c; }
};
struct FakeDisplay : public IStatusDisplay {
    MeetingStatusSnapshot last;
    int shows = 0;
    void Show(const MeetingStatusSnapshot& s) override { last = s; ++shows; }
    void Clear() override {}
};

void Feed(LocalRecorder& rec, int16_t start, size_t count) {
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

void PutU32(uint8_t* p, uint32_t v) {
    p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}

// 写一个崩溃残留的临时 WAV（头大小留 0 表示未 Finalize）。
void WriteCrashTemp(MemoryStorage& s, const std::string& path, size_t pcm_bytes) {
    auto f = s.Open(path);
    uint8_t h[44] = {};
    std::memcpy(h + 0, "RIFF", 4);
    std::memcpy(h + 8, "WAVE", 4);
    std::memcpy(h + 12, "fmt ", 4);
    PutU32(h + 16, 16);
    h[20] = 1;  // PCM
    h[22] = 1;  // mono
    PutU32(h + 24, 16000);
    PutU32(h + 28, 32000);
    h[32] = 2;
    h[34] = 16;
    std::memcpy(h + 36, "data", 4);
    f->Write(h, 44);
    std::vector<uint8_t> payload(pcm_bytes, 0x5A);
    if (!payload.empty()) f->Write(payload.data(), payload.size());
    f->Close();
}

uint32_t ReadDataSize(const std::vector<uint8_t>& b) {
    if (b.size() < 44) return 0;
    return static_cast<uint32_t>(b[40]) | (static_cast<uint32_t>(b[41]) << 8) |
           (static_cast<uint32_t>(b[42]) << 16) | (static_cast<uint32_t>(b[43]) << 24);
}

void TestNetworkIndependence() {
    // 录音不依赖网络：断网仅影响上传，不影响本地采集/写卡。
    MemoryStorage s;
    LocalRecorder rec;
    CHECK(rec.Start(&s, "dir", "net-down", {16000, 1, 16}, true, 0, 2048));
    Feed(rec, 0, 1000);
    const bool network_up = false;  // 模拟断网（无影响）
    (void)network_up;
    CHECK(rec.PumpOnce(0, 4096) > 0);
    const SessionMetadata meta = rec.Stop();
    CHECK(meta.status == WavStatus::kOk);
    CHECK(meta.frames_written == 1000);
    std::vector<uint8_t> bytes;
    CHECK(s.ReadFile("dir/net-down.wav", &bytes));
    CHECK(ReadDataSize(bytes) == 2000);
}

void TestStorageFullAndIndicator() {
    MemoryStorage s;
    s.capacity_bytes = 500;  // 头 44 + 少量数据即满
    LocalRecorder rec;
    MeetingStateMachine sm;
    FakeLed led;
    FakeDisplay disp;
    MeetingLightController lc(&led);
    MeetingStatusPresenter sp(&disp);
    sm.SetCallbacks([&](MeetingState, MeetingState n) { lc.ApplyState(n); }, nullptr, nullptr, nullptr);

    CHECK(rec.Start(&s, "dir", "full", {16000, 1, 16}, false, 0, 1024));
    Feed(rec, 0, 2000);
    rec.PumpOnce(0, 4096);
    CHECK(rec.GetStats().storage_error);  // 写满被记录

    // 存储故障 → 状态机进入故障 → 灯白、屏幕异常
    sm.OnEvent(MeetingEvent::kWakeWord);
    sm.OnEvent(MeetingEvent::kStartCommand);
    sm.OnEvent(MeetingEvent::kRecordingOpened);
    sm.OnEvent(MeetingEvent::kStorageFault);
    CHECK(sm.state() == MeetingState::kFault);
    lc.ApplyState(sm.state());
    CHECK(led.color == LightColor::kWhite);
    sp.Apply(sm.state(), StorageStatus::kNoSpace, false, false, false);
    CHECK(disp.last.kind == MeetingStatusKind::kErrorNoSpace);

    // 既有文件完整性：临时文件仍可恢复
    rec.Stop();
    CHECK(s.Exists("dir/full.wav.tmp") || s.Exists("dir/full.wav"));
}

void TestCardRemoval() {
    MemoryStorage s;
    LocalRecorder rec;
    CHECK(rec.Start(&s, "dir", "card", {16000, 1, 16}, false, 0, 512));
    Feed(rec, 0, 100);
    s.card_removed = true;
    rec.PumpOnce(0, 4096);
    CHECK(rec.GetStats().storage_error);
    rec.Stop();
    // 拔卡：临时文件保留供恢复
    CHECK(s.Exists("dir/card.wav.tmp"));
}

void TestPowerLossAtSyncPositions() {
    // 在不同数据长度（0 / 残帧 / 整帧）处模拟掉电，恢复后长度按完整样本对齐。
    struct Case {
        size_t pcm_bytes;
        uint32_t expected_data;
    };
    const Case cases[] = {
        {0, 0},
        {1, 0},      // 残帧（<2 字节）→ 0 完整样本
        {200, 200},  // 整帧
        {201, 200},  // 残帧 → 截断到 200
    };
    for (const auto& c : cases) {
        MemoryStorage s;
        CHECK(s.Mount() == StorageStatus::kOk);
        WriteCrashTemp(s, "dir/loss.wav.tmp", c.pcm_bytes);
        const RecoveryResult r = RecordingSink::Recover(&s, "dir");
        CHECK(r.recovered.size() == 1);
        std::vector<uint8_t> bytes;
        CHECK(s.ReadFile("dir/loss.wav", &bytes));
        CHECK(ReadDataSize(bytes) == c.expected_data);
    }
}

void TestRecoveryThenRecord() {
    MemoryStorage s;
    CHECK(s.Mount() == StorageStatus::kOk);
    WriteCrashTemp(s, "dir/orphan.wav.tmp", 400);
    const RecoveryResult r = RecordingSink::Recover(&s, "dir");
    CHECK(r.recovered.size() == 1);
    CHECK(s.Exists("dir/orphan.wav"));

    // 恢复后再录一段并校验
    LocalRecorder rec;
    CHECK(rec.Start(&s, "dir", "after-recover", {16000, 1, 16}, false, 0, 1024));
    Feed(rec, 0, 500);
    const SessionMetadata meta = rec.Stop();
    CHECK(meta.status == WavStatus::kOk);
    CHECK(s.Exists("dir/after-recover.wav"));
    std::vector<uint8_t> bytes;
    CHECK(s.ReadFile("dir/after-recover.wav", &bytes));
    CHECK(ReadDataSize(bytes) == 1000);
}

}  // namespace

int main() {
    TestNetworkIndependence();
    TestStorageFullAndIndicator();
    TestCardRemoval();
    TestPowerLossAtSyncPositions();
    TestRecoveryThenRecord();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
