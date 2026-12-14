#ifndef TRACKING_CONTROLLER_H
#define TRACKING_CONTROLLER_H

#include <cstdint>

#include "meeting_state_machine.h"
#include "sound_source_localizer.h"

// 稳定转向策略（M5.3）：声源方向 + 人脸辅助 → 非阻塞舵机。
// 稳定时间 1–2s，限角度/速度，可关闭追踪；仅会议录音中生效。
struct TrackingConfig {
    int64_t stability_ms = 1500;     // 稳定保持时间（1–2s）
    float min_confidence = 0.6f;     // 低置信度保持原方向
    float dead_zone_deg = 10.0f;     // 死区：变化超过则认为在抖动
    float max_angle_deg = 45.0f;     // 角度限制（yaw）
    float speed_deg_per_sec = 30.0f; // 速度限制
};

class IServoController {
public:
    virtual ~IServoController() = default;
    virtual void MoveTo(float yaw_deg, int duration_ms) = 0;
};

class TrackingController {
public:
    explicit TrackingController(IServoController* servo, TrackingConfig config = {})
        : servo_(servo), config_(config) {}

    void SetEnabled(bool enabled) { enabled_ = enabled; }
    bool enabled() const { return enabled_; }

    // 会议状态：仅录音中（含录音中识别）允许追踪，退出立即停止。
    void SetMeetingState(MeetingState state) { state_ = state; }
    bool IsTrackingActive() const {
        return enabled_ && (state_ == MeetingState::kRecording ||
                            state_ == MeetingState::kRecognizingWhileRecording);
    }

    // 输入声源方向 + 可选人脸角度 + 模拟时钟。
    void OnDirection(const SourceDirection& dir, bool has_face, float face_angle_deg,
                     int64_t now_ms);

    float current_yaw() const { return current_yaw_; }
    int move_count() const { return move_count_; }

private:
    void IssueTurn(float target_deg, int64_t now_ms);

    IServoController* servo_ = nullptr;
    TrackingConfig config_;
    bool enabled_ = true;
    MeetingState state_ = MeetingState::kIdle;
    float current_yaw_ = 0.0f;
    int move_count_ = 0;
    bool have_candidate_ = false;
    float candidate_deg_ = 0.0f;
    int64_t candidate_since_ms_ = 0;
};

#endif  // TRACKING_CONTROLLER_H
