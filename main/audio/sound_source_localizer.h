#ifndef SOUND_SOURCE_LOCALIZER_H
#define SOUND_SOURCE_LOCALIZER_H

#include <cstddef>
#include <cstdint>
#include <vector>

// 声源方向估算（M5.2）：仅在两路同步 PCM 验证通过后使用。
// 输入含实测麦距与采样率；**不直接驱动舵机**。
struct LocalizerConfig {
    int sample_rate = 16000;       // 采样率
    float mic_distance_m = 0.20f;  // 双麦间距（K151 待实测，暂定 20cm 便于验证）
    float speed_of_sound_mps = 343.0f;
    float min_rms = 200.0f;        // 静音阈值
    float min_confidence = 0.3f;   // 低置信度阈值
};

struct SourceDirection {
    bool valid = false;               // 是否有可靠方向
    float angle_deg = 0.0f;           // -90..90（0=正前）
    float confidence = 0.0f;          // 0..1（归一化互相关峰值）
    int delay_samples = 0;            // 两路到达时延（TDOA）
    bool front_back_ambiguous = true;  // 双麦固有前后歧义（无法区分）
    const char* reason = "ok";         // 无效原因（silence/low_confidence/out_of_range）
};

// 时间域归一化互相关（GCC 无 PHAT，确定性、可离线测试）。
class SoundSourceLocalizer {
public:
    explicit SoundSourceLocalizer(LocalizerConfig config = {}) : config_(config) {}

    // 输入交错 2 通道 int16（L,R,L,R,...），frames 为每通道样本数。
    SourceDirection Estimate(const int16_t* interleaved, size_t frames);

    void Reset();

private:
    int MaxDelaySamples() const;

    LocalizerConfig config_;
    std::vector<float> left_;
    std::vector<float> right_;
};

#endif  // SOUND_SOURCE_LOCALIZER_H
