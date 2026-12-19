#include "NeuralCleaner.h"
#include <chrono>
#include <cstdio>
int main()
{
    for (auto m : { NeuralCleaner::Mode::studio, NeuralCleaner::Mode::live })
    {
        NeuralCleaner nc; nc.prepare (48000, 1);
        juce::AudioBuffer<float> b (1, 128); juce::Random r;
        const int blocks = 48000 * 20 / 128;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < blocks; ++i) { for (int k = 0; k < 128; ++k) b.setSample (0, k, r.nextFloat() - 0.5f); nc.process (b, 1.0f, m); }
        const double s = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
        std::printf ("%s: %.1f%% of one core per channel\n", m == NeuralCleaner::Mode::live ? "Live" : "Studio", 100 * s / 20.0);
    }
}
