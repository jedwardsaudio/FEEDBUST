#include "NeuralCleaner.h"
#include <chrono>
#include <cstdio>
int main()
{
    for (double rate : { 48000.0, 44100.0 })
    for (auto m : { NeuralCleaner::Mode::studio, NeuralCleaner::Mode::live })
    {
        NeuralCleaner nc; nc.prepare (rate, 1);
        juce::AudioBuffer<float> b (1, 128); juce::Random r;
        const int blocks = (int) (rate * 20 / 128);
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < blocks; ++i) { for (int k = 0; k < 128; ++k) b.setSample (0, k, r.nextFloat() - 0.5f); nc.process (b, 1.0f, m); }
        const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("%.1f kHz %s: %.1f%% of one core per channel\n", rate / 1000, m == NeuralCleaner::Mode::live ? "Live" : "Studio", 100 * s / 20.0);
    }
}
