#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>
extern "C" {
#include <rnnoise.h>
}

// Wraps RNNoise, a small recurrent neural network that removes noise and room
// ambience from voice. Runs fully on-device. Works at 48 kHz in 480-sample frames,
// so it adds latencySamples of delay; the dry path is delayed to match for the mix.
class NeuralCleaner
{
public:
    static constexpr int frame = 480;
    static constexpr int latencySamples = 3 * frame; // measured: FIFO (1 frame) + RNNoise's internal overlap/lookahead (2 frames)

    ~NeuralCleaner() { release(); }

    bool prepare (double sampleRate, int numChannels)
    {
        release();
        available = std::abs (sampleRate - 48000.0) < 1.0;
        if (! available) return false;
        chans.resize ((size_t) numChannels);
        for (auto& c : chans)
        {
            c.st = rnnoise_create (nullptr);
            c.in.assign (frame, 0.0f); c.out.assign (frame, 0.0f);
            c.dry.assign (latencySamples, 0.0f); c.tmpIn.assign (frame, 0.0f); c.tmpOut.assign (frame, 0.0f);
        }
        pos = dpos = 0;
        return true;
    }

    bool isAvailable() const { return available; }

    // mix: 0 = dry (delayed), 1 = fully cleaned
    void process (juce::AudioBuffer<float>& buf, float mix)
    {
        if (! available) return;
        const int n = buf.getNumSamples(), nch = juce::jmin (buf.getNumChannels(), (int) chans.size());
        for (int i = 0; i < n; ++i)
        {
            for (int ch = 0; ch < nch; ++ch)
            {
                auto& c = chans[(size_t) ch];
                float* d = buf.getWritePointer (ch);
                const float x = d[i];
                const float dry = c.dry[(size_t) dpos];
                c.dry[(size_t) dpos] = x;
                d[i] = c.out[(size_t) pos] * mix + dry * (1.0f - mix);
                c.in[(size_t) pos] = x;
            }
            if (++dpos == latencySamples) dpos = 0;
            if (++pos == frame)
            {
                pos = 0;
                for (int ch = 0; ch < nch; ++ch)
                {
                    auto& c = chans[(size_t) ch];
                    for (int k = 0; k < frame; ++k) c.tmpIn[(size_t) k] = c.in[(size_t) k] * 32768.0f;
                    vad = rnnoise_process_frame (c.st, c.tmpOut.data(), c.tmpIn.data());
                    for (int k = 0; k < frame; ++k) c.out[(size_t) k] = c.tmpOut[(size_t) k] / 32768.0f;
                }
            }
        }
    }

    float vad = 0.0f; // voice probability of the last frame

private:
    struct Chan { DenoiseState* st = nullptr; std::vector<float> in, out, dry, tmpIn, tmpOut; };
    void release() { for (auto& c : chans) if (c.st) rnnoise_destroy (c.st); chans.clear(); }
    std::vector<Chan> chans;
    int pos = 0, dpos = 0;
    bool available = false;
};
