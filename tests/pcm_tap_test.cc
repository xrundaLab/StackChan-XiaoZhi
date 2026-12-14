// M2.1 PcmTap 分流接口的宿主机测试（不依赖 ESP-IDF / 硬件）。
//
// 构建与运行：
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/pcm_tap_test.cc main/audio/pcm_tap.cc -o /tmp/pcm_tap_test
//   /tmp/pcm_tap_test
//
// 覆盖：
//   1. 1000 个有序帧：每帧只交付一次、序号连续 0..999、内容一致
//   2. 只开录音也持续读取（独立采集需求）
//   3. 无消费者时不读取
//   4. 开关录音/唤醒/AFE 时每帧只读一次
//   5. 注销后不再回调；重新注册序号归零
//   6. 读失败 / 暖机跳过可见计数（无重复读取）
//   7. 音频测试模式与录音不重复读取

#include "pcm_tap.h"

#include <cstdint>
#include <cstdio>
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

// 假 codec 源：生成确定性帧，内容 = 源序号，用于验证「每帧只读一次」。
struct FakePcmSource {
    uint32_t next_seq = 0;
    // 生成一帧（channels=2, frames=1），返回该帧的源序号。
    uint32_t Read(int16_t* buf) {
        const uint32_t seq = next_seq++;
        buf[0] = static_cast<int16_t>(seq);  // 左：麦克风
        buf[1] = static_cast<int16_t>(seq);  // 右：AEC 参考
        return seq;
    }
};

struct Recorded {
    int16_t content;   // 帧内容（来自假源）
    uint32_t tap_seq;  // 分流点分配的序号
};

// 镜像 AudioInputTask 的读麦判定与分发（不含 FreeRTOS 调度）。
// 所有消费者各占一路；每 Tick 最多读一次麦。
struct FanoutHarness {
    PcmTap tap;
    bool wake = false;
    bool afe = false;
    bool testing = false;

    uint32_t reads = 0;
    uint32_t wake_frames = 0;
    uint32_t afe_frames = 0;
    std::vector<Recorded> recorded;  // 录音消费者收到的帧

    bool Tick(FakePcmSource& src) {
        // 音频测试（60ms 分支）优先，且不与 10ms 录音路径重复读取。
        if (testing) {
            int16_t buf[2];
            src.Read(buf);
            ++reads;
            return true;
        }
        const bool rec = tap.IsActive();
        if (!PcmReadRequired(wake, afe, rec)) {
            return false;
        }
        int16_t buf[2];
        src.Read(buf);
        ++reads;  // 每 Tick 只读一次麦
        if (rec) {
            tap.Push(buf, /*frames=*/1, /*channels=*/2, /*sample_rate=*/16000);
        }
        if (wake) ++wake_frames;
        if (afe) ++afe_frames;
        return true;
    }

    // 安装录音消费者：校验帧元数据，记录内容与序号。
    bool RegisterRecorder() {
        return tap.Register([this](const PcmFrame& f) {
            CHECK(f.samples != nullptr);
            CHECK(f.frames == 1);
            CHECK(f.channels == 2);
            CHECK(f.sample_rate == 16000);
            recorded.push_back({f.samples[0], f.sequence});
        });
    }
};

void TestSequentialFrames() {
    FanoutHarness h;
    h.wake = true;
    h.afe = true;
    CHECK(h.RegisterRecorder());
    FakePcmSource src;
    for (int i = 0; i < 1000; ++i) {
        h.Tick(src);
    }
    CHECK(h.reads == 1000);
    CHECK(h.recorded.size() == 1000);
    CHECK(h.wake_frames == 1000);
    CHECK(h.afe_frames == 1000);
    // 每帧只交付一次，内容与序号均连续 0..999
    bool ok = true;
    for (uint32_t i = 0; i < h.recorded.size(); ++i) {
        if (h.recorded[i].content != static_cast<int16_t>(i) || h.recorded[i].tap_seq != i) {
            ok = false;
            break;
        }
    }
    CHECK(ok);
    CHECK(h.tap.GetStats().delivered == 1000);
}

void TestRecordingOnlyKeepsReading() {
    FanoutHarness h;
    h.wake = false;
    h.afe = false;
    CHECK(h.RegisterRecorder());
    FakePcmSource src;
    for (int i = 0; i < 1000; ++i) {
        h.Tick(src);
    }
    // 只开录音也必须持续读麦
    CHECK(h.reads == 1000);
    CHECK(h.recorded.size() == 1000);
    CHECK(h.wake_frames == 0);
    CHECK(h.afe_frames == 0);
    bool ok = true;
    for (uint32_t i = 0; i < h.recorded.size(); ++i) {
        if (h.recorded[i].content != static_cast<int16_t>(i)) {
            ok = false;
            break;
        }
    }
    CHECK(ok);
}

void TestNoConsumerNoRead() {
    FanoutHarness h;  // 无唤醒、无 AFE、无录音
    FakePcmSource src;
    for (int i = 0; i < 100; ++i) {
        CHECK(h.Tick(src) == false);
    }
    CHECK(h.reads == 0);
    CHECK(h.recorded.empty());
}

void TestToggleStatesReadOncePerFrame() {
    FanoutHarness h;
    FakePcmSource src;
    // 0..99 无消费者；100..599 录音开；600..799 录音关；800..999 录音再开
    for (int i = 0; i < 1000; ++i) {
        if (i == 100) {
            CHECK(h.RegisterRecorder());
        }
        if (i == 600) {
            CHECK(h.tap.Unregister());
        }
        if (i == 800) {
            CHECK(h.RegisterRecorder());  // 重新注册，tap 序号归零
        }
        h.Tick(src);
    }
    // 100..599 共 500 帧 + 800..999 共 200 帧
    CHECK(h.recorded.size() == 700);
    // 每帧只读一次：读取次数 = 需要读取的 Tick 数
    CHECK(h.reads == 700);
    // 无消费者时不读源，故 700 次读取的内容连续 0..699、无重复
    bool contiguous = true;
    for (uint32_t i = 0; i < h.recorded.size(); ++i) {
        if (h.recorded[i].content != static_cast<int16_t>(i)) {
            contiguous = false;
            break;
        }
    }
    CHECK(contiguous);
    // tap 序号：第一次注册 0..499，第二次注册重置为 0..199
    CHECK(h.recorded[0].tap_seq == 0);
    CHECK(h.recorded[499].tap_seq == 499);
    CHECK(h.recorded[500].tap_seq == 0);
    CHECK(h.recorded[699].tap_seq == 199);
}

void TestUnregisterSemantics() {
    PcmTap tap;
    int calls = 0;
    CHECK(tap.Register([&](const PcmFrame&) { ++calls; }));
    CHECK(tap.IsActive());
    int16_t buf[2] = {0, 0};
    CHECK(tap.Push(buf, 1, 2, 16000) == true);
    CHECK(calls == 1);
    CHECK(tap.Unregister() == true);
    CHECK(!tap.IsActive());
    // 注销后不再回调
    CHECK(tap.Push(buf, 1, 2, 16000) == false);
    CHECK(calls == 1);
    // 重复注销返回 false
    CHECK(tap.Unregister() == false);
    // 重新注册序号归零
    std::vector<uint32_t> seqs;
    CHECK(tap.Register([&](const PcmFrame& f) { seqs.push_back(f.sequence); }));
    tap.Push(buf, 1, 2, 16000);
    tap.Push(buf, 1, 2, 16000);
    CHECK(seqs.size() == 2);
    CHECK(seqs[0] == 0);
    CHECK(seqs[1] == 1);
}

void TestErrorAndWarmupCounters() {
    PcmTap tap;
    int calls = 0;
    CHECK(tap.Register([&](const PcmFrame&) { ++calls; }));
    auto s0 = tap.GetStats();
    CHECK(s0.delivered == 0 && s0.read_errors == 0 && s0.warmup_skips == 0);

    // 注入读失败
    int16_t buf[2] = {0, 0};
    tap.NoteReadError();
    auto s1 = tap.GetStats();
    CHECK(s1.read_errors == 1);
    CHECK(s1.warmup_skips == 0);
    // 读失败不产生交付
    CHECK(calls == 0);

    // 暖机跳过
    tap.NoteWarmupSkip();
    auto s2 = tap.GetStats();
    CHECK(s2.warmup_skips == 1);
    CHECK(s2.read_errors == 1);

    // 正常交付后 delivered 增加
    tap.Push(buf, 1, 2, 16000);
    CHECK(tap.GetStats().delivered == 1);
    CHECK(calls == 1);
}

void TestAudioTestingConflictNoDoubleRead() {
    FanoutHarness h;
    CHECK(h.RegisterRecorder());
    h.testing = true;  // 音频测试模式
    FakePcmSource src;
    for (int i = 0; i < 50; ++i) {
        h.Tick(src);
    }
    // 测试模式读取 50 次，但 10ms 录音路径不参与 → 录音消费者收不到帧
    CHECK(h.reads == 50);
    CHECK(h.recorded.empty());
    // 每 Tick 只读一次（不重复读取）
    CHECK(h.reads == 50);
}

// 边界：Register(nullptr) 应被拒绝
void TestNullSinkRejected() {
    PcmTap tap;
    CHECK(tap.Register(nullptr) == false);
    CHECK(!tap.IsActive());
}

}  // namespace

int main() {
    TestSequentialFrames();
    TestRecordingOnlyKeepsReading();
    TestNoConsumerNoRead();
    TestToggleStatesReadOncePerFrame();
    TestUnregisterSemantics();
    TestErrorAndWarmupCounters();
    TestAudioTestingConflictNoDoubleRead();
    TestNullSinkRejected();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
