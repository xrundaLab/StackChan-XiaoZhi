#ifndef MEETING_LIGHT_H
#define MEETING_LIGHT_H

#include <cstdint>

#include "meeting_state_machine.h"

enum class LightColor { kOff, kRed, kGreen, kBlue, kYellow, kWhite };

const char* LightColorName(LightColor color);

// 板级 RGB 驱动抽象（测试用假实现）。
class ILedDriver {
public:
    virtual ~ILedDriver() = default;
    virtual void SetColor(LightColor color) = 0;
};

// 灯光优先级配置（红录绿成为暂定，可改）。
struct MeetingLightConfig {
    LightColor idle = LightColor::kOff;
    LightColor command = LightColor::kBlue;
    LightColor recording = LightColor::kRed;
    LightColor saving = LightColor::kYellow;
    LightColor done = LightColor::kGreen;
    LightColor fault = LightColor::kWhite;
};

// 会议状态灯（M3.5）：录音指示不可被情绪灯/关灯/亮度请求覆盖。
class MeetingLightController {
public:
    explicit MeetingLightController(ILedDriver* driver, MeetingLightConfig config = {})
        : driver_(driver), config_(config) {}

    // 按会议状态设置灯色（录音/录音中识别 → 红）。
    void ApplyState(MeetingState state);

    // 情绪灯/关灯/亮度请求：录音锁定时返回 false 且不改变灯色。
    bool RequestEmotion(LightColor color);
    bool RequestOff();
    bool RequestBrightness(int level);

    LightColor current() const { return current_; }
    int brightness() const { return brightness_; }
    bool IsRecordingLocked() const {
        return state_ == MeetingState::kRecording ||
               state_ == MeetingState::kRecognizingWhileRecording;
    }

private:
    void Apply(LightColor color);

    ILedDriver* driver_ = nullptr;
    MeetingLightConfig config_;
    MeetingState state_ = MeetingState::kIdle;
    LightColor current_ = LightColor::kOff;
    int brightness_ = 100;
};

#endif  // MEETING_LIGHT_H
