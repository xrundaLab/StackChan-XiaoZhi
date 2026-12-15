// M8 流式上传（POC）宿主机测试：假 sink 验证环形缓冲/抽取/溢出/错误。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/pcm_streamer_test.cc main/audio/pcm_streamer.cc main/audio/pcm_ring_buffer.cc \
//       -o /tmp/pcm_streamer_test
//   /tmp/pcm_streamer_test

#include "pcm_streamer.h"
#include "pcm_tap.h"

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

struct FakeSink : IPcmSink {
    bool fail_connect = false;
    bool fail_send = false;
    int connects = 0;
    int closes = 0;
    std::vector<int16_t> received;

    bool Connect() override {
        if (fail_connect) return false;
        ++connects;
        return true;
    }
    bool Send(const int16_t* pcm, size_t frames, int channels) override {
        if (fail_send) return false;
        received.insert(received.end(), pcm, pcm + frames * static_cast<size_t>(channels));
        return true;
    }
    void Close() override { ++closes; }
};

void FeedMono(PcmStreamer& s, int16_t start, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        int16_t sample = static_cast<int16_t>(start + static_cast<int16_t>(i));
        PcmFrame f;
        f.samples = &sample;
        f.frames = 1;
        f.channels = 1;
        f.sample_rate = 16000;
        s.OnPcm(f);
    }
}

void TestRoundTrip() {
    FakeSink sink;
    PcmStreamer s;
    CHECK(s.Start(&sink, 1, 2048));
    CHECK(sink.connects == 1);
    FeedMono(s, 0, 1000);
    s.PumpOnce(4096);
    s.Stop();
    CHECK(sink.received.size() == 1000);
    CHECK(sink.closes == 1);
    CHECK(s.GetStats().frames_sent == 1000);
    bool ok = true;
    for (size_t i = 0; i < sink.received.size(); ++i) {
        if (sink.received[i] != static_cast<int16_t>(i)) { ok = false; break; }
    }
    CHECK(ok);
}

void TestChannelDownmix() {
    FakeSink sink;
    PcmStreamer s;
    CHECK(s.Start(&sink, 1, 1024));
    for (size_t i = 0; i < 50; ++i) {
        int16_t buf[2] = {static_cast<int16_t>(i), static_cast<int16_t>(1000 + i)};  // 麦, 参考
        PcmFrame f;
        f.samples = buf;
        f.frames = 1;
        f.channels = 2;
        f.sample_rate = 16000;
        s.OnPcm(f);
    }
    s.PumpOnce(4096);
    s.Stop();
    CHECK(sink.received.size() == 50);
    bool ok = true;
    for (size_t i = 0; i < sink.received.size(); ++i) {
        if (sink.received[i] != static_cast<int16_t>(i)) { ok = false; break; }
    }
    CHECK(ok);  // 抽取的是麦克风声道
}

void TestOverflow() {
    FakeSink sink;
    PcmStreamer s;
    CHECK(s.Start(&sink, 1, 64));
    FeedMono(s, 0, 200);  // 不 pump → 缓冲满
    const auto st = s.GetStats();
    CHECK(st.frames_in == 200);
    CHECK(st.frames_dropped == 200 - 64);
    CHECK(st.queue_peak == 64);
    s.Stop();
}

void TestConnectFailure() {
    FakeSink sink;
    sink.fail_connect = true;
    PcmStreamer s;
    CHECK(s.Start(&sink, 1, 64) == false);
    CHECK(!s.IsRunning());
}

void TestSendFailure() {
    FakeSink sink;
    PcmStreamer s;
    CHECK(s.Start(&sink, 1, 1024));
    FeedMono(s, 0, 100);
    sink.fail_send = true;
    s.PumpOnce(4096);
    CHECK(s.GetStats().send_error);
    s.Stop();
}

}  // namespace

int main() {
    TestRoundTrip();
    TestChannelDownmix();
    TestOverflow();
    TestConnectFailure();
    TestSendFailure();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
