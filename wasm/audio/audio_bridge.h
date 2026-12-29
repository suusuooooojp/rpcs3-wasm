#pragma once

#include <cstdint>
#include <vector>

namespace rpcs3_wasm {

// Ring-buffer audio bridge between PS3 cellAudio (48kHz stereo f32) and Web Audio API.
class AudioBridge {
public:
    static constexpr uint32_t kPs3SampleRate = 48000;
    static constexpr uint32_t kChannels = 2;

    explicit AudioBridge(uint32_t capacity_frames = 8192);

    void SetOutputSampleRate(uint32_t sample_rate);
    uint32_t OutputSampleRate() const { return output_sample_rate_; }

    // Push interleaved stereo float samples at 48kHz. Returns frames accepted.
    uint32_t PushFrames(const float* interleaved_stereo, uint32_t num_frames);

    // Synthesize a continuous stereo sine wave at 48kHz for AudioWorklet end-to-end verification.
    uint32_t PushTestTone(float freq_hz, uint32_t num_frames, float amplitude = 0.25f);

    // Pull interleaved stereo float samples resampled to output_sample_rate_.
    uint32_t PullFrames(float* out_stereo, uint32_t requested_frames);

    uint32_t AvailableFrames() const;
    void SetMasterVolume(float volume) {
        master_volume_ = volume < 0.0f ? 0.0f : (volume > 1.0f ? 1.0f : volume);
    }
    float MasterVolume() const { return master_volume_; }
    uint64_t Underruns() const { return underruns_; }
    uint64_t Overruns() const { return overruns_; }
    void Clear();

private:
    std::vector<float> buffer_;
    uint32_t capacity_frames_ = 8192;
    uint32_t read_pos_ = 0;
    uint32_t write_pos_ = 0;
    uint32_t count_ = 0;
    uint32_t output_sample_rate_ = kPs3SampleRate;
    float master_volume_ = 1.0f;
    double resample_phase_ = 0.0;
    uint64_t underruns_ = 0;
    uint64_t overruns_ = 0;
};

} // namespace rpcs3_wasm
