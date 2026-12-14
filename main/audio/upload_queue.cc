#include "upload_queue.h"

#include <algorithm>

const char* UploadOutcomeName(UploadOutcome outcome) {
    switch (outcome) {
        case UploadOutcome::kOk: return "ok";
        case UploadOutcome::kRetryable: return "retryable";
        case UploadOutcome::kPermanent: return "permanent";
    }
    return "unknown";
}

std::string UploadQueue::MakeIdempotencyKey(const std::string& session_id,
                                            const std::string& checksum) {
    // 稳定派生：会话 + 校验值 → 同一任务重试复用同一标识，服务端去重。
    return session_id + ":" + checksum;
}

bool UploadQueue::Exists(const std::vector<UploadTask>& tasks, const std::string& key) const {
    return std::any_of(tasks.begin(), tasks.end(),
                       [&key](const UploadTask& t) { return t.idempotency_key == key; });
}

bool UploadQueue::Enqueue(const std::string& session_id, const std::string& path,
                          const std::string& checksum, bool verified) {
    // 默认关闭 / 未授权 / 未校验 / 临时文件 → 零上传。
    if (!config_.enabled || !config_.authorized) return false;
    if (!verified || session_id.empty() || path.empty() || checksum.empty()) return false;
    if (path.size() >= 4 && path.compare(path.size() - 4, 4, ".tmp") == 0) return false;

    const std::string key = MakeIdempotencyKey(session_id, checksum);
    if (Exists(tasks_, key)) return false;  // 重复入队不重复创建

    UploadTask task;
    task.session_id = session_id;
    task.path = path;
    task.checksum = checksum;
    task.idempotency_key = key;
    tasks_.push_back(std::move(task));
    ++enqueued_;
    Persist();
    return true;
}

void UploadQueue::Load() {
    if (store_ == nullptr) return;
    std::vector<UploadTask> loaded;
    if (store_->Load(&loaded)) {
        tasks_ = std::move(loaded);
    }
}

bool UploadQueue::Pump() {
    if (tasks_.empty() || transport_ == nullptr) {
        return !tasks_.empty();
    }
    UploadTask& task = tasks_.front();
    const UploadOutcome outcome = transport_->Upload(task);

    if (outcome == UploadOutcome::kOk) {
        tasks_.erase(tasks_.begin());
        ++done_;
        Persist();
        return !tasks_.empty();
    }

    if (outcome == UploadOutcome::kPermanent) {
        // 失败不删除源文件（本层从不触碰本地文件）。
        tasks_.erase(tasks_.begin());
        ++failed_;
        Persist();
        return !tasks_.empty();
    }

    // 可重试：累计尝试，超限则失败；否则保留队首等待下次。
    ++task.attempts;
    if (task.attempts > config_.max_retries) {
        tasks_.erase(tasks_.begin());
        ++failed_;
        Persist();
        return !tasks_.empty();
    }
    Persist();
    return true;
}

size_t UploadQueue::pending() const { return tasks_.size(); }

void UploadQueue::Persist() {
    if (store_ != nullptr) {
        store_->Save(tasks_);
    }
}
