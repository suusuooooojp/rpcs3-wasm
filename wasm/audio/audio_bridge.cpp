#include "audio/audio_bridge.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rpcs3_wasm {

AudioBridge::AudioBridge(uint32_t capacity_frames)
    : capacity_frames_(capacity_frames > 0 ? capacity_frames : 8192) {
    buffer_.assign(static_cast<size_t>(capacity_frames_) * kChannels, 0.0f);
}

void AudioBridge::SetOutputSampleRate(uint32_t sample_rate) {
    if (sample_rate >= 8000 && sample_rate <= 192000) {
        output_sample_rate_ = sample_rate;
    }
}

uint32_t AudioBridge::AvailableFrames() const {
    return count_;
}

void AudioBridge::Clear() {
    read_pos_ = 0;
    write_pos_ = 0;
    count_ = 0;
    resample_phase_ = 0.0;
    std::fill(buffer_.begin(), buffer_.end(), 0.0f);
}

uint32_t AudioBridge::PushFrames(const float* interleaved_stereo, uint32_t num_frames) {
    if (!interleaved_stereo || num_frames == 0) return 0;
    uint32_t pushed = 0;
    for (uint32_t i = 0; i < num_frames; ++i) {
        if (count_ >= capacity_frames_) {
            overruns_++;
            break;
        }
        buffer_[write_pos_ * 2 + 0] = interleaved_stereo[i * 2 + 0];
        buffer_[write_pos_ * 2 + 1] = interleaved_stereo[i * 2 + 1];
        write_pos_ = (write_pos_ + 1) % capacity_frames_;
        count_++;
        pushed++;
    }
    return pushed;
}

uint32_t AudioBridge::PushTestTone(float freq_hz, uint32_t num_frames, float amplitude) {
    if (num_frames == 0 || freq_hz <= 0.0f) return 0;
    constexpr double kTwoPi = 6.28318530717958647692;
    const double phase_inc = kTwoPi * static_cast<double>(freq_hz) / static_cast<double>(kPs3SampleRate);
    double phase = 0.0;
    uint32_t pushed = 0;
    for (uint32_t i = 0; i < num_frames; ++i) {
        if (count_ >= capacity_frames_) {
            overruns_++;
            break;
        }
        const float sample = static_cast<float>(std::sin(phase)) * amplitude;
        buffer_[write_pos_ * 2 + 0] = sample;
        buffer_[write_pos_ * 2 + 1] = sample;
        write_pos_ = (write_pos_ + 1) % capacity_frames_;
        count_++;
        pushed++;
        phase += phase_inc;
    }
    return pushed;
}

uint32_t AudioBridge::PullFrames(float* out_stereo, uint32_t requested_frames) {
    if (!out_stereo || requested_frames == 0) return 0;
    const double step = static_cast<double>(kPs3SampleRate) / static_cast<double>(output_sample_rate_);
    uint32_t produced = 0;

    for (uint32_t i = 0; i < requested_frames; ++i) {
        if (count_ == 0) {
            out_stereo[i * 2 + 0] = 0.0f;
            out_stereo[i * 2 + 1] = 0.0f;
            underruns_++;
            continue;
        }

        const uint32_t idx0 = read_pos_;
        const uint32_t idx1 = (count_ > 1) ? ((read_pos_ + 1) % capacity_frames_) : idx0;
        const float frac = static_cast<float>(resample_phase_);

        out_stereo[i * 2 + 0] = (buffer_[idx0 * 2 + 0] * (1.0f - frac) + buffer_[idx1 * 2 + 0] * frac) * master_volume_;
        out_stereo[i * 2 + 1] = (buffer_[idx0 * 2 + 1] * (1.0f - frac) + buffer_[idx1 * 2 + 1] * frac) * master_volume_;
        produced++;

        resample_phase_ += step;
        while (resample_phase_ >= 1.0 && count_ > 0) {
            resample_phase_ -= 1.0;
            read_pos_ = (read_pos_ + 1) % capacity_frames_;
            count_--;
        }
    }
    return produced;
}

} // namespace rpcs3_wasm
