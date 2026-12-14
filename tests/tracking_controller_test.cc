// M5.3 稳定转向策略的宿主机测试（假舵机 + 模拟时钟）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/tracking_controller_test.cc main/audio/tracking_controller.cc -o /tmp/tracking_test
//   /tmp/tracking_test

#include "tracking_controller.h"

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

struct FakeServo : public IServoController {
    struct Move {
        float yaw;
        int duration_ms;
    };
    std::vector<Move> moves;
    void MoveTo(float yaw, int duration) override { moves.push_back({yaw, duration}); }
};

SourceDirection Dir(float angle, float confidence = 0.9f, bool valid = true) {
    SourceDirection d;
    d.valid = valid;
    d.angle_deg = angle;
    d.confidence = confidence;
    return d;
}

TrackingController MakeController(FakeServo& servo, bool recording = true) {
    TrackingConfig cfg;
    cfg.stability_ms = 1500;
    cfg.min_confidence = 0.6f;
    cfg.dead_zone_deg = 10.0f;
    cfg.max_angle_deg = 45.0f;
    cfg.speed_deg_per_sec = 30.0f;
    TrackingController tc(&servo, cfg);
    tc.SetMeetingState(recording ? MeetingState::kRecording : MeetingState::kIdle);
    return tc;
}

void TestStableSignalTurnsOnce() {
    FakeServo servo;
    auto tc = MakeController(servo);
    // 0ms 起稳定 30°，每 500ms 一次 → 1.5s 后触发一次
    for (int64_t t = 0; t <= 3000; t += 500) {
        tc.OnDirection(Dir(30.0f), false, 0.0f, t);
    }
    CHECK(servo.moves.size() == 1);  // 只转向一次
    CHECK(servo.moves[0].yaw == 30.0f);
    CHECK(servo.moves[0].duration_ms > 0);
    CHECK(tc.move_count() == 1);
}

void TestJitterKeepsDirection() {
    FakeServo servo;
    auto tc = MakeController(servo);
    // 方向在 30/60 间抖动（超出死区）→ 永不稳定 → 不转向
    int i = 0;
    for (int64_t t = 0; t <= 5000; t += 500) {
        tc.OnDirection(Dir((i++ % 2) ? 30.0f : 60.0f), false, 0.0f, t);
    }
    CHECK(servo.moves.empty());
}

void TestMultipleSpeakersKeep() {
    FakeServo servo;
    auto tc = MakeController(servo);
    // 多人交替：-40 / +40 频繁切换 → 不转向
    int i = 0;
    for (int64_t t = 0; t <= 5000; t += 300) {
        tc.OnDirection(Dir((i++ % 2) ? -40.0f : 40.0f), false, 0.0f, t);
    }
    CHECK(servo.moves.empty());
}

void TestFaceOnlyKeeps() {
    FakeServo servo;
    auto tc = MakeController(servo);
    // 仅有人脸，无声源 → 不转向
    for (int64_t t = 0; t <= 3000; t += 200) {
        tc.OnDirection(Dir(0.0f, 0.0f, false), true, 40.0f, t);
    }
    CHECK(servo.moves.empty());
}

void TestLowConfidenceKeeps() {
    FakeServo servo;
    auto tc = MakeController(servo);
    for (int64_t t = 0; t <= 3000; t += 200) {
        tc.OnDirection(Dir(30.0f, 0.3f), false, 0.0f, t);
    }
    CHECK(servo.moves.empty());
}

void TestFrontBackAmbiguityKeeps() {
    FakeServo servo;
    auto tc = MakeController(servo);
    // 声源 30°，人脸 -30°（相反方向）→ 前后歧义 → 保持
    for (int64_t t = 0; t <= 3000; t += 200) {
        tc.OnDirection(Dir(30.0f), true, -30.0f, t);
    }
    CHECK(servo.moves.empty());
}

void TestOutOfBoundsClamped() {
    FakeServo servo;
    auto tc = MakeController(servo);
    for (int64_t t = 0; t <= 3000; t += 200) {
        tc.OnDirection(Dir(100.0f), false, 0.0f, t);  // 超限
    }
    CHECK(servo.moves.size() == 1);
    CHECK(servo.moves[0].yaw == 45.0f);  // 钳到 max_angle
}

void TestDisabledStops() {
    FakeServo servo;
    auto tc = MakeController(servo);
    tc.SetEnabled(false);
    for (int64_t t = 0; t <= 3000; t += 200) {
        tc.OnDirection(Dir(30.0f), false, 0.0f, t);
    }
    CHECK(servo.moves.empty());
}

void TestExitMeetingStops() {
    FakeServo servo;
    auto tc = MakeController(servo);
    tc.SetMeetingState(MeetingState::kIdle);
    for (int64_t t = 0; t <= 3000; t += 200) {
        tc.OnDirection(Dir(30.0f), false, 0.0f, t);
    }
    CHECK(servo.moves.empty());
}

void TestSpeedLimit() {
    FakeServo servo;
    auto tc = MakeController(servo);
    for (int64_t t = 0; t <= 3000; t += 200) {
        tc.OnDirection(Dir(45.0f), false, 0.0f, t);
    }
    CHECK(servo.moves.size() == 1);
    // 45° / 30°/s = 1.5s = 1500ms
    CHECK(servo.moves[0].duration_ms >= 1400 && servo.moves[0].duration_ms <= 1600);
}

}  // namespace

int main() {
    TestStableSignalTurnsOnce();
    TestJitterKeepsDirection();
    TestMultipleSpeakersKeep();
    TestFaceOnlyKeeps();
    TestLowConfidenceKeeps();
    TestFrontBackAmbiguityKeeps();
    TestOutOfBoundsClamped();
    TestDisabledStops();
    TestExitMeetingStops();
    TestSpeedLimit();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
