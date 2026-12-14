#include "sound_source_localizer.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr float kPi = 3.14159265358979323846f;
}

int SoundSourceLocalizer::MaxDelaySamples() const {
    // 物理最大延迟 = 麦距 / 声速 * 采样率
    const float max_delay = config_.mic_distance_m / config_.speed_of_sound_mps *
                            static_cast<float>(config_.sample_rate);
    return std::max(1, static_cast<int>(std::lround(max_delay)));
}

void SoundSourceLocalizer::Reset() {
    left_.clear();
    right_.clear();
}

SourceDirection SoundSourceLocalizer::Estimate(const int16_t* interleaved, size_t frames) {
    SourceDirection dir;
    if (interleaved == nullptr || frames < 4) {
        dir.reason = "silence";
        return dir;
    }

    left_.resize(frames);
    right_.resize(frames);
    double mean_l = 0.0;
    double mean_r = 0.0;
    for (size_t i = 0; i < frames; ++i) {
        left_[i] = static_cast<float>(interleaved[2 * i]);
        right_[i] = static_cast<float>(interleaved[2 * i + 1]);
        mean_l += left_[i];
        mean_r += right_[i];
    }
    mean_l /= static_cast<double>(frames);
    mean_r /= static_cast<double>(frames);

    double energy_l = 0.0;
    double energy_r = 0.0;
    for (size_t i = 0; i < frames; ++i) {
        left_[i] -= static_cast<float>(mean_l);
        right_[i] -= static_cast<float>(mean_r);
        energy_l += static_cast<double>(left_[i]) * left_[i];
        energy_r += static_cast<double>(right_[i]) * right_[i];
    }

    const double rms_l = std::sqrt(energy_l / static_cast<double>(frames));
    if (rms_l < config_.min_rms || energy_l <= 0.0 || energy_r <= 0.0) {
        dir.reason = "silence";
        return dir;
    }

    const int max_lag = MaxDelaySamples();
    const int search_max = 4 * max_lag + 4;  // 搜索范围略大于物理范围以识别越界
    const double denom = std::sqrt(energy_l * energy_r);

    double best = -1.0;
    int best_lag = 0;
    for (int lag = -search_max; lag <= search_max; ++lag) {
        double num = 0.0;
        if (lag >= 0) {
            for (size_t i = 0; i + static_cast<size_t>(lag) < frames; ++i) {
                num += static_cast<double>(left_[i]) * right_[i + lag];
            }
        } else {
            const size_t start = static_cast<size_t>(-lag);
            for (size_t i = start; i < frames; ++i) {
                num += static_cast<double>(left_[i]) * right_[i + lag];
            }
        }
        const double c = num / denom;
        if (c > best) {
            best = c;
            best_lag = lag;
        }
    }

    dir.delay_samples = best_lag;
    dir.confidence = static_cast<float>(std::clamp(best, 0.0, 1.0));

    if (std::abs(best_lag) > max_lag) {
        dir.reason = "out_of_range";
        dir.valid = false;
        return dir;
    }
    if (dir.confidence < config_.min_confidence) {
        dir.reason = "low_confidence";
        dir.valid = false;
        return dir;
    }

    // 正延迟（R 晚到）→ 声源偏 L（左，负角度）；角度右正。
    const float sin_theta = config_.speed_of_sound_mps * static_cast<float>(best_lag) /
                             (static_cast<float>(config_.sample_rate) * config_.mic_distance_m);
    const float clamped = std::clamp(sin_theta, -1.0f, 1.0f);
    dir.angle_deg = -std::asin(clamped) * 180.0f / kPi;
    dir.valid = true;
    dir.front_back_ambiguous = true;  // 双麦固有歧义
    dir.reason = "ok";
    return dir;
}
