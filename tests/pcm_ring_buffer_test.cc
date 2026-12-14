// M2.2 有界 PCM 环形缓冲的宿主机测试（不依赖 ESP-IDF / 硬件）。
//
// 构建与运行：
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/pcm_ring_buffer_test.cc main/audio/pcm_ring_buffer.cc -o /tmp/pcm_ring_buffer_test
//   /tmp/pcm_ring_buffer_test

#include "pcm_ring_buffer.h"

#include <cstdint>
#include <cstdio>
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

// 顺序帧生成器：第 i 帧内容 = base + i（单声道）。
void PushSeq(PcmRingBuffer& rb, int16_t base, size_t n) {
    std::vector<int16_t> buf(n);
    for (size_t i = 0; i < n; ++i) {
        buf[i] = static_cast<int16_t>(base + static_cast<int16_t>(i));
    }
    rb.Push(buf.data(), n);
}

std::vector<int16_t> PopN(PcmRingBuffer& rb, size_t n) {
    std::vector<int16_t> out(n);
    const size_t got = rb.Pop(out.data(), n);
    out.resize(got);
    return out;
}

bool EqualsSeq(const std::vector<int16_t>& got, int16_t base) {
    for (size_t i = 0; i < got.size(); ++i) {
        if (got[i] != static_cast<int16_t>(base + static_cast<int16_t>(i))) {
            return false;
        }
    }
    return true;
}

void TestFifoOrder() {
    std::vector<int16_t> storage(8);
    PcmRingBuffer rb;
    CHECK(rb.Initialize(storage.data(), 8, 1));
    PushSeq(rb, 0, 5);
    CHECK(rb.Available() == 5);
    auto a = PopN(rb, 3);
    CHECK(a.size() == 3 && EqualsSeq(a, 0));
    PushSeq(rb, 5, 3);
    CHECK(rb.Available() == 5);
    auto b = PopN(rb, 10);
    CHECK(b.size() == 5 && EqualsSeq(b, 3));
}

void TestWrapAround() {
    std::vector<int16_t> storage(5);
    PcmRingBuffer rb;
    CHECK(rb.Initialize(storage.data(), 5, 1));
    PushSeq(rb, 0, 3);
    auto a = PopN(rb, 2);
    CHECK(a.size() == 2 && EqualsSeq(a, 0));
    PushSeq(rb, 3, 4);  // 自由 4，写入 4 帧 → 回绕
    CHECK(rb.Available() == 5);
    auto b = PopN(rb, 5);
    CHECK(b.size() == 5 && EqualsSeq(b, 2));  // 2,3,4,5,6
}

void TestOverflowAndConservation() {
    std::vector<int16_t> storage(10);
    PcmRingBuffer rb;
    CHECK(rb.Initialize(storage.data(), 10, 1));

    // 暂停消费者，推入 25 帧
    PushSeq(rb, 0, 25);
    auto s = rb.GetStats();
    CHECK(s.offered_frames == 25);
    CHECK(s.pushed_frames == 10);
    CHECK(s.dropped_frames == 15);
    CHECK(s.dropped_chunks == 1);
    CHECK(s.high_water_frames == 10);
    CHECK(rb.Available() == 10);
    // 守恒：提交 = 入队 + 丢弃；入队 = 写出 + 积压
    CHECK(s.offered_frames == s.pushed_frames + s.dropped_frames);
    CHECK(s.pushed_frames == s.popped_frames + rb.Available());

    // 恢复消费：取出前 10 帧
    auto a = PopN(rb, 10);
    CHECK(a.size() == 10 && EqualsSeq(a, 0));
    CHECK(rb.Available() == 0);

    s = rb.GetStats();
    CHECK(s.offered_frames == 25);
    CHECK(s.pushed_frames == 10);
    CHECK(s.dropped_frames == 15);
    CHECK(s.popped_frames == 10);
    CHECK(s.pushed_frames == s.popped_frames + rb.Available());

    // 继续推入 5 帧并排空
    PushSeq(rb, 25, 5);
    auto b = PopN(rb, 5);
    CHECK(b.size() == 5 && EqualsSeq(b, 25));
    s = rb.GetStats();
    CHECK(s.offered_frames == 30);
    CHECK(s.pushed_frames == 15);
    CHECK(s.dropped_frames == 15);
    CHECK(s.popped_frames == 15);
    CHECK(s.offered_frames == s.popped_frames + s.dropped_frames);
}

void TestPartialPush() {
    std::vector<int16_t> storage(5);
    PcmRingBuffer rb;
    CHECK(rb.Initialize(storage.data(), 5, 1));
    std::vector<int16_t> in(8);
    for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<int16_t>(i);
    CHECK(rb.Push(in.data(), in.size()) == 5);  // 只接受 5 帧
    auto s = rb.GetStats();
    CHECK(s.dropped_frames == 3);
    CHECK(s.dropped_chunks == 1);
    CHECK(s.high_water_frames == 5);
}

void TestCloseDrains() {
    std::vector<int16_t> storage(5);
    PcmRingBuffer rb;
    CHECK(rb.Initialize(storage.data(), 5, 1));
    PushSeq(rb, 0, 3);
    rb.Close();
    CHECK(rb.IsClosed());
    // 关闭后入队被拒绝并计数
    PushSeq(rb, 100, 2);
    auto s = rb.GetStats();
    CHECK(s.dropped_frames == 2);
    // 已缓冲数据仍可排空
    auto a = PopN(rb, 10);
    CHECK(a.size() == 3 && EqualsSeq(a, 0));
}

void TestRepeatedSessionReset() {
    std::vector<int16_t> storage(5);
    PcmRingBuffer rb;
    CHECK(rb.Initialize(storage.data(), 5, 1));
    PushSeq(rb, 0, 3);
    auto a = PopN(rb, 2);
    CHECK(a.size() == 2 && EqualsSeq(a, 0));

    rb.Reset();
    auto s = rb.GetStats();
    CHECK(s.offered_frames == 0 && s.pushed_frames == 0 && s.dropped_frames == 0 &&
          s.popped_frames == 0 && s.high_water_frames == 0);
    CHECK(rb.Available() == 0);

    // 第二个会话从 0 重新开始
    PushSeq(rb, 10, 3);
    auto b = PopN(rb, 3);
    CHECK(b.size() == 3 && EqualsSeq(b, 10));
}

void TestMultiChannel() {
    std::vector<int16_t> storage(4 * 2);  // 4 帧 × 2 通道
    PcmRingBuffer rb;
    CHECK(rb.Initialize(storage.data(), 4, 2));
    std::vector<int16_t> in = {0, 0, 1, -1, 2, -2, 3, -3};
    CHECK(rb.Push(in.data(), 4) == 4);
    CHECK(rb.Available() == 4);
    std::vector<int16_t> out(8);
    CHECK(rb.Pop(out.data(), 4) == 4);
    CHECK(out == in);
}

void TestGuards() {
    std::vector<int16_t> storage(4);
    PcmRingBuffer rb;
    CHECK(rb.Initialize(nullptr, 4, 1) == false);
    CHECK(rb.Initialize(storage.data(), 0, 1) == false);
    CHECK(rb.Initialize(storage.data(), 4, 0) == false);
    CHECK(rb.Initialize(storage.data(), 4, 1) == true);
    CHECK(rb.Push(nullptr, 4) == 0);
    std::vector<int16_t> out(4);
    CHECK(rb.Pop(out.data(), 0) == 0);
    CHECK(rb.Pop(nullptr, 4) == 0);
}

void PrintMemoryBudget() {
    // 16 kHz / 16-bit / 交错
    std::printf("=== 内存预算（16kHz 16bit）===\n");
    const int kRates[] = {1, 2, 5, 10};  // 秒
    for (int sec : kRates) {
        const size_t frames = 16000u * static_cast<size_t>(sec);
        std::printf("  %2d s mono   = %6zu frames = %8zu bytes (%.1f KB)\n", sec, frames,
                    PcmRingBuffer::BytesFor(frames, 1),
                    PcmRingBuffer::BytesFor(frames, 1) / 1024.0);
        std::printf("  %2d s stereo = %6zu frames = %8zu bytes (%.1f KB)\n", sec, frames,
                    PcmRingBuffer::BytesFor(frames, 2),
                    PcmRingBuffer::BytesFor(frames, 2) / 1024.0);
    }
}

}  // namespace

int main() {
    TestFifoOrder();
    TestWrapAround();
    TestOverflowAndConservation();
    TestPartialPush();
    TestCloseDrains();
    TestRepeatedSessionReset();
    TestMultiChannel();
    TestGuards();
    PrintMemoryBudget();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
