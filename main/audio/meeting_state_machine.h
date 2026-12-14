#ifndef MEETING_STATE_MACHINE_H
#define MEETING_STATE_MACHINE_H

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

// 会议状态（对应 PRD §4 状态机）。
enum class MeetingState {
    kIdle,                        // 待机
    kCommandRecognizing,          // 指令识别（唤醒后）
    kRecording,                   // 录音中（文件打开且采集成功）
    kRecognizingWhileRecording,   // 录音中指令识别
    kSaving,                      // 保存中（排空 + 关闭 + 校验）
    kDone,                        // 完成（保存成功）
    kFault,                       // 故障
};

const char* MeetingStateName(MeetingState state);

// 会议事件（由唤醒词/识别/录音器/存储/触摸上报）。
enum class MeetingEvent {
    kStartCommand,      // “开始录音”
    kStopCommand,       // “停止录音”/物理停止
    kCommandTimeout,    // 指令识别超时
    kRecordingOpened,   // 录音器打开 + 采集成功
    kCaptureFailed,     // 采集失败
    kSaveSucceeded,     // 关闭校验成功
    kSaveFailed,        // 关闭/校验失败
    kStorageFault,      // 存储故障
    kWakeWord,          // 唤醒词
    kInvalidCommand,    // 无效命令
    kConfirmed,         // 用户确认（退出故障/完成）
};

const char* MeetingEventName(MeetingEvent event);

// 命令路由：识别文本 → 事件（固定命令，大小写/空白容忍）。
std::optional<MeetingEvent> RouteMeetingCommand(const std::string& text);

// 静默策略（M3.3）：会议中约束普通对话、TTS、自动休眠、摸头、体感、自动扫视。
struct MeetingPolicy {
    static bool AllowsDialogUplink(MeetingState s);  // 是否允许普通对话上行
    static bool AllowsTts(MeetingState s);           // 是否允许 TTS/提示音
    static bool AllowsAutoSleep(MeetingState s);     // 是否允许自动休眠
    static bool AllowsHeadTouch(MeetingState s);     // 是否允许摸头回应
    static bool AllowsMotion(MeetingState s);        // 是否允许体感触发
    static bool AllowsScan(MeetingState s);           // 是否允许自动扫视
};

// 会议状态机（M3.1）：幂等启停、会话令牌防旧回调、故障不误报成功。
class MeetingStateMachine {
public:
    using StateCallback = std::function<void(MeetingState old_state, MeetingState new_state)>;
    using ActionCallback = std::function<void()>;  // 由上层真正驱动录音器

    MeetingStateMachine() = default;

    // 注册回调（由上层驱动录音器 / 灯光 / 故障上报）。
    void SetCallbacks(StateCallback on_state, ActionCallback on_open, ActionCallback on_close,
                      std::function<void(const std::string&)> on_fault);

    // 处理事件。session_token 用于丢弃旧会话迟到回调（0 表示不校验）。
    // 线程安全：内部序列化；回调在锁内执行，不得重入 OnEvent 造成死锁（递归锁已兜底）。
    MeetingState OnEvent(MeetingEvent event, uint32_t session_token = 0);

    MeetingState state() const { return state_; }
    uint32_t current_session_token() const { return session_token_; }

    // 便于测试：直接查询策略。
    MeetingPolicy policy() const { return MeetingPolicy{}; }

private:
    void TransitionTo(MeetingState new_state);
    void ReportFault(const std::string& msg);

    mutable std::recursive_mutex mutex_;
    MeetingState state_ = MeetingState::kIdle;
    uint32_t session_token_ = 0;  // 每次进入录音 +1，用于丢弃旧回调
    bool open_requested_ = false;  // 已请求打开录音器（等待 kRecordingOpened）
    bool cancel_pending_ = false;  // 打开期间被取消，需在迟到 open 时关闭录音器

    StateCallback on_state_;
    ActionCallback on_open_;
    ActionCallback on_close_;
    std::function<void(const std::string&)> on_fault_;
};

#endif  // MEETING_STATE_MACHINE_H
