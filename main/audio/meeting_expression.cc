#include "meeting_expression.h"

const char* MeetingExpressionName(MeetingExpression e) {
    switch (e) {
        case MeetingExpression::kNeutral: return "neutral";
        case MeetingExpression::kListening: return "listening";
        case MeetingExpression::kThinking: return "thinking";
        case MeetingExpression::kRecording: return "recording";
        case MeetingExpression::kSaving: return "saving";
        case MeetingExpression::kDone: return "done";
        case MeetingExpression::kError: return "error";
    }
    return "unknown";
}

void MeetingExpressionController::Emit(MeetingExpression e) {
    current_ = e;
    if (sink_ != nullptr) {
        sink_->SetExpression(e);
    }
}

void MeetingExpressionController::ApplyState(MeetingState state, int64_t now_ms) {
    state_ = state;
    switch (state) {
        case MeetingState::kIdle:
            cycling_ = false;
            Emit(MeetingExpression::kNeutral);
            break;
        case MeetingState::kCommandRecognizing:
            cycling_ = false;
            Emit(MeetingExpression::kListening);
            break;
        case MeetingState::kRecording:
        case MeetingState::kRecognizingWhileRecording:
            // 进入录音：开始低频静默循环，重置计时。
            cycling_ = true;
            cycle_index_ = 0;
            last_switch_ms_ = now_ms;
            Emit(config_.recording_cycle.empty() ? MeetingExpression::kRecording
                                                : config_.recording_cycle[0]);
            break;
        case MeetingState::kSaving:
            cycling_ = false;
            Emit(MeetingExpression::kSaving);
            break;
        case MeetingState::kDone:
            cycling_ = false;
            Emit(MeetingExpression::kDone);
            break;
        case MeetingState::kFault:
            cycling_ = false;
            Emit(MeetingExpression::kError);
            break;
    }
}

void MeetingExpressionController::Tick(int64_t now_ms) {
    if (!cycling_ || config_.recording_cycle.empty() || config_.min_interval_ms <= 0) {
        return;
    }
    if (now_ms - last_switch_ms_ < config_.min_interval_ms) {
        return;  // 未到最短间隔
    }
    last_switch_ms_ = now_ms;
    cycle_index_ = (cycle_index_ + 1) % config_.recording_cycle.size();
    Emit(config_.recording_cycle[cycle_index_]);
}

void MeetingExpressionController::Reset() {
    cycling_ = false;
    cycle_index_ = 0;
    state_ = MeetingState::kIdle;
    Emit(MeetingExpression::kNeutral);
}
