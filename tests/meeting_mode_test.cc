// M3.1/M3.3/M3.4/M3.5/M3.6 会议模式宿主机测试（假录音器/假灯/模拟时钟）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/meeting_mode_test.cc main/audio/meeting_state_machine.cc \
//       main/audio/meeting_light.cc main/audio/touch_stop_detector.cc -o /tmp/meeting_mode_test
//   /tmp/meeting_mode_test

#include "meeting_light.h"
#include "meeting_state_machine.h"
#include "touch_stop_detector.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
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
    std::vector<LightColor> history;
    void SetColor(LightColor c) override { history.push_back(c); }
};

struct Recorder {
    int opens = 0;
    int closes = 0;
    std::vector<std::string> faults;
    std::vector<MeetingState> states;  // 状态迁移记录
};

void Wire(MeetingStateMachine& sm, Recorder& rec) {
    sm.SetCallbacks(
        [&rec](MeetingState, MeetingState n) { rec.states.push_back(n); },
        [&rec]() { ++rec.opens; }, [&rec]() { ++rec.closes; },
        [&rec](const std::string& m) { rec.faults.push_back(m); });
}

// 走到录音中（返回当前会话令牌）。
uint32_t DriveToRecording(MeetingStateMachine& sm, Recorder& rec) {
    (void)rec;
    sm.OnEvent(MeetingEvent::kWakeWord);
    sm.OnEvent(MeetingEvent::kStartCommand);
    sm.OnEvent(MeetingEvent::kRecordingOpened);
    return sm.current_session_token();
}

void TestFullFlow() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    CHECK(sm.state() == MeetingState::kIdle);

    sm.OnEvent(MeetingEvent::kWakeWord);
    CHECK(sm.state() == MeetingState::kCommandRecognizing);
    sm.OnEvent(MeetingEvent::kStartCommand);
    CHECK(rec.opens == 1);
    CHECK(sm.state() == MeetingState::kCommandRecognizing);  // 等打开成功
    sm.OnEvent(MeetingEvent::kRecordingOpened);
    CHECK(sm.state() == MeetingState::kRecording);
    const uint32_t token = sm.current_session_token();
    CHECK(token == 1);

    sm.OnEvent(MeetingEvent::kWakeWord);
    CHECK(sm.state() == MeetingState::kRecognizingWhileRecording);
    sm.OnEvent(MeetingEvent::kStopCommand);
    CHECK(rec.closes == 1);
    CHECK(sm.state() == MeetingState::kSaving);
    sm.OnEvent(MeetingEvent::kSaveSucceeded, token);
    CHECK(sm.state() == MeetingState::kDone);
    sm.OnEvent(MeetingEvent::kConfirmed);
    CHECK(sm.state() == MeetingState::kIdle);
}

void TestIdempotentStart() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    DriveToRecording(sm, rec);
    CHECK(rec.opens == 1);
    sm.OnEvent(MeetingEvent::kStartCommand);  // 重复开始
    sm.OnEvent(MeetingEvent::kStartCommand);
    CHECK(rec.opens == 1);                     // 不再打开
    CHECK(sm.state() == MeetingState::kRecording);
}

void TestStopInIdleNoOp() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    sm.OnEvent(MeetingEvent::kStopCommand);
    CHECK(sm.state() == MeetingState::kIdle);
    CHECK(rec.closes == 0);
}

void TestInvalidAndTimeout() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    sm.OnEvent(MeetingEvent::kWakeWord);
    sm.OnEvent(MeetingEvent::kInvalidCommand);
    CHECK(sm.state() == MeetingState::kIdle);

    DriveToRecording(sm, rec);
    sm.OnEvent(MeetingEvent::kWakeWord);
    CHECK(sm.state() == MeetingState::kRecognizingWhileRecording);
    sm.OnEvent(MeetingEvent::kCommandTimeout);
    CHECK(sm.state() == MeetingState::kRecording);  // 回到录音中
}

void TestStaleCallbackRejected() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    const uint32_t token = DriveToRecording(sm, rec);
    sm.OnEvent(MeetingEvent::kStopCommand);
    CHECK(sm.state() == MeetingState::kSaving);
    // 旧会话迟到回调：令牌不匹配 → 忽略，不误报成功
    sm.OnEvent(MeetingEvent::kSaveSucceeded, token + 99);
    CHECK(sm.state() == MeetingState::kSaving);
    // 正确令牌 → 完成
    sm.OnEvent(MeetingEvent::kSaveSucceeded, token);
    CHECK(sm.state() == MeetingState::kDone);
}

void TestFaultsNoFalseSuccess() {
    {
        MeetingStateMachine sm;
        Recorder rec;
        Wire(sm, rec);
        sm.OnEvent(MeetingEvent::kWakeWord);
        sm.OnEvent(MeetingEvent::kCaptureFailed);
        CHECK(sm.state() == MeetingState::kFault);
        CHECK(!rec.faults.empty());
    }
    {
        MeetingStateMachine sm;
        Recorder rec;
        Wire(sm, rec);
        DriveToRecording(sm, rec);
        sm.OnEvent(MeetingEvent::kStorageFault);
        CHECK(sm.state() == MeetingState::kFault);
    }
    {
        MeetingStateMachine sm;
        Recorder rec;
        Wire(sm, rec);
        const uint32_t token = DriveToRecording(sm, rec);
        sm.OnEvent(MeetingEvent::kStopCommand);
        sm.OnEvent(MeetingEvent::kSaveFailed, token);
        CHECK(sm.state() == MeetingState::kFault);  // 保存失败不显示完成
    }
}

void TestConcurrentStopSavesOnce() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    DriveToRecording(sm, rec);
    sm.OnEvent(MeetingEvent::kStopCommand);   // 语音停止
    sm.OnEvent(MeetingEvent::kStopCommand);   // 物理停止同时
    CHECK(rec.closes == 1);                    // 只保存一次
}

void TestConcurrentStopThreaded() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    DriveToRecording(sm, rec);
    std::thread t1([&]() { sm.OnEvent(MeetingEvent::kStopCommand); });
    std::thread t2([&]() { sm.OnEvent(MeetingEvent::kStopCommand); });
    t1.join();
    t2.join();
    CHECK(rec.closes == 1);  // 跨线程并发停止只保存一次
    CHECK(sm.state() == MeetingState::kSaving);
}

void TestStopDuringPendingOpen() {
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    sm.OnEvent(MeetingEvent::kStartCommand);  // 请求打开，等待 kRecordingOpened
    CHECK(rec.opens == 1);
    CHECK(sm.state() == MeetingState::kCommandRecognizing);
    sm.OnEvent(MeetingEvent::kStopCommand);   // 打开未完成即停止
    CHECK(rec.closes == 1);                    // 关闭挂起的打开
    CHECK(sm.state() == MeetingState::kIdle);
    // 迟到的打开回调：不得进入录音，且确保录音器停止
    sm.OnEvent(MeetingEvent::kRecordingOpened);
    CHECK(sm.state() == MeetingState::kIdle);
    CHECK(rec.closes == 2);
}

void TestTouchSlideOffBack() {
    TouchStopConfig cfg;
    cfg.zone = 1;
    cfg.long_press_ms = 1500;
    TouchStopDetector det(cfg);
    CHECK(det.OnTouch(1, true, 0) == false);     // 按下目标区
    CHECK(det.OnTouch(2, true, 800) == false);   // 滑到 zone 2（仍按着）→ 重置
    CHECK(det.OnTouch(1, true, 1600) == false);  // 回到 zone 1：重新计时，未达阈值
    CHECK(det.OnTouch(1, true, 3100) == true);   // 再持续 1500ms → 触发
}

void TestPolicy() {
    CHECK(MeetingPolicy::AllowsDialogUplink(MeetingState::kIdle));
    CHECK(!MeetingPolicy::AllowsDialogUplink(MeetingState::kRecording));
    CHECK(!MeetingPolicy::AllowsTts(MeetingState::kRecording));
    CHECK(!MeetingPolicy::AllowsAutoSleep(MeetingState::kRecording));
    CHECK(!MeetingPolicy::AllowsHeadTouch(MeetingState::kRecording));
    CHECK(!MeetingPolicy::AllowsMotion(MeetingState::kRecording));
    CHECK(!MeetingPolicy::AllowsScan(MeetingState::kRecording));
    CHECK(!MeetingPolicy::AllowsDialogUplink(MeetingState::kSaving));
    CHECK(MeetingPolicy::AllowsTts(MeetingState::kIdle));
}

void TestRouteCommand() {
    auto a = RouteMeetingCommand("开始录音");
    CHECK(a.has_value() && *a == MeetingEvent::kStartCommand);
    auto b = RouteMeetingCommand("  停止 录音 ");
    CHECK(b.has_value() && *b == MeetingEvent::kStopCommand);
    CHECK(!RouteMeetingCommand("你好小智").has_value());
    CHECK(!RouteMeetingCommand("").has_value());
    auto c = RouteMeetingCommand("开始　录音");  // 全角空格
    CHECK(c.has_value() && *c == MeetingEvent::kStartCommand);
}

void TestTouchStop() {
    TouchStopConfig cfg;
    cfg.zone = 1;
    cfg.long_press_ms = 1500;
    TouchStopDetector det(cfg);

    CHECK(det.OnTouch(1, true, 0) == false);        // 按下开始计时
    CHECK(det.OnTouch(1, true, 1000) == false);     // 未达阈值
    CHECK(det.OnTouch(1, true, 1500) == true);      // 达阈值触发一次
    CHECK(det.OnTouch(1, true, 2000) == false);     // 已触发，不重复
    CHECK(det.OnTouch(1, false, 2100) == false);    // 抬起重置
    CHECK(det.OnTouch(1, true, 3000) == false);     // 新一次按下
    CHECK(det.OnTouch(1, true, 4500) == true);      // 再次触发

    // 越界区不触发
    CHECK(det.OnTouch(0, true, 0) == false);
    CHECK(det.OnTouch(0, true, 5000) == false);

    // 抖动（短按）不触发
    TouchStopDetector jitter(cfg);
    CHECK(jitter.OnTouch(1, true, 0) == false);
    CHECK(jitter.OnTouch(1, false, 30) == false);
    CHECK(jitter.OnTouch(1, true, 60) == false);
    CHECK(jitter.OnTouch(1, false, 80) == false);
}

void TestLight() {
    FakeLed led;
    MeetingLightController lc(&led);

    lc.ApplyState(MeetingState::kIdle);
    CHECK(lc.current() == LightColor::kOff);
    lc.ApplyState(MeetingState::kCommandRecognizing);
    CHECK(lc.current() == LightColor::kBlue);
    lc.ApplyState(MeetingState::kRecording);
    CHECK(lc.current() == LightColor::kRed);
    CHECK(lc.IsRecordingLocked());

    // 录音期间情绪/关灯/亮度不可覆盖
    CHECK(lc.RequestEmotion(LightColor::kGreen) == false);
    CHECK(lc.current() == LightColor::kRed);
    CHECK(lc.RequestOff() == false);
    CHECK(lc.current() == LightColor::kRed);
    CHECK(lc.RequestBrightness(0) == false);
    CHECK(lc.brightness() == 100);

    lc.ApplyState(MeetingState::kSaving);
    CHECK(lc.current() == LightColor::kYellow);
    CHECK(!lc.IsRecordingLocked());
    CHECK(lc.RequestEmotion(LightColor::kBlue) == true);  // 非录音可覆盖

    lc.ApplyState(MeetingState::kDone);
    CHECK(lc.current() == LightColor::kGreen);
    lc.ApplyState(MeetingState::kFault);
    CHECK(lc.current() == LightColor::kWhite);  // 故障不是红也不是绿

    // 打开失败：状态机进入 Fault → 亮故障色（非录音红）
    MeetingStateMachine sm;
    Recorder rec;
    Wire(sm, rec);
    sm.OnEvent(MeetingEvent::kWakeWord);
    sm.OnEvent(MeetingEvent::kCaptureFailed);
    FakeLed led2;
    MeetingLightController lc2(&led2);
    lc2.ApplyState(sm.state());
    CHECK(lc2.current() == LightColor::kWhite);
    CHECK(!lc2.IsRecordingLocked());
}

}  // namespace

int main() {
    TestFullFlow();
    TestIdempotentStart();
    TestStopInIdleNoOp();
    TestInvalidAndTimeout();
    TestStaleCallbackRejected();
    TestFaultsNoFalseSuccess();
    TestConcurrentStopSavesOnce();
    TestConcurrentStopThreaded();
    TestStopDuringPendingOpen();
    TestPolicy();
    TestRouteCommand();
    TestTouchStop();
    TestTouchSlideOffBack();
    TestLight();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
