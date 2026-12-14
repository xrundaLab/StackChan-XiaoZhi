#ifndef UPLOAD_QUEUE_H
#define UPLOAD_QUEUE_H

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// 上传结果（传输层返回）。
enum class UploadOutcome {
    kOk,         // 成功
    kRetryable,  // 可重试（超时/限流/服务端 5xx）
    kPermanent,  // 永久错误（认证失败/校验失败/4xx）
};

const char* UploadOutcomeName(UploadOutcome outcome);

// 持久化上传任务：绑定会话 ID + 本地文件 + 校验值 + 幂等标识。
struct UploadTask {
    std::string session_id;
    std::string path;             // 本地完整 WAV 路径
    std::string checksum;         // 文件摘要（SHA/CRC）
    std::string idempotency_key;  // 从 session_id + checksum 派生，重试复用
    int attempts = 0;
};

// 任务持久化抽象（重启后任务仍在）。
class UploadTaskStore {
public:
    virtual ~UploadTaskStore() = default;
    virtual bool Load(std::vector<UploadTask>* tasks) = 0;
    virtual bool Save(const std::vector<UploadTask>& tasks) = 0;
};

// 传输抽象（假实现用于测试；真实 Harness 端点待 M7.1 契约）。
class IUploadTransport {
public:
    virtual ~IUploadTransport() = default;
    virtual UploadOutcome Upload(const UploadTask& task) = 0;
};

struct UploadConfig {
    bool enabled = false;          // 默认关闭：未显式开启 → 零上传
    bool authorized = false;       // 授权（无授权 → 零上传）
    int max_retries = 3;           // 可重试上限
};

// 默认关闭的异步上传队列（M7.2/M7.3）：
// - 仅对**已校验的完整文件**创建任务；未启用/未授权/未校验/临时文件 → 不入队、无网络请求。
// - 断网/重启后任务仍在；重复入队不重复创建（同一幂等标识）。
// - 上传失败**不删除源文件**；上传期间新录音不受阻（入队非阻塞）。
class UploadQueue {
public:
    UploadQueue(UploadTaskStore* store, IUploadTransport* transport, UploadConfig config = {})
        : store_(store), transport_(transport), config_(config) {}

    // 仅接受已校验的完整文件；返回是否入队。
    bool Enqueue(const std::string& session_id, const std::string& path, const std::string& checksum,
                 bool verified);

    // 重启后从持久化恢复任务。
    void Load();

    // 处理队首一步。返回是否仍可继续（有待处理任务）。
    bool Pump();

    size_t pending() const;

    // 统计与幂等标识（测试/观测）
    size_t done() const { return done_; }
    size_t failed() const { return failed_; }
    size_t enqueued() const { return enqueued_; }
    static std::string MakeIdempotencyKey(const std::string& session_id,
                                          const std::string& checksum);

private:
    bool Exists(const std::vector<UploadTask>& tasks, const std::string& key) const;
    void Persist();

    mutable std::mutex mutex_;
    UploadTaskStore* store_ = nullptr;
    IUploadTransport* transport_ = nullptr;
    UploadConfig config_;
    std::vector<UploadTask> tasks_;
    size_t done_ = 0;
    size_t failed_ = 0;
    size_t enqueued_ = 0;
};

#endif  // UPLOAD_QUEUE_H
