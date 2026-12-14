#ifndef TOUCH_STOP_DETECTOR_H
#define TOUCH_STOP_DETECTOR_H

#include <cstdint>

// 离线物理停止（M3.4）：可配置触摸区长按 → 本地停止事件。
// 独立于网络与语音；每次长按只触发一次；短按/越界/抖动不触发。
struct TouchStopConfig {
    int zone = 0;                  // 指定触摸区（SI12T 3 区之一）
    int64_t long_press_ms = 1500;  // 长按阈值
};

class TouchStopDetector {
public:
    explicit TouchStopDetector(TouchStopConfig config = {}) : config_(config) {}

    // 每次触摸轮询调用。返回 true 表示本次有效长按触发一次停止事件。
    bool OnTouch(int zone, bool pressed, int64_t now_ms);

    void Reset() {
        tracking_ = false;
        fired_ = false;
    }
    bool IsTracking() const { return tracking_; }

private:
    TouchStopConfig config_;
    bool tracking_ = false;
    bool fired_ = false;
    int64_t press_start_ms_ = 0;
};

#endif  // TOUCH_STOP_DETECTOR_H
