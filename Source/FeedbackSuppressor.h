#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

// Adaptive notch-filter feedback suppressor.
// Watches its own output for narrow, prominent, persistent spectral peaks and
// drops a deep narrow notch on each one. Zero added latency.
class FeedbackSuppressor
{
public:
    static constexpr int numNotches = 24;
    static constexpr int fftOrder = 12, fftSize = 1 << fftOrder, numBins = fftSize / 2;

    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        void setPeak (double rate, double f, double q, double dB)
        {
            const double A = std::pow (10.0, dB / 40.0), w = 2.0 * juce::MathConstants<double>::pi * f / rate;
            const double al = std::sin (w) / (2.0 * q), c = std::cos (w), a0 = 1.0 + al / A;
            b0 = float ((1.0 + al * A) / a0); b1 = float (-2.0 * c / a0); b2 = float ((1.0 - al * A) / a0);
            a1 = b1; a2 = float ((1.0 - al / A) / a0);
        }
    };
    struct State { float z1 = 0, z2 = 0; };

    struct Notch { double freq = 1000.0, gainDb = 0.0, age = 0.0; };

    void prepare (double sampleRate, int numChannels)
    {
        fs = sampleRate;
        fft = std::make_unique<juce::dsp::FFT> (fftOrder);
        window.resize (fftSize);
        for (int i = 0; i < fftSize; ++i)
            window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) fftSize);
        ring.assign (fftSize, 0.0f);
        work.assign (fftSize * 2, 0.0f);
        mag.assign (numBins, -120.0f);
        states.assign ((size_t) juce::jmax (1, numChannels), {});
        hop = juce::roundToInt (512.0 * fs / 48000.0);
        hopMs = 1000.0 * hop / fs;
        clear();
    }

    void clear()
    {
        for (auto& n : notches) n = {};
        for (auto& b : coeffs) b = {};
        for (auto& c : counts) c = 0;
        for (auto& ch : states) for (auto& s : ch) s = {};
        caught = 0;
    }

    void setStrength (float s) { strength = juce::jlimit (0.0f, 1.0f, s); }
    void requestClear() { clearRequested = true; }

    // tuning (defaults chosen with Tests/LoopTest.cpp)
    int activeNotches = numNotches; // how many of the notch slots may be used
    int growthMode = 2;             // hops a ring must keep getting louder before it's caught 3x faster (0 = off)

    // In-place processing. All channels get the same notches; detection runs on the mono sum.
    void process (juce::AudioBuffer<float>& buf, bool bypassed)
    {
        if (clearRequested.exchange (false)) clear();
        const int n = buf.getNumSamples(), nch = juce::jmin (buf.getNumChannels(), (int) states.size());
        int done = 0;
        while (done < n)
        {
            const int todo = juce::jmin (n - done, hop - hopPos);
            for (int ch = 0; ch < nch; ++ch)
            {
                auto* d = buf.getWritePointer (ch, done);
                if (! bypassed && strength > 0.0f)
                    for (int k = 0; k < numNotches; ++k)
                    {
                        if (notches[(size_t) k].gainDb > -0.05) continue;
                        auto& c = coeffs[(size_t) k]; auto& s = states[(size_t) ch][(size_t) k];
                        for (int i = 0; i < todo; ++i)
                        {
                            const float x = d[i], y = c.b0 * x + s.z1;
                            s.z1 = c.b1 * x - c.a1 * y + s.z2;
                            s.z2 = c.b2 * x - c.a2 * y;
                            d[i] = y;
                        }
                    }
            }
            for (int i = 0; i < todo; ++i)
            {
                float m = 0;
                for (int ch = 0; ch < nch; ++ch) m += buf.getReadPointer (ch)[done + i];
                ring[(size_t) ringPos] = m / (float) juce::jmax (1, nch);
                ringPos = (ringPos + 1) & (fftSize - 1);
            }
            hopPos += todo; done += todo;
            if (hopPos >= hop) { hopPos = 0; analyse (bypassed); }
        }
    }

    // ---- for the UI (read from message thread) ----
    juce::SpinLock uiLock;
    std::array<float, numBins> uiMag {};
    std::array<float, numNotches> uiFreq {}, uiGain {};
    std::atomic<int> caught { 0 };
    std::atomic<bool> ringing { false };
    double getSampleRate() const { return fs; }

private:
    void analyse (bool bypassed)
    {
        for (int i = 0; i < fftSize; ++i)
            work[(size_t) i] = ring[(size_t) ((ringPos + i) & (fftSize - 1))] * window[(size_t) i];
        std::fill (work.begin() + fftSize, work.end(), 0.0f);
        fft->performFrequencyOnlyForwardTransform (work.data(), true);
        const float norm = 4.0f / (float) fftSize; // sine amplitude -> dBFS with Hann
        for (int i = 0; i < numBins; ++i)
            mag[(size_t) i] = 20.0f * std::log10 (work[(size_t) i] * norm + 1e-9f);

        const float s = bypassed ? 0.0f : strength;
        const double thr = 30.0 - 18.0 * s, maxCut = -(6.0 + 30.0 * s);
        const int need = juce::jmax (2, juce::roundToInt ((720.0 - 400.0 * s) / hopMs));
        const int lo = (int) std::ceil (120.0 * fftSize / fs), hi = juce::jmin (numBins - 30, (int) (12000.0 * fftSize / fs));
        constexpr int W = 24;
        std::array<bool, maxBuckets> seen {};
        bool ring_ = false;

        // pass 1: find prominent peaks
        int np = 0;
        for (int i = juce::jmax (lo, W + 1); i < hi && np < maxPeaks; ++i)
        {
            const float v = mag[(size_t) i];
            if (v < -60.0f || v < mag[(size_t) i - 1] || v < mag[(size_t) i + 1]) continue;
            float sum = 0; int cnt = 0;
            for (int j = i - W; j <= i + W; ++j) if (std::abs (j - i) > 3) { sum += mag[(size_t) j]; ++cnt; }
            const float prom = v - sum / (float) cnt;
            if (prom < 10.0f) continue;
            const double a = mag[(size_t) i - 1], c = mag[(size_t) i + 1];
            const double den = a - 2 * v + c, off = std::abs (den) > 1e-9 ? 0.5 * (a - c) / den : 0.0;
            peaks[(size_t) np++] = { ((double) i + juce::jlimit (-0.5, 0.5, off)) * fs / fftSize, v, prom, i };
        }
        // a peak that belongs to a harmonic series (voice, instrument) is not feedback
        auto harmonic = [&] (double f) {
            for (int k = 0; k < np; ++k)
            {
                const double r = peaks[(size_t) k].f / f;
                for (double m : { 0.5, 1.0 / 3.0, 0.25, 2.0, 3.0, 1.5, 2.0 / 3.0 })
                    if (std::abs (r / m - 1.0) < 0.015) return true;
            }
            return false;
        };
        // pass 2: decide
        for (int p = 0; p < np; ++p)
        {
            const auto& pk = peaks[(size_t) p];
            if (pk.prom > 22.0f && pk.db > -40.0f) ring_ = true;
            if (pk.prom < thr || s <= 0.0f || pk.db < -55.0f) continue;
            const bool harm = harmonic (pk.f);
            if (harm && pk.prom < thr + 12.0) continue; // only a really extreme harmonic peak still counts

            const int key = juce::jlimit (0, maxBuckets - 1, (int) std::lround (std::log2 ((double) pk.bin) * 48.0));
            seen[(size_t) key] = true;
            // a ring that is getting louder is feedback taking off: catch it 3x faster
            const bool growing = pk.db > lastDb[(size_t) key] + 0.3f;
            lastDb[(size_t) key] = pk.db;
            growRun[(size_t) key] = growing ? growRun[(size_t) key] + 1 : 0;
            counts[(size_t) key] += (growthMode > 0 && ! harm && growRun[(size_t) key] >= growthMode) ? 3 : 1;
            if (counts[(size_t) key] < need) continue;
            counts[(size_t) key] = 0;
            const double f = pk.f;

            Notch* nt = nullptr;
            for (auto& x : notches)
                if (x.gainDb < 0 && std::abs (std::log2 (x.freq / f)) < 0.04) { nt = &x; break; }
            if (nt == nullptr)
            {
                // use a free slot, else retire the notch that has been idle longest
                for (int q = 0; q < activeNotches; ++q) if (notches[(size_t) q].gainDb >= -0.05) { nt = &notches[(size_t) q]; break; }
                if (nt == nullptr) { nt = &notches[0]; for (int q = 0; q < activeNotches; ++q) if (notches[(size_t) q].age > nt->age) nt = &notches[(size_t) q]; }
                nt->freq = f; nt->gainDb = -3.0 + 0.5 * maxCut; ++caught;
            }
            else nt->gainDb -= 6.0;
            nt->gainDb = juce::jmax (maxCut, nt->gainDb);
            nt->age = 0;
        }
        for (int k = 0; k < maxBuckets; ++k) if (! seen[(size_t) k]) { counts[(size_t) k] = 0; lastDb[(size_t) k] = -200.0f; growRun[(size_t) k] = 0; }

        const double dt = hopMs / 1000.0;
        for (int k = 0; k < numNotches; ++k)
        {
            auto& nt = notches[(size_t) k];
            nt.age += dt;
            if (nt.age > 4.0) nt.gainDb = juce::jmin (0.0, nt.gainDb + 1.5 * dt);
            nt.gainDb = juce::jmax (nt.gainDb, maxCut);
            coeffs[(size_t) k].setPeak (fs, nt.freq, 30.0, nt.gainDb);
        }
        ringing = ring_;

        const juce::SpinLock::ScopedTryLockType tl (uiLock);
        if (tl.isLocked())
        {
            std::copy (mag.begin(), mag.end(), uiMag.begin());
            for (int k = 0; k < numNotches; ++k) { uiFreq[(size_t) k] = (float) notches[(size_t) k].freq; uiGain[(size_t) k] = (float) notches[(size_t) k].gainDb; }
        }
    }

    static constexpr int maxBuckets = 640, maxPeaks = 64;
    struct Peak { double f; float db, prom; int bin; };
    std::array<Peak, maxPeaks> peaks {};
    double fs = 48000.0, hopMs = 10.7;
    int hop = 512, hopPos = 0, ringPos = 0;
    float strength = 1.0f;
    std::atomic<bool> clearRequested { false };
    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window, ring, work, mag;
    std::array<Notch, numNotches> notches {};
    std::array<Biquad, numNotches> coeffs {};
    std::vector<std::array<State, numNotches>> states;
    std::array<int, maxBuckets> counts {};
    std::array<float, maxBuckets> lastDb {};
    std::array<int, maxBuckets> growRun {};
};
