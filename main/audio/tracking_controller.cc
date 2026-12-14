#include "tracking_controller.h"

#include <algorithm>
#include <cmath>

void TrackingController::IssueTurn(float target_deg, int64_t /*now_ms*/) {
    target_deg = std::clamp(target_deg, -config_.max_angle_deg, config_.max_angle_deg);
    const float delta = target_deg - current_yaw_;
    if (std::fabs(delta) < 1.0f) {
        return;  // 已在目标附近，不重复转向
    }
    const float speed = config_.speed_deg_per_sec > 0.1f ? config_.speed_deg_per_sec : 0.1f;
    const int duration_ms = static_cast<int>(std::lround(std::fabs(delta) / speed * 1000.0f));
    if (servo_ != nullptr) {
        servo_->MoveTo(target_deg, duration_ms);
    }
    current_yaw_ = target_deg;
    ++move_count_;
}

void TrackingController::OnDirection(const SourceDirection& dir, bool has_face,
                                     float face_angle_deg, int64_t now_ms) {
    if (!IsTrackingActive()) {
        have_candidate_ = false;
        return;
    }
    // 无可靠声源（静音/低置信度/越界）：保持原方向，不转向。
    if (!dir.valid || dir.confidence < config_.min_confidence) {
        have_candidate_ = false;
        return;
    }

    // 前后歧义：若人脸在相反方向且声源角度较大，无法判定，保持原方向。
    if (has_face && std::fabs(dir.angle_deg) > config_.dead_zone_deg &&
        face_angle_deg * dir.angle_deg < 0.0f) {
        have_candidate_ = false;
        return;
    }

    // 人脸辅助：声源有效时以声源角为准（人脸仅用于消歧）；仅有人脸不转向。
    const float candidate = dir.angle_deg;

    if (!have_candidate_ || std::fabs(candidate - candidate_deg_) > config_.dead_zone_deg) {
        // 新候选方向（或抖动超出死区）：重置稳定计时。
        have_candidate_ = true;
        candidate_deg_ = candidate;
        candidate_since_ms_ = now_ms;
        return;
    }

    // 同一候选方向持续达到稳定时间 → 触发一次受限转向。
    if (now_ms - candidate_since_ms_ >= config_.stability_ms) {
        IssueTurn(candidate_deg_, now_ms);
        // 转向后重置，避免持续稳定时反复请求。
        have_candidate_ = false;
    }
}
