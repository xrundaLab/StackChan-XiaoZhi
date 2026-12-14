// M4.1 静默表情 + M4.2 屏幕状态提示 的宿主机测试（假表情/假屏幕/假灯 + 模拟时钟）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/meeting_feedback_test.cc main/audio/meeting_expression.cc \
//       main/audio/meeting_status.cc main/audio/meeting_light.cc \
//       main/audio/meeting_state_machine.cc -o /tmp/meeting_feedback_test
//   /tmp/meeting_feedback_test

#include "meeting_expression.h"
#include "meeting_light.h"
#include "meeting_state_machine.h"
#include "meeting_status.h"
#include "storage.h"

#include <cstdint>
#include <cstdio>
#include <string>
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

struct FakeExpression : public IExpressionSink {
    std::vector<MeetingExpression> history;
    void SetExpression(MeetingExpression e) override { history.push_back(e); }
};

struct FakeDisplay : public IStatusDisplay {
    std::vector<MeetingStatusSnapshot> snapshots;
    int clears = 0;
    void Show(const MeetingStatusSnapshot& s) override { snapshots.push_back(s); }
    void Clear() override { ++clears; }
};

struct FakeLed : public ILedDriver {
    LightColor color = LightColor::kOff;
    void SetColor(LightColor c) override { color = c; }
};

// ---------------- M4.1 表情 ----------------

void TestExpressionCycle() {
    FakeExpression sink;
    ExpressionConfig cfg;
    cfg.min_interval_ms = 1000;
    cfg.recording_cycle = {MeetingExpression::kListening, MeetingExpression::kThinking};
    MeetingExpressionController ec(&sink, cfg);

    ec.ApplyState(MeetingState::kRecording, 0);
    CHECK(ec.current() == MeetingExpression::kListening);
    CHECK(ec.IsCycling());

    ec.Tick(500);  // 未到间隔
    CHECK(ec.current() == MeetingExpression::kListening);
    ec.Tick(1000);  // 到间隔
    CHECK(ec.current() == MeetingExpression::kThinking);
    ec.Tick(1999);
    CHECK(ec.current() == MeetingExpression::kThinking);
    ec.Tick(2000);
    CHECK(ec.current() == MeetingExpression::kListening);  // 回绕

    // 退出复位
    ec.ApplyState(MeetingState::kDone, 2500);
    CHECK(!ec.IsCycling());
    CHECK(ec.current() == MeetingExpression::kDone);
    ec.Tick(10000);
    CHECK(ec.current() == MeetingExpression::kDone);  // 不再循环
}

void TestExpressionRepeatedEnterExit() {
    FakeExpression sink;
    MeetingExpressionController ec(&sink);
    for (int i = 0; i < 5; ++i) {
        ec.ApplyState(MeetingState::kRecording, i * 10000);
        CHECK(ec.IsCycling());
        ec.ApplyState(MeetingState::kSaving, i * 10000 + 1);
        CHECK(!ec.IsCycling());
        CHECK(ec.current() == MeetingExpression::kSaving);
    }
    ec.Reset();
    CHECK(ec.current() == MeetingExpression::kNeutral);
    CHECK(!ec.IsCycling());
    // 只调用了表情接口（无 TTS/舵机/灯），history 全部是表情
    for (auto e : sink.history) {
        CHECK(MeetingExpressionName(e) != nullptr);
    }
}

void TestExpressionLongSilenceStable() {
    FakeExpression sink;
    ExpressionConfig cfg;
    cfg.min_interval_ms = 4000;
    MeetingExpressionController ec(&sink, cfg);
    ec.ApplyState(MeetingState::kRecording, 0);
    // 长静音 1 小时，表情在 listening/thinking 间稳定切换
    for (int64_t t = 0; t <= 3600 * 1000; t += 1000) {
        ec.Tick(t);
        CHECK(ec.current() == MeetingExpression::kListening ||
              ec.current() == MeetingExpression::kThinking);
    }
}

// ---------------- M4.2 屏幕 ----------------

void TestStatusBuild() {
    auto idle = MeetingStatusPresenter::Build(MeetingState::kIdle, StorageStatus::kOk, false, false, false);
    CHECK(idle.kind == MeetingStatusKind::kIdle);

    auto rec = MeetingStatusPresenter::Build(MeetingState::kRecording, StorageStatus::kOk, false, false, false);
    CHECK(rec.kind == MeetingStatusKind::kRecording);

    auto saving = MeetingStatusPresenter::Build(MeetingState::kSaving, StorageStatus::kOk, false, false, false);
    CHECK(saving.kind == MeetingStatusKind::kSaving);

    // 成功仅在保存校验通过后
    auto saved = MeetingStatusPresenter::Build(MeetingState::kDone, StorageStatus::kOk, true, false, false);
    CHECK(saved.kind == MeetingStatusKind::kSaved);
    auto done_unverified = MeetingStatusPresenter::Build(MeetingState::kDone, StorageStatus::kOk, false, false, false);
    CHECK(done_unverified.kind != MeetingStatusKind::kSaved);

    // 故障分类
    auto no_card = MeetingStatusPresenter::Build(MeetingState::kFault, StorageStatus::kNoCard, false, false, false);
    CHECK(no_card.kind == MeetingStatusKind::kErrorNoCard);
    auto no_space = MeetingStatusPresenter::Build(MeetingState::kFault, StorageStatus::kNoSpace, false, false, false);
    CHECK(no_space.kind == MeetingStatusKind::kErrorNoSpace);
    auto removed = MeetingStatusPresenter::Build(MeetingState::kFault, StorageStatus::kRemoved, false, false, false);
    CHECK(removed.kind == MeetingStatusKind::kErrorWriteFailed);
    auto capture = MeetingStatusPresenter::Build(MeetingState::kFault, StorageStatus::kOk, false, false, true);
    CHECK(capture.kind == MeetingStatusKind::kErrorCaptureStopped);

    // 可恢复标记
    auto rec_ok = MeetingStatusPresenter::Build(MeetingState::kFault, StorageStatus::kNoSpace, false, true, false);
    CHECK(rec_ok.recoverable);
    CHECK(rec_ok.message.find("可恢复") != std::string::npos);
}

void TestStatusNoContentLeak() {
    // 所有提示均为通用文案，不含会话 ID/音频内容
    const MeetingState states[] = {MeetingState::kIdle, MeetingState::kRecording, MeetingState::kSaving,
                                   MeetingState::kDone, MeetingState::kFault};
    for (auto st : states) {
        auto s = MeetingStatusPresenter::Build(st, StorageStatus::kNoSpace, true, true, false);
        CHECK(s.status.find("session") == std::string::npos);
        CHECK(s.message.find("session") == std::string::npos);
        CHECK(s.message.find(".wav") == std::string::npos);
    }
}

void TestStatusResetAndRetry() {
    FakeDisplay display;
    MeetingStatusPresenter p(&display);
    p.Apply(MeetingState::kFault, StorageStatus::kNoSpace, false, true, false);
    CHECK(display.snapshots.size() == 1);
    CHECK(display.snapshots.back().kind == MeetingStatusKind::kErrorNoSpace);

    // 故障确认 → 清除旧提示
    p.Reset();
    CHECK(display.clears == 1);
    CHECK(p.current().kind == MeetingStatusKind::kIdle);

    // 新会话：录音提示不被旧故障覆盖
    p.Apply(MeetingState::kRecording, StorageStatus::kOk, false, false, false);
    CHECK(p.current().kind == MeetingStatusKind::kRecording);
}

void TestScreenLightConsistency() {
    // 屏幕状态与灯光颜色对同一会议状态保持一致
    struct Case {
        MeetingState state;
        MeetingStatusKind kind;
        LightColor light;
    };
    const Case cases[] = {
        {MeetingState::kRecording, MeetingStatusKind::kRecording, LightColor::kRed},
        {MeetingState::kRecognizingWhileRecording, MeetingStatusKind::kRecording, LightColor::kRed},
        {MeetingState::kSaving, MeetingStatusKind::kSaving, LightColor::kYellow},
        {MeetingState::kDone, MeetingStatusKind::kSaved, LightColor::kGreen},
        {MeetingState::kFault, MeetingStatusKind::kErrorWriteFailed, LightColor::kWhite},
    };
    for (const auto& c : cases) {
        FakeLed led;
        MeetingLightController lc(&led);
        lc.ApplyState(c.state);
        CHECK(led.color == c.light);
        auto snap = MeetingStatusPresenter::Build(c.state, StorageStatus::kIoError, true, false, false);
        CHECK(snap.kind == c.kind);
    }
}

}  // namespace

int main() {
    TestExpressionCycle();
    TestExpressionRepeatedEnterExit();
    TestExpressionLongSilenceStable();
    TestStatusBuild();
    TestStatusNoContentLeak();
    TestStatusResetAndRetry();
    TestScreenLightConsistency();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
