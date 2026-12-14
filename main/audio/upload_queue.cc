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
    std::lock_guard<std::mutex> lock(mutex_);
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
        std::lock_guard<std::mutex> lock(mutex_);
        tasks_ = std::move(loaded);
    }
}

bool UploadQueue::Pump() {
    UploadTask task;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (tasks_.empty() || transport_ == nullptr) {
            return !tasks_.empty();
        }
        // 拷贝队首任务，避免在阻塞的传输调用期间持有引用（Enqueue 可能重分配 vector）。
        task = tasks_.front();
    }

    // 传输调用在锁外进行：上传期间新录音入队不被阻塞。
    const UploadOutcome outcome = transport_->Upload(task);

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::find_if(tasks_.begin(), tasks_.end(), [&task](const UploadTask& t) {
        return t.idempotency_key == task.idempotency_key;
    });
    if (it == tasks_.end()) {
        return !tasks_.empty();
    }

    if (outcome == UploadOutcome::kOk) {
        tasks_.erase(it);
        ++done_;
        Persist();
        return !tasks_.empty();
    }
    if (outcome == UploadOutcome::kPermanent) {
        // 失败不删除源文件（本层从不触碰本地文件）。
        tasks_.erase(it);
        ++failed_;
        Persist();
        return !tasks_.empty();
    }

    // 可重试：累计尝试，超限则失败；否则保留等待下次。
    ++it->attempts;
    if (it->attempts > config_.max_retries) {
        tasks_.erase(it);
        ++failed_;
        Persist();
        return !tasks_.empty();
    }
    Persist();
    return true;
}

size_t UploadQueue::pending() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return tasks_.size();
}

void UploadQueue::Persist() {
    if (store_ != nullptr) {
        store_->Save(tasks_);
    }
}
