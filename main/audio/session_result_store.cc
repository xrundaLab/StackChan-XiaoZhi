#include "session_result_store.h"

#include <cstdlib>
#include <sstream>

const char* ResultStateName(ResultState state) {
    switch (state) {
        case ResultState::kProcessing: return "processing";
        case ResultState::kSucceeded: return "succeeded";
        case ResultState::kFailed: return "failed";
    }
    return "unknown";
}

namespace {
bool IsTerminal(ResultState s) {
    return s == ResultState::kSucceeded || s == ResultState::kFailed;
}
}  // namespace

void SessionResultStore::RegisterSession(const std::string& session_id) {
    if (session_id.empty()) return;
    auto it = sessions_.find(session_id);
    if (it == sessions_.end()) {
        SessionResult r;
        r.session_id = session_id;
        r.state = ResultState::kProcessing;
        sessions_.emplace(session_id, std::move(r));
    }
}

void SessionResultStore::OnResult(const std::string& session_id, ResultState state,
                                   const std::string& detail) {
    auto it = sessions_.find(session_id);
    if (it == sessions_.end()) {
        return;  // 未知 ID：忽略，避免串会
    }
    if (IsTerminal(it->second.state)) {
        return;  // 终态不可倒退（重复/乱序结果忽略）
    }
    it->second.state = state;
    it->second.detail = detail;
}

bool SessionResultStore::Get(const std::string& session_id, SessionResult* out) const {
    auto it = sessions_.find(session_id);
    if (it == sessions_.end()) return false;
    if (out != nullptr) *out = it->second;
    return true;
}

void SessionResultStore::Delete(const std::string& session_id) {
    sessions_.erase(session_id);
}

std::string SessionResultStore::Serialize() const {
    std::ostringstream os;
    for (const auto& kv : sessions_) {
        os << kv.first << '\t' << static_cast<int>(kv.second.state) << '\t' << kv.second.detail
           << '\n';
    }
    return os.str();
}

bool SessionResultStore::Deserialize(const std::string& data) {
    sessions_.clear();
    std::istringstream is(data);
    std::string line;
    while (std::getline(is, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        std::string id;
        std::string state_str;
        std::string detail;
        if (!std::getline(ls, id, '\t')) return false;
        if (!std::getline(ls, state_str, '\t')) return false;
        std::getline(ls, detail);
        char* end = nullptr;
        const long state = std::strtol(state_str.c_str(), &end, 10);
        // 非法/非数值/越界 → 返回 false，绝不抛异常导致中止。
        if (end == state_str.c_str() || *end != '\0' || state < 0 || state > 2) return false;
        SessionResult r;
        r.session_id = id;
        r.state = static_cast<ResultState>(state);
        r.detail = detail;
        sessions_[id] = std::move(r);
    }
    return true;
}
