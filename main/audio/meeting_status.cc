#include "meeting_status.h"

const char* MeetingStatusKindName(MeetingStatusKind kind) {
    switch (kind) {
        case MeetingStatusKind::kIdle: return "idle";
        case MeetingStatusKind::kRecording: return "recording";
        case MeetingStatusKind::kSaving: return "saving";
        case MeetingStatusKind::kSaved: return "saved";
        case MeetingStatusKind::kErrorNoCard: return "error_no_card";
        case MeetingStatusKind::kErrorNoSpace: return "error_no_space";
        case MeetingStatusKind::kErrorWriteFailed: return "error_write_failed";
        case MeetingStatusKind::kErrorCaptureStopped: return "error_capture_stopped";
    }
    return "unknown";
}

MeetingStatusSnapshot MeetingStatusPresenter::Build(MeetingState state, StorageStatus storage,
                                                    bool save_verified, bool recoverable,
                                                    bool capture_stopped) {
    MeetingStatusSnapshot s;
    s.recoverable = recoverable;

    switch (state) {
        case MeetingState::kIdle:
        case MeetingState::kCommandRecognizing:
            s.kind = MeetingStatusKind::kIdle;
            s.status = "待机";
            break;
        case MeetingState::kRecording:
        case MeetingState::kRecognizingWhileRecording:
            s.kind = MeetingStatusKind::kRecording;
            s.status = "录音中";
            break;
        case MeetingState::kSaving:
            s.kind = MeetingStatusKind::kSaving;
            s.status = "保存中";
            break;
        case MeetingState::kDone:
            // 成功仅在保存校验通过后显示。
            if (save_verified) {
                s.kind = MeetingStatusKind::kSaved;
                s.status = "已保存";
            } else {
                s.kind = MeetingStatusKind::kSaving;
                s.status = "保存中";
            }
            break;
        case MeetingState::kFault:
            if (capture_stopped) {
                s.kind = MeetingStatusKind::kErrorCaptureStopped;
                s.status = "录音异常";
                s.message = "采集已停止";
            } else {
                switch (storage) {
                    case StorageStatus::kNoCard:
                        s.kind = MeetingStatusKind::kErrorNoCard;
                        s.status = "存储异常";
                        s.message = "未检测到 microSD 卡";
                        break;
                    case StorageStatus::kNoSpace:
                        s.kind = MeetingStatusKind::kErrorNoSpace;
                        s.status = "存储异常";
                        s.message = "存储已满，请清理";
                        break;
                    case StorageStatus::kReadOnly:
                        s.kind = MeetingStatusKind::kErrorWriteFailed;
                        s.status = "存储异常";
                        s.message = "存储为只读";
                        break;
                    case StorageStatus::kRemoved:
                        s.kind = MeetingStatusKind::kErrorWriteFailed;
                        s.status = "存储异常";
                        s.message = "存储卡已移除";
                        break;
                    default:
                        s.kind = MeetingStatusKind::kErrorWriteFailed;
                        s.status = "存储异常";
                        s.message = "写入失败";
                        break;
                }
            }
            if (recoverable) {
                s.message += "（可恢复文件已保留）";
            }
            break;
    }
    return s;
}

void MeetingStatusPresenter::Apply(MeetingState state, StorageStatus storage, bool save_verified,
                                   bool recoverable, bool capture_stopped) {
    current_ = Build(state, storage, save_verified, recoverable, capture_stopped);
    if (display_ != nullptr) {
        display_->Show(current_);
    }
}

void MeetingStatusPresenter::Reset() {
    current_ = MeetingStatusSnapshot{};
    if (display_ != nullptr) {
        display_->Clear();
    }
}
