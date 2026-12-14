#include "meeting_state_machine.h"

#include <algorithm>
#include <cctype>

const char* MeetingStateName(MeetingState state) {
    switch (state) {
        case MeetingState::kIdle: return "idle";
        case MeetingState::kCommandRecognizing: return "command_recognizing";
        case MeetingState::kRecording: return "recording";
        case MeetingState::kRecognizingWhileRecording: return "recognizing_while_recording";
        case MeetingState::kSaving: return "saving";
        case MeetingState::kDone: return "done";
        case MeetingState::kFault: return "fault";
    }
    return "unknown";
}

const char* MeetingEventName(MeetingEvent event) {
    switch (event) {
        case MeetingEvent::kStartCommand: return "start_command";
        case MeetingEvent::kStopCommand: return "stop_command";
        case MeetingEvent::kCommandTimeout: return "command_timeout";
        case MeetingEvent::kRecordingOpened: return "recording_opened";
        case MeetingEvent::kCaptureFailed: return "capture_failed";
        case MeetingEvent::kSaveSucceeded: return "save_succeeded";
        case MeetingEvent::kSaveFailed: return "save_failed";
        case MeetingEvent::kStorageFault: return "storage_fault";
        case MeetingEvent::kWakeWord: return "wake_word";
        case MeetingEvent::kInvalidCommand: return "invalid_command";
        case MeetingEvent::kConfirmed: return "confirmed";
    }
    return "unknown";
}

std::optional<MeetingEvent> RouteMeetingCommand(const std::string& text) {
    // 去空白（含全角空格）后比较。
    std::string norm;
    norm.reserve(text.size());
    for (char c : text) {
        const auto uc = static_cast<unsigned char>(c);
        if (std::isspace(uc)) continue;
        norm.push_back(static_cast<char>(std::tolower(uc)));
        // 全角空格 U+3000 的 UTF-8 为 E3 80 80，逐字节非空白；单独处理。
    }
    // 去掉 UTF-8 全角空格字节序列
    std::string cleaned;
    cleaned.reserve(norm.size());
    for (size_t i = 0; i < norm.size();) {
        if (i + 2 < norm.size() && static_cast<unsigned char>(norm[i]) == 0xE3 &&
            static_cast<unsigned char>(norm[i + 1]) == 0x80 &&
            static_cast<unsigned char>(norm[i + 2]) == 0x80) {
            i += 3;
            continue;
        }
        cleaned.push_back(norm[i++]);
    }

    if (cleaned == "开始录音" || cleaned == "startrecording" || cleaned == "start") {
        return MeetingEvent::kStartCommand;
    }
    if (cleaned == "停止录音" || cleaned == "stoprecording" || cleaned == "stop") {
        return MeetingEvent::kStopCommand;
    }
    return std::nullopt;
}

bool MeetingPolicy::AllowsDialogUplink(MeetingState s) {
    return s == MeetingState::kIdle;
}
bool MeetingPolicy::AllowsTts(MeetingState s) {
    return s == MeetingState::kIdle;
}
bool MeetingPolicy::AllowsAutoSleep(MeetingState s) {
    return s == MeetingState::kIdle;
}
bool MeetingPolicy::AllowsHeadTouch(MeetingState s) {
    return s == MeetingState::kIdle;
}
bool MeetingPolicy::AllowsMotion(MeetingState s) {
    return s == MeetingState::kIdle;
}
bool MeetingPolicy::AllowsScan(MeetingState s) {
    return s == MeetingState::kIdle;
}

void MeetingStateMachine::SetCallbacks(StateCallback on_state, ActionCallback on_open,
                                       ActionCallback on_close,
                                       std::function<void(const std::string&)> on_fault) {
    on_state_ = std::move(on_state);
    on_open_ = std::move(on_open);
    on_close_ = std::move(on_close);
    on_fault_ = std::move(on_fault);
}

void MeetingStateMachine::TransitionTo(MeetingState new_state) {
    if (new_state == state_) return;
    const MeetingState old = state_;
    state_ = new_state;
    if (on_state_) on_state_(old, new_state);
}

void MeetingStateMachine::ReportFault(const std::string& msg) {
    if (on_fault_) on_fault_(msg);
}

MeetingState MeetingStateMachine::OnEvent(MeetingEvent event, uint32_t session_token) {
    // 序列化：并发停止（语音 + 物理）只会触发一次 on_close_。
    std::lock_guard<std::recursive_mutex> lock(mutex_);

    // 旧会话迟到回调：令牌不匹配则丢弃，绝不误报成功。
    const bool stale = session_token != 0 && session_token != session_token_;

    switch (state_) {
        case MeetingState::kIdle:
            if (event == MeetingEvent::kWakeWord) {
                TransitionTo(MeetingState::kCommandRecognizing);
            } else if (event == MeetingEvent::kStartCommand) {
                // 直接开始（物理/MCP 启动）：先进入指令识别，再打开录音器。
                TransitionTo(MeetingState::kCommandRecognizing);
                open_requested_ = true;
                if (on_open_) on_open_();
            } else if (event == MeetingEvent::kRecordingOpened) {
                // 打开期间已被取消的迟到回调：确保录音器停止，不进入录音。
                if (cancel_pending_) {
                    cancel_pending_ = false;
                    open_requested_ = false;
                    if (on_close_) on_close_();
                }
            } else if (event == MeetingEvent::kStopCommand ||
                       event == MeetingEvent::kInvalidCommand ||
                       event == MeetingEvent::kCommandTimeout) {
                // 幂等：待机下的停止/无效命令不改变状态。
            }
            break;

        case MeetingState::kCommandRecognizing:
            if (event == MeetingEvent::kStartCommand) {
                open_requested_ = true;
                if (on_open_) on_open_();  // 打开录音器，等待 kRecordingOpened
            } else if (event == MeetingEvent::kRecordingOpened) {
                open_requested_ = false;
                cancel_pending_ = false;
                session_token_++;  // 新会话令牌
                TransitionTo(MeetingState::kRecording);
            } else if (event == MeetingEvent::kStopCommand ||
                       event == MeetingEvent::kInvalidCommand ||
                       event == MeetingEvent::kCommandTimeout) {
                // 打开尚未完成即停止：取消挂起的打开，避免录音器判定成功后在后台继续采集。
                if (open_requested_) {
                    open_requested_ = false;
                    cancel_pending_ = true;
                    if (on_close_) on_close_();
                }
                TransitionTo(MeetingState::kIdle);
            } else if (event == MeetingEvent::kCaptureFailed ||
                       event == MeetingEvent::kStorageFault) {
                open_requested_ = false;
                cancel_pending_ = false;
                ReportFault("capture_failed");
                TransitionTo(MeetingState::kFault);
            }
            break;

        case MeetingState::kRecording:
            if (event == MeetingEvent::kWakeWord) {
                TransitionTo(MeetingState::kRecognizingWhileRecording);
            } else if (event == MeetingEvent::kStopCommand) {
                if (on_close_) on_close_();  // 截止输入 + 排空 + 关闭
                TransitionTo(MeetingState::kSaving);
            } else if (event == MeetingEvent::kStartCommand) {
                // 幂等：录音中重复开始不打断。
            } else if (event == MeetingEvent::kCaptureFailed ||
                       event == MeetingEvent::kStorageFault) {
                open_requested_ = false;
                cancel_pending_ = false;
                ReportFault("capture_failed");
                TransitionTo(MeetingState::kFault);
            }
            break;

        case MeetingState::kRecognizingWhileRecording:
            if (event == MeetingEvent::kStopCommand) {
                if (on_close_) on_close_();
                TransitionTo(MeetingState::kSaving);
            } else if (event == MeetingEvent::kCommandTimeout ||
                       event == MeetingEvent::kInvalidCommand) {
                TransitionTo(MeetingState::kRecording);  // 回到录音中
            } else if (event == MeetingEvent::kStartCommand) {
                // 幂等：重复开始不打断。
            } else if (event == MeetingEvent::kCaptureFailed ||
                       event == MeetingEvent::kStorageFault) {
                open_requested_ = false;
                cancel_pending_ = false;
                ReportFault("capture_failed");
                TransitionTo(MeetingState::kFault);
            }
            break;

        case MeetingState::kSaving:
            if (stale) {
                // 旧会话迟到回调：忽略。
            } else if (event == MeetingEvent::kSaveSucceeded) {
                TransitionTo(MeetingState::kDone);
            } else if (event == MeetingEvent::kSaveFailed) {
                ReportFault("save_failed");
                TransitionTo(MeetingState::kFault);
            }
            break;

        case MeetingState::kDone:
        case MeetingState::kFault:
            if (event == MeetingEvent::kConfirmed) {
                open_requested_ = false;
                cancel_pending_ = false;
                TransitionTo(MeetingState::kIdle);
            }
            break;
    }
    return state_;
}
