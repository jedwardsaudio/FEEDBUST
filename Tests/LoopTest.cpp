// Offline closed-loop test: a synthetic voice goes through the suppressor into a
// simulated speaker -> room -> mic path that feeds back. Measures how much more
// loop gain the system tolerates before it howls, with Strength at 0% vs 100%.
#include "FeedbackChain.h"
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

static bool noiseSource = false;
struct Voice
{
    std::mt19937 rng { 7 };
    double ph = 0, f0 = 140, env = 0, target = 0, vph = 0, drift = 0; int left = 0;
    BQ f1, f2; ST s1, s2;
    float next()
    {
        if (noiseSource) return std::normal_distribution<float> (0.0f, 0.05f) (rng);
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

struct Cfg { const char* name; float strength; bool cancel, shift; float mu = 0.02f, shiftHz = 4.0f; };
static double moveAmt = 24.0, moveHz = 0.3;

// returns output RMS relative to the open-loop voice RMS over the last 4 s, in dB
// moving: the mic drifts (path delay swings +-0.5 ms, 0.3 Hz) so the canceller must keep tracking
static double simulate (double loopDb, const Cfg& cfg, bool moving, int* caughtOut = nullptr, double seconds = 16)
{
    FeedbackChain chain; chain.prepare (fs, 1); chain.shiftHz = cfg.shiftHz; chain.afc.setStepSize (cfg.mu); chain.configure (cfg.strength, cfg.cancel, cfg.shift, false);
    Voice v;
    const int block = 64, total = (int) (seconds * fs);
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
            const double D = 657.0 + (moving ? moveAmt * std::sin (2 * M_PI * moveHz * t / fs) : 0.0);
            const double rp = t - D; const int r0 = (int) std::floor (rp); const float fr = (float) (rp - r0);
            float r = r0 >= 1 ? hist[(size_t) r0] * (1 - fr) + hist[(size_t) r0 + 1] * fr : 0.0f;
            for (int k = 0; k < 4; ++k) r = run (room[k], rs[k], r);
            hp = hpa * (hp + r - hpx); hpx = r;            // high-pass
            lp = (1 - lpa) * hp + lpa * lp;                // low-pass
            const float fbk = std::tanh (g * lp * 2.0f) * 0.5f; // speaker/amp saturates
            const float vs = v.next();
            buf.setSample (0, i, vs + fbk);
            if (t > total - 4 * fs) eVoice += (double) vs * vs;
        }
        for (int done = 0; done < block;)
        {
            const int m = chain.chunkSize (block - done);
            chain.process (buf, done, m, false);
            chain.pushReference (buf, done, m);
            done += m;
        }
        for (int i = 0; i < block; ++i)
        {
            hist[(size_t) (n + i)] = buf.getSample (0, i);
            if (n + i > total - 4 * fs) eOut += (double) buf.getSample (0, i) * buf.getSample (0, i);
        }
    }
    if (caughtOut) *caughtOut = chain.notches.caught.load();
    return 10 * std::log10 (eOut / eVoice);
}

static double maxStable (const Cfg& c, bool moving)
{
    double best = -99;
    for (double db = -12; db <= 30; db += 1.0)
    {
        if (simulate (db, c, moving) < 6.0) best = db; // output within 6 dB of the dry voice = no howl
        else break;
    }
    return best;
}

static void explore()
{
    Cfg cs[] = { {"afc mu.05",0,true,false,0.05f}, {"afc mu.1",0,true,false,0.1f}, {"afc mu.3",0,true,false,0.3f}, {"afc mu.6",0,true,false,0.6f},
                 {"notch+afc mu.1",1,true,false,0.1f}, {"notch+afc mu.3",1,true,false,0.3f} };
    noiseSource = juce::SystemStats::getEnvironmentVariable ("FB_NOISE", "0") == "1";
    for (auto& c : cs) { moveAmt = 12; moveHz = 0.2; const double a = maxStable (c, false), b = maxStable (c, true), v = simulate (-40, c, false);
        std::printf ("%-22s still %+3.0f  moving %+3.0f  voice %+5.1f dB\n", c.name, a, b, v); std::fflush (stdout); }
}

int main (int argc, char** argv)
{
    if (argc > 1 && juce::String (argv[1]) == "explore") { explore(); return 0; }
    const Cfg cfgs[] = { { "Off", 0.0f, false, false },
                         { "Notches only (v1 setting)", 1.0f, false, false },
                         { "Notches + shift", 1.0f, false, true },
                         { "Canceller + shift", 0.0f, true, true },
                         { "All: canceller + notches + shift", 1.0f, true, true } };
    std::printf ("Max stable loop gain (higher = more gain before feedback):\n");
    std::printf ("%-34s %12s %12s\n", "", "mic still", "mic moving");
    double off[2] {};
    for (auto& c : cfgs)
    {
        const double a = maxStable (c, false), b = maxStable (c, true);
        if (&c == &cfgs[0]) { off[0] = a; off[1] = b; }
        std::printf ("%-34s %+6.0f dB (+%2.0f) %+6.0f dB (+%2.0f)\n", c.name, a, a - off[0], b, b - off[1]);
    }
    int caught = 0;
    simulate (-20, cfgs[4], false, &caught, 12);
    std::printf ("\nNo feedback present, 12 s of voice, all stages on: %d notches placed (want ~0)\n", caught);
    const double clean = simulate (-40, cfgs[4], false);
    std::printf ("Voice level through the chain with no feedback: %+.1f dB (want ~0)\n", clean);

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
