// M7.4 会议处理结果与本地会话关联的宿主机测试（合成事件）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/session_result_store_test.cc main/audio/session_result_store.cc -o /tmp/session_result_test
//   /tmp/session_result_test

#include "session_result_store.h"

#include <cstdio>
#include <string>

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

void TestInterleavedNoCrosstalk() {
    SessionResultStore store;
    store.RegisterSession("A");
    store.RegisterSession("B");

    store.OnResult("A", ResultState::kSucceeded, "ok");
    store.OnResult("B", ResultState::kProcessing, "processing");
    store.OnResult("A", ResultState::kFailed, "late");  // A 已终态 → 忽略（不倒退）
    store.OnResult("B", ResultState::kFailed, "err");
    store.OnResult("A", ResultState::kSucceeded, "dup");  // 重复 → 忽略

    SessionResult a;
    SessionResult b;
    CHECK(store.Get("A", &a));
    CHECK(a.state == ResultState::kSucceeded);
    CHECK(a.detail == "ok");
    CHECK(store.Get("B", &b));
    CHECK(b.state == ResultState::kFailed);
    CHECK(b.detail == "err");
}

void TestOutOfOrderNoRegression() {
    SessionResultStore store;
    store.RegisterSession("A");
    // 乱序：先失败后成功 → 失败为终态，成功忽略
    store.OnResult("A", ResultState::kFailed, "first");
    store.OnResult("A", ResultState::kSucceeded, "second");
    SessionResult a;
    CHECK(store.Get("A", &a));
    CHECK(a.state == ResultState::kFailed);
}

void TestUnknownIdIgnored() {
    SessionResultStore store;
    store.OnResult("unknown", ResultState::kSucceeded, "x");
    CHECK(store.size() == 0);
    SessionResult r;
    CHECK(!store.Get("unknown", &r));
}

void TestDelete() {
    SessionResultStore store;
    store.RegisterSession("A");
    store.RegisterSession("B");
    store.OnResult("A", ResultState::kSucceeded, "ok");
    CHECK(store.size() == 2);
    store.Delete("A");
    CHECK(store.size() == 1);
    SessionResult r;
    CHECK(!store.Get("A", &r));
    CHECK(store.Get("B", &r));
}

void TestRestartConsistency() {
    SessionResultStore store;
    store.RegisterSession("A");
    store.RegisterSession("B");
    store.OnResult("A", ResultState::kSucceeded, "ok");
    store.OnResult("B", ResultState::kFailed, "err");
    const std::string data = store.Serialize();

    // 模拟重启：新建 store 反序列化，关联一致
    SessionResultStore restored;
    CHECK(restored.Deserialize(data));
    CHECK(restored.size() == 2);
    SessionResult a;
    SessionResult b;
    CHECK(restored.Get("A", &a) && a.state == ResultState::kSucceeded);
    CHECK(restored.Get("B", &b) && b.state == ResultState::kFailed);
}

void TestLogNoContent() {
    // detail 应为状态描述，不承载录音正文；此处验证 detail 原样保存但不自动注入内容。
    SessionResultStore store;
    store.RegisterSession("A");
    store.OnResult("A", ResultState::kSucceeded, "ok");
    SessionResult r;
    CHECK(store.Get("A", &r));
    CHECK(r.detail.find("audio") == std::string::npos);
}

void TestInvalidDeserializeNoThrow() {
    SessionResultStore store;
    // 损坏/非数值/越界 → 返回 false，不抛异常。
    CHECK(store.Deserialize("bad-line-without-tabs\n") == false);
    CHECK(store.Deserialize("sess\tnotanumber\tx\n") == false);
    CHECK(store.Deserialize("sess\t9\tx\n") == false);
    CHECK(store.Deserialize("sess\t1\tok\n") == true);  // 合法
}

}  // namespace

int main() {
    TestInterleavedNoCrosstalk();
    TestOutOfOrderNoRegression();
    TestUnknownIdIgnored();
    TestDelete();
    TestRestartConsistency();
    TestLogNoContent();
    TestInvalidDeserializeNoThrow();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
