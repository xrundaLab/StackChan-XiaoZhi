#ifndef MEETING_EXPRESSION_H
#define MEETING_EXPRESSION_H

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "meeting_state_machine.h"

// 会议表情（M4.1）：复用现有表情系统，仅切换表情，**不触发语音/舵机/灯光**。
enum class MeetingExpression {
    kNeutral,
    kListening,
    kThinking,
    kRecording,
    kSaving,
    kDone,
    kError,
};

const char* MeetingExpressionName(MeetingExpression e);

struct ExpressionConfig {
    int64_t min_interval_ms = 4000;  // 录音中静默表情切换的最短间隔
    // 录音中循环的低频表情（静默、思考，不暗示已理解内容）
    std::vector<MeetingExpression> recording_cycle = {MeetingExpression::kListening,
                                                      MeetingExpression::kThinking};
};

// 表情驱动抽象（测试用假实现；真机接 M5StackAvatarDisplay::SetEmotion）。
class IExpressionSink {
public:
    virtual ~IExpressionSink() = default;
    virtual void SetExpression(MeetingExpression e) = 0;
};

// 会议表情控制器：按状态显示，录音中低频循环，退出复位。
class MeetingExpressionController {
public:
    explicit MeetingExpressionController(IExpressionSink* sink, ExpressionConfig config = {})
        : sink_(sink), config_(std::move(config)) {}

    // 进入新会议状态。now_ms 用于录音循环计时基准。
    void ApplyState(MeetingState state, int64_t now_ms);

    // 周期调用（由主循环驱动，不创建定时器）：录音中按最短间隔切换静默表情。
    void Tick(int64_t now_ms);

    // 退出复位：回到 neutral，停止循环。
    void Reset();

    MeetingExpression current() const { return current_; }
    bool IsCycling() const { return cycling_; }

private:
    void Emit(MeetingExpression e);

    IExpressionSink* sink_ = nullptr;
    ExpressionConfig config_;
    MeetingState state_ = MeetingState::kIdle;
    MeetingExpression current_ = MeetingExpression::kNeutral;
    size_t cycle_index_ = 0;
    int64_t last_switch_ms_ = 0;
    bool cycling_ = false;
};

#endif  // MEETING_EXPRESSION_H
