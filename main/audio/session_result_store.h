#ifndef SESSION_RESULT_STORE_H
#define SESSION_RESULT_STORE_H

#include <cstddef>
#include <map>
#include <string>

// 会议处理结果状态（M7.4）。
enum class ResultState { kProcessing, kSucceeded, kFailed };

const char* ResultStateName(ResultState state);

struct SessionResult {
    std::string session_id;
    ResultState state = ResultState::kProcessing;
    std::string detail;  // 状态描述（非正文，日志不含录音内容）
};

// 会话结果关联（M7.4）：按会话隔离，终态不可倒退，未知 ID 忽略，支持删除。
// 不自动执行后续业务操作。
class SessionResultStore {
public:
    void RegisterSession(const std::string& session_id);

    // 处理结果事件。未知会话忽略；终态（成功/失败）不再改变。
    void OnResult(const std::string& session_id, ResultState state, const std::string& detail = "");

    bool Get(const std::string& session_id, SessionResult* out) const;

    // 按保留/删除契约删除。
    void Delete(const std::string& session_id);

    size_t size() const { return sessions_.size(); }
    void Reset() { sessions_.clear(); }

    // 重启持久化：行格式 `session_id\tstate\tdetail`。
    std::string Serialize() const;
    bool Deserialize(const std::string& data);

private:
    std::map<std::string, SessionResult> sessions_;
};

#endif  // SESSION_RESULT_STORE_H
