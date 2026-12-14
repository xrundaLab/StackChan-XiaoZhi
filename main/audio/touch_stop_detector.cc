#include "touch_stop_detector.h"

bool TouchStopDetector::OnTouch(int zone, bool pressed, int64_t now_ms) {
    if (zone != config_.zone) {
        // 非目标区（无论是否按下）：重置跟踪，避免滑出再滑回提前触发长按。
        tracking_ = false;
        fired_ = false;
        return false;
    }

    if (!pressed) {
        // 抬起：重置，等待下一次按下。
        tracking_ = false;
        fired_ = false;
        return false;
    }

    if (!tracking_) {
        // 首次按下：开始计时，本次不触发。
        tracking_ = true;
        fired_ = false;
        press_start_ms_ = now_ms;
        return false;
    }

    // 持续按下：达到阈值且尚未触发 → 触发一次。
    if (!fired_ && now_ms - press_start_ms_ >= config_.long_press_ms) {
        fired_ = true;
        return true;
    }
    return false;
}
