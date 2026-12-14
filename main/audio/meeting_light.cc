#include "meeting_light.h"

const char* LightColorName(LightColor color) {
    switch (color) {
        case LightColor::kOff: return "off";
        case LightColor::kRed: return "red";
        case LightColor::kGreen: return "green";
        case LightColor::kBlue: return "blue";
        case LightColor::kYellow: return "yellow";
        case LightColor::kWhite: return "white";
    }
    return "unknown";
}

void MeetingLightController::Apply(LightColor color) {
    current_ = color;
    if (driver_ != nullptr) {
        driver_->SetColor(color);
    }
}

void MeetingLightController::ApplyState(MeetingState state) {
    state_ = state;
    switch (state) {
        case MeetingState::kIdle: Apply(config_.idle); break;
        case MeetingState::kCommandRecognizing: Apply(config_.command); break;
        case MeetingState::kRecording:
        case MeetingState::kRecognizingWhileRecording: Apply(config_.recording); break;
        case MeetingState::kSaving: Apply(config_.saving); break;
        case MeetingState::kDone: Apply(config_.done); break;
        case MeetingState::kFault: Apply(config_.fault); break;
    }
}

bool MeetingLightController::RequestEmotion(LightColor color) {
    if (IsRecordingLocked()) {
        return false;  // 录音指示不可覆盖
    }
    Apply(color);
    return true;
}

bool MeetingLightController::RequestOff() {
    if (IsRecordingLocked()) {
        return false;
    }
    Apply(LightColor::kOff);
    return true;
}

bool MeetingLightController::RequestBrightness(int level) {
    if (IsRecordingLocked()) {
        return false;  // 录音期间不允许把灯调暗到看不见
    }
    brightness_ = level < 0 ? 0 : (level > 100 ? 100 : level);
    return true;
}
