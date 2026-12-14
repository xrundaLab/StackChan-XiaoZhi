#ifndef MEETING_STATUS_H
#define MEETING_STATUS_H

#include <string>

#include "meeting_state_machine.h"
#include "storage.h"

// 屏幕状态提示（M4.2）：按会议状态显示录音/保存/成功/异常，成功仅在保存校验通过后。
enum class MeetingStatusKind {
    kIdle,
    kRecording,
    kSaving,
    kSaved,
    kErrorNoCard,
    kErrorNoSpace,
    kErrorWriteFailed,
    kErrorCaptureStopped,
};

const char* MeetingStatusKindName(MeetingStatusKind kind);

// 快照：状态栏 + 提示 + 是否保留可恢复文件。**不含会话内容/ID**。
struct MeetingStatusSnapshot {
    MeetingStatusKind kind = MeetingStatusKind::kIdle;
    std::string status;       // 状态栏（如「录音中」）
    std::string message;      // 提示（如「存储已满，请清理」）
    bool recoverable = false;  // 是否保留可恢复文件
};

class IStatusDisplay {
public:
    virtual ~IStatusDisplay() = default;
    virtual void Show(const MeetingStatusSnapshot& snapshot) = 0;
    virtual void Clear() = 0;
};

class MeetingStatusPresenter {
public:
    explicit MeetingStatusPresenter(IStatusDisplay* display) : display_(display) {}

    // 构造快照（纯函数，便于测试）。
    static MeetingStatusSnapshot Build(MeetingState state, StorageStatus storage, bool save_verified,
                                       bool recoverable, bool capture_stopped);

    // 应用到屏幕。
    void Apply(MeetingState state, StorageStatus storage, bool save_verified, bool recoverable,
               bool capture_stopped);

    // 故障确认/新会话：清除旧提示。
    void Reset();

    const MeetingStatusSnapshot& current() const { return current_; }

private:
    IStatusDisplay* display_ = nullptr;
    MeetingStatusSnapshot current_;
};

#endif  // MEETING_STATUS_H
