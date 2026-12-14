// M5.2 声源方向估算的确定性测试向量（合成双路信号，无硬件）。
//
//   clang++ -std=c++17 -Wall -Wextra -I main/audio \
//       tests/sound_source_localizer_test.cc main/audio/sound_source_localizer.cc -o /tmp/ssl_test
//   /tmp/ssl_test

#include "sound_source_localizer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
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

// 确定性强噪声（LCG），避免周期性导致互相关多峰。
std::vector<int16_t> MakeNoise(size_t n, int amplitude, uint32_t seed = 12345) {
    std::vector<int16_t> v(n);
    uint32_t s = seed;
    for (size_t i = 0; i < n; ++i) {
        s = s * 1664525u + 1013904223u;
        v[i] = static_cast<int16_t>((static_cast<int>(s >> 16) % (2 * amplitude + 1)) - amplitude);
    }
    return v;
}

// R[i] = left[i - delay]（delay 为正表示 R 晚到）。
std::vector<int16_t> MakeStereo(const std::vector<int16_t>& left, int delay) {
    std::vector<int16_t> out(left.size() * 2);
    const long n = static_cast<long>(left.size());
    for (long i = 0; i < n; ++i) {
        out[2 * i] = left[i];
        const long j = i - delay;
        out[2 * i + 1] = (j >= 0 && j < n) ? left[j] : 0;
    }
    return out;
}

float ExpectedAngle(int delay, const LocalizerConfig& cfg) {
    const float sin_theta = cfg.speed_of_sound_mps * static_cast<float>(delay) /
                            (static_cast<float>(cfg.sample_rate) * cfg.mic_distance_m);
    const float clamped = std::max(-1.0f, std::min(1.0f, sin_theta));
    return -std::asin(clamped) * 180.0f / 3.14159265358979323846f;
}

void TestKnownDelays() {
    LocalizerConfig cfg;
    cfg.mic_distance_m = 0.20f;
    cfg.sample_rate = 16000;
    const auto left = MakeNoise(1024, 5000);

    for (int delay : {0, 5, -5}) {
        SoundSourceLocalizer ssl(cfg);
        auto stereo = MakeStereo(left, delay);
        const SourceDirection d = ssl.Estimate(stereo.data(), left.size());
        CHECK(d.valid);
        CHECK(std::abs(d.delay_samples - delay) <= 1);  // 允许 1 样本误差
        const float expected = ExpectedAngle(delay, cfg);
        CHECK(std::abs(d.angle_deg - expected) < 6.0f);  // 角度容差
        CHECK(d.front_back_ambiguous);                    // 双麦固有歧义
        CHECK(d.confidence > cfg.min_confidence);
    }
}

void TestSilence() {
    LocalizerConfig cfg;
    cfg.min_rms = 200.0f;
    SoundSourceLocalizer ssl(cfg);
    std::vector<int16_t> silence(1024 * 2, 0);
    const SourceDirection d = ssl.Estimate(silence.data(), 1024);
    CHECK(!d.valid);
    CHECK(std::string(d.reason) == "silence");
}

void TestLowSnr() {
    LocalizerConfig cfg;
    cfg.mic_distance_m = 0.20f;
    cfg.min_confidence = 0.5f;
    SoundSourceLocalizer ssl(cfg);
    const auto left = MakeNoise(1024, 5000, 1);
    const auto right = MakeNoise(1024, 5000, 999);  // 与左路不相关
    std::vector<int16_t> stereo(1024 * 2);
    for (size_t i = 0; i < 1024; ++i) {
        stereo[2 * i] = left[i];
        stereo[2 * i + 1] = right[i];
    }
    const SourceDirection d = ssl.Estimate(stereo.data(), 1024);
    // 不相关 → 低置信度（不确定）
    CHECK(!d.valid || d.confidence < cfg.min_confidence);
}

void TestOutOfRange() {
    LocalizerConfig cfg;
    cfg.mic_distance_m = 0.05f;  // 极小间距 → 物理最大延迟 ~2 样本
    cfg.sample_rate = 16000;
    SoundSourceLocalizer ssl(cfg);
    const auto left = MakeNoise(1024, 5000);
    auto stereo = MakeStereo(left, 40);  // 远超物理范围
    const SourceDirection d = ssl.Estimate(stereo.data(), left.size());
    CHECK(!d.valid || d.reason == std::string("out_of_range"));
}

}  // namespace

int main() {
    TestKnownDelays();
    TestSilence();
    TestLowSnr();
    TestOutOfRange();

    if (g_failures == 0) {
        std::printf("ALL TESTS PASSED (%d checks)\n", g_checks);
        return 0;
    }
    std::fprintf(stderr, "%d/%d checks FAILED\n", g_failures, g_checks);
    return 1;
}
