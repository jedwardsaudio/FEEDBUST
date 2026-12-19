// WebAssembly entry points for the FeedBust web app. Same DSP as the plugin:
// FeedbackSuppressor (notches) -> NeuralCleaner (RNNoise AI Clean) -> output gain.
// Mono: one mic in, one channel out. Runs inside an AudioWorklet (128-sample blocks).
#include "FeedbackSuppressor.h"
#include "NeuralCleaner.h"
#include <emscripten/emscripten.h>

namespace
{
FeedbackSuppressor* fb = nullptr;
NeuralCleaner* nc = nullptr;
float io[1024];
float outGain = 1.0f;
bool aiWasOn = false, studioWas = false;
}

extern "C" {
EMSCRIPTEN_KEEPALIVE float* fb_io() { return io; }

EMSCRIPTEN_KEEPALIVE int fb_init (double sampleRate)
{
    delete fb; delete nc;
    fb = new FeedbackSuppressor(); fb->prepare (sampleRate, 1);
    nc = new NeuralCleaner();
    return nc->prepare (sampleRate, 1) ? 1 : 0;
}

// process n (<= 1024) samples in io[] in place; returns the current added latency in samples
EMSCRIPTEN_KEEPALIVE int fb_process (int n, float strength, int ai, float clean, int studio, float outDb, int bypass)
{
    if (fb == nullptr) return 0;
    float* chans[1] = { io };
    juce::AudioBuffer<float> b (chans, 1, n);
    fb->setStrength (strength);
    fb->process (b, bypass != 0);
    const bool aiOn = ai != 0 && nc->isAvailable();
    if (studioWas != (studio != 0)) { nc->reset(); studioWas = studio != 0; }
    aiWasOn = aiOn;
    const auto mode = studio ? NeuralCleaner::Mode::studio : NeuralCleaner::Mode::live;
    if (aiOn) nc->process (b, bypass ? 0.0f : clean, mode);
    const float target = bypass ? 1.0f : std::pow (10.0f, outDb / 20.0f);
    for (int i = 0; i < n; ++i) { outGain += 0.002f * (target - outGain); io[i] *= outGain; }
    return aiOn ? nc->latencyFor (mode) : 0;
}

EMSCRIPTEN_KEEPALIVE void fb_clear() { if (fb) fb->requestClear(); }
EMSCRIPTEN_KEEPALIVE int fb_caught() { return fb ? fb->caught.load() : 0; }
EMSCRIPTEN_KEEPALIVE int fb_ringing() { return fb && fb->ringing.load() ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int fb_num_notches() { return FeedbackSuppressor::numNotches; }
EMSCRIPTEN_KEEPALIVE float fb_notch_freq (int k) { return fb ? fb->uiFreq[(size_t) k] : 0.0f; }
EMSCRIPTEN_KEEPALIVE float fb_notch_gain (int k) { return fb ? fb->uiGain[(size_t) k] : 0.0f; }
EMSCRIPTEN_KEEPALIVE float fb_vad() { return nc ? nc->vad : 0.0f; }
}
