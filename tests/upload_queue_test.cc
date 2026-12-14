// M7.2/M7.3 异步上传队列 + 幂等重试的宿主机测试（假传输/假存储）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/upload_queue_test.cc main/audio/upload_queue.cc -o /tmp/upload_queue_test
//   /tmp/upload_queue_test

#include "upload_queue.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void Check(bool cond, const char* what, int line) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::fprintf(stderr, "FAIL (line %d): %s\n", line, what);
    }
}
#define CHECK(cond) Check((cond), #cond, __LINE__)

struct FakeTransport : IUploadTransport {
    std::vector<UploadTask> calls;
    std::vector<UploadOutcome> outcomes;
    UploadOutcome Upload(const UploadTask& t) override {
        calls.push_back(t);
        if (outcomes.empty()) return UploadOutcome::kOk;
        const UploadOutcome o = outcomes.front();
        outcomes.erase(outcomes.begin());
        return o;
    }
};

struct FakeStore : UploadTaskStore {
    std::vector<UploadTask> tasks;
    bool Load(std::vector<UploadTask>* out) override {
        *out = tasks;
        return true;
    }
    bool Save(const std::vector<UploadTask>& t) override {
        tasks = t;
        return true;
    }
};

UploadConfig EnabledConfig() {
    UploadConfig c;
    c.enabled = true;
    c.authorized = true;
    return c;
}

void TestDefaultOffNoNetwork() {
    FakeStore store;
    FakeTransport transport;
    UploadQueue q(&store, &transport);  // 默认关闭
    CHECK(!q.Enqueue("s1", "/a.wav", "crc", true));
    CHECK(q.pending() == 0);
    q.Pump();
    CHECK(transport.calls.empty());  // 零网络请求
}

void TestUnauthorizedNoNetwork() {
    FakeStore store;
    FakeTransport transport;
    UploadConfig cfg;
    cfg.enabled = true;
    cfg.authorized = false;
    UploadQueue q(&store, &transport, cfg);
    CHECK(!q.Enqueue("s1", "/a.wav", "crc", true));
    q.Pump();
    CHECK(transport.calls.empty());
}

void TestRejectUnverifiedTempCorrupt() {
    FakeStore store;
    FakeTransport transport;
    UploadQueue q(&store, &transport, EnabledConfig());
    CHECK(!q.Enqueue("s1", "/a.wav", "crc", false));      // 未校验
    CHECK(!q.Enqueue("s1", "/a.wav.tmp", "crc", true));   // 临时文件
    CHECK(!q.Enqueue("s1", "/a.wav", "", true));          // 无校验值（损坏）
    CHECK(!q.Enqueue("", "/a.wav", "crc", true));         // 无会话
    q.Pump();
    CHECK(transport.calls.empty());
}

void TestSuccessAndDedup() {
    FakeStore store;
    FakeTransport transport;
    UploadQueue q(&store, &transport, EnabledConfig());
    CHECK(q.Enqueue("s1", "/a.wav", "crc1", true));
    CHECK(q.pending() == 1);
    CHECK(!q.Enqueue("s1", "/a.wav", "crc1", true));  // 重复入队不重复创建
    CHECK(q.pending() == 1);

    q.Pump();
    CHECK(transport.calls.size() == 1);
    CHECK(transport.calls[0].path == "/a.wav");
    CHECK(transport.calls[0].session_id == "s1");
    CHECK(q.done() == 1);
    CHECK(q.pending() == 0);
}

void TestRetryThenSuccessReusesKey() {
    FakeStore store;
    FakeTransport transport;
    transport.outcomes = {UploadOutcome::kRetryable, UploadOutcome::kRetryable,
                          UploadOutcome::kOk};
    UploadQueue q(&store, &transport, EnabledConfig());
    q.Enqueue("s1", "/a.wav", "crc", true);
    q.Pump();  // retryable → attempts 1
    CHECK(q.pending() == 1);
    q.Pump();  // retryable → attempts 2
    CHECK(q.pending() == 1);
    q.Pump();  // ok
    CHECK(q.done() == 1);
    CHECK(q.pending() == 0);
    CHECK(transport.calls.size() == 3);
    // 重试复用同一幂等标识
    CHECK(transport.calls[0].idempotency_key == transport.calls[2].idempotency_key);
    CHECK(!transport.calls[0].idempotency_key.empty());
}

void TestRetryExceededFails() {
    FakeStore store;
    FakeTransport transport;
    UploadConfig cfg = EnabledConfig();
    cfg.max_retries = 2;
    transport.outcomes = {UploadOutcome::kRetryable, UploadOutcome::kRetryable,
                          UploadOutcome::kRetryable};
    UploadQueue q(&store, &transport, cfg);
    q.Enqueue("s1", "/a.wav", "crc", true);
    q.Pump();  // attempts 1
    q.Pump();  // attempts 2
    q.Pump();  // attempts 3 > 2 → failed
    CHECK(q.failed() == 1);
    CHECK(q.pending() == 0);
}

void TestPermanentFails() {
    FakeStore store;
    FakeTransport transport;
    transport.outcomes = {UploadOutcome::kPermanent};
    UploadQueue q(&store, &transport, EnabledConfig());
    q.Enqueue("s1", "/a.wav", "crc", true);
    q.Pump();
    CHECK(q.failed() == 1);
    CHECK(q.pending() == 0);
}

void TestRestartPersists() {
    FakeStore store;
    FakeTransport t1;
    UploadQueue q1(&store, &t1, EnabledConfig());
    q1.Enqueue("s1", "/a.wav", "crc", true);
    CHECK(q1.pending() == 1);

    // 模拟重启：新的队列实例从持久化恢复
    FakeTransport t2;
    UploadQueue q2(&store, &t2, EnabledConfig());
    q2.Load();
    CHECK(q2.pending() == 1);
    q2.Pump();
    CHECK(q2.done() == 1);
    CHECK(t2.calls.size() == 1);
}

void TestNewRecordingNotBlocked() {
    FakeStore store;
    FakeTransport transport;
    UploadQueue q(&store, &transport, EnabledConfig());
    CHECK(q.Enqueue("s1", "/a.wav", "crc1", true));
    // 上传期间新录音入队不阻塞
    CHECK(q.Enqueue("s2", "/b.wav", "crc2", true));
    CHECK(q.pending() == 2);
}

void TestIdempotencyKeyStable() {
    CHECK(UploadQueue::MakeIdempotencyKey("s", "c") == UploadQueue::MakeIdempotencyKey("s", "c"));
    CHECK(UploadQueue::MakeIdempotencyKey("s", "c") != UploadQueue::MakeIdempotencyKey("s", "d"));
}

// 上传期间新录音入队：传输回调内重入 Enqueue，验证无悬垂引用/崩溃。
struct ReentrantTransport : IUploadTransport {
    UploadQueue* queue = nullptr;
    int calls = 0;
    UploadOutcome Upload(const UploadTask&) override {
        ++calls;
        if (queue != nullptr) {
            queue->Enqueue("s-new", "/new.wav", "crc-new", true);
        }
        return UploadOutcome::kOk;
    }
};

void TestEnqueueDuringUpload() {
    FakeStore store;
    ReentrantTransport transport;
    UploadQueue q(&store, &transport, EnabledConfig());
    transport.queue = &q;
    CHECK(q.Enqueue("s1", "/a.wav", "crc1", true));
    q.Pump();  // 传输回调内入队新任务
    CHECK(q.done() == 1);
    CHECK(q.pending() == 1);  // 新任务已入队且状态未损坏
}

}  // namespace

int main() {
    TestDefaultOffNoNetwork();
    TestUnauthorizedNoNetwork();
    TestRejectUnverifiedTempCorrupt();
    TestSuccessAndDedup();
    TestRetryThenSuccessReusesKey();
    TestRetryExceededFails();
    TestPermanentFails();
    TestRestartPersists();
    TestNewRecordingNotBlocked();
    TestIdempotencyKeyStable();
    TestEnqueueDuringUpload();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
