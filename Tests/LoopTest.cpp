// Offline closed-loop test: a synthetic voice goes through the suppressor into a
// simulated speaker -> room -> mic path that feeds back. Measures how much more
// loop gain the system tolerates before it howls, with Strength at 0% vs 100%.
#include "FeedbackSuppressor.h"
#include "NeuralCleaner.h"
#include <cstdio>
#include <random>

static constexpr double fs = 48000.0;
using BQ = FeedbackSuppressor::Biquad;
using ST = FeedbackSuppressor::State;
static inline float run (const BQ& c, ST& s, float x)
{
    const float y = c.b0 * x + s.z1; s.z1 = c.b1 * x - c.a1 * y + s.z2; s.z2 = c.b2 * x - c.a2 * y; return y;
}

struct Voice
{
    std::mt19937 rng { 7 };
    double ph = 0, f0 = 140, env = 0, target = 0, vph = 0, drift = 0; int left = 0;
    BQ f1, f2; ST s1, s2;
    float next()
    {
        if (--left <= 0)
        {
            std::uniform_real_distribution<double> u (0, 1);
            const bool talk = u (rng) > 0.25;
            target = talk ? 0.25 : 0.0; f0 = 110 + 80 * u (rng);
            left = (int) ((0.12 + 0.25 * u (rng)) * fs);
            f1.setPeak (fs, 300 + 500 * u (rng), 4, 18); f2.setPeak (fs, 900 + 1600 * u (rng), 5, 14);
        }
        env += (target - env) * 0.002;
        // natural pitch movement: slow drift within a syllable + light 5 Hz vibrato (~0.7%)
        vph += 5.0 / fs; drift += 0.000004 * (std::uniform_real_distribution<double> (-1, 1) (rng));
        drift = juce::jlimit (-0.03, 0.03, drift);
        ph += f0 * (1.0 + drift + 0.007 * std::sin (2 * M_PI * vph)) / fs; if (ph >= 1) ph -= 1;
        const float saw = (float) (2 * ph - 1) * 0.1f;
        return (float) env * run (f2, s2, run (f1, s1, saw));
    }
};

// returns output RMS relative to the open-loop voice RMS over the last 4 s, in dB
static double simulate (double loopDb, float strength, int* caughtOut = nullptr, bool verbose = false)
{
    FeedbackSuppressor fb; fb.prepare (fs, 1); fb.setStrength (strength);
    Voice v;
    const int D = 657, block = 64, total = (int) (12 * fs);
    std::vector<float> hist (total + block, 0.0f);
    BQ room[4]; ST rs[4] {};
    const double modes[4][2] = { { 392, 9 }, { 1187, 11 }, { 2640, 9 }, { 3890, 7 } };
    for (int k = 0; k < 4; ++k) room[k].setPeak (fs, modes[k][0], 9, modes[k][1]);
    float hp = 0, hpx = 0, lp = 0;
    const float g = (float) std::pow (10.0, loopDb / 20.0);
    const float hpa = (float) std::exp (-2 * M_PI * 160 / fs), lpa = (float) std::exp (-2 * M_PI * 6000 / fs);
    juce::AudioBuffer<float> buf (1, block);
    double eOut = 0, eVoice = 0;
    for (int n = 0; n < total; n += block)
    {
        for (int i = 0; i < block; ++i)
        {
            const int t = n + i;
            float r = t >= D ? hist[(size_t) (t - D)] : 0.0f;
            for (int k = 0; k < 4; ++k) r = run (room[k], rs[k], r);
            hp = hpa * (hp + r - hpx); hpx = r;            // high-pass
            lp = (1 - lpa) * hp + lpa * lp;                // low-pass
            const float fbk = std::tanh (g * lp * 2.0f) * 0.5f; // speaker/amp saturates
            const float vs = v.next();
            buf.setSample (0, i, vs + fbk);
            if (t > total - 4 * fs) eVoice += (double) vs * vs;
        }
        fb.process (buf, false);
        for (int i = 0; i < block; ++i)
        {
            hist[(size_t) (n + i)] = buf.getSample (0, i);
            if (n + i > total - 4 * fs) eOut += (double) buf.getSample (0, i) * buf.getSample (0, i);
        }
    }
    if (caughtOut) *caughtOut = fb.caught.load();
    const double r = 10 * std::log10 (eOut / eVoice);
    if (verbose) std::printf ("  loop %+5.1f dB  strength %3.0f%%  out/voice %+6.1f dB  notches set %d\n", loopDb, strength * 100, r, fb.caught.load());
    return r;
}

static double maxStable (float strength)
{
    double best = -99;
    for (double db = -12; db <= 24; db += 0.5)
    {
        if (simulate (db, strength) < 6.0) best = db; // out within 6 dB of the dry voice = no howl
        else break;
    }
    return best;
}

int main()
{
    int caught = 0;
    std::printf ("Closed-loop examples:\n");
    simulate (2, 0.0f, nullptr, true);
    simulate (2, 1.0f, nullptr, true);
    simulate (8, 1.0f, nullptr, true);

    const double a = maxStable (0.0f), b = maxStable (0.5f), c = maxStable (1.0f);
    std::printf ("\nMax stable loop gain:  off %+.1f dB | 50%% %+.1f dB | 100%% %+.1f dB\n", a, b, c);
    std::printf ("Extra gain before feedback at 100%%: %.1f dB\n", c - a);

    simulate (-20, 1.0f, &caught);
    std::printf ("\nNo feedback present, 12 s of voice at 100%%: %d notches placed (want ~0)\n", caught);

    // neural stage latency check by cross-correlation
    NeuralCleaner nc; nc.prepare (fs, 1);
    Voice v; const int N = (int) (6 * fs);
    juce::AudioBuffer<float> in (1, N), out (1, N);
    for (int i = 0; i < N; ++i) in.setSample (0, i, v.next());
    out.makeCopyOf (in);
    for (int i = 0; i < N; i += 256) { juce::AudioBuffer<float> b (out.getArrayOfWritePointers(), 1, i, juce::jmin (256, N - i)); nc.process (b, 1.0f, NeuralCleaner::Mode::studio); }
    int bestLag = 0; double bestC = -1;
    for (int lag = 0; lag < 2000; ++lag)
    {
        double s = 0; for (int i = (int) fs; i < N - 2000; ++i) s += (double) in.getSample (0, i) * out.getSample (0, i + lag);
        if (s > bestC) { bestC = s; bestLag = lag; }
    }
    std::printf ("Neural stage (Studio) measured delay: %d samples (%.1f ms), declared %d\n", bestLag, bestLag / 48.0, NeuralCleaner::studioLatency);
    return 0;
}
