#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cmath>
#include <vector>
extern "C" {
#include <rnnoise.h>
}

// Windowed-sinc sample-rate converter for a fixed ratio, evaluated at arbitrary
// positions. Kaiser-windowed (beta 8), cutoff 0.45 x the lower of the two rates,
// half-width of 16 samples at the lower rate (~60 dB stopband).
struct SincKernel
{
    int halfWidth = 16;          // in source samples
    float scale = 1.0f;          // 2 * cutoff / source rate
    static constexpr int res = 256;
    std::vector<float> table;    // kernel(x) for x = 0 .. halfWidth in 1/res steps

    void design (double srcRate, double cutoffHz, double lowerRate)
    {
        halfWidth = (int) std::ceil (16.0 * srcRate / lowerRate);
        scale = (float) (2.0 * cutoffHz / srcRate);
        table.resize ((size_t) (halfWidth * res + 2));
        const double beta = 8.0, i0b = bessel0 (beta);
        for (size_t i = 0; i < table.size(); ++i)
        {
            const double x = (double) i / res, t = x / halfWidth;
            const double sx = scale * x;
            const double sinc = std::abs (sx) < 1e-12 ? 1.0 : std::sin (juce::MathConstants<double>::pi * sx) / (juce::MathConstants<double>::pi * sx);
            const double w = t >= 1.0 ? 0.0 : bessel0 (beta * std::sqrt (1.0 - t * t)) / i0b;
            table[i] = (float) (scale * sinc * w);
        }
    }
    float at (double x) const
    {
        x = std::abs (x) * res;
        const int i = (int) x;
        if (i >= (int) table.size() - 1) return 0.0f;
        const float f = (float) (x - i);
        return table[(size_t) i] + f * (table[(size_t) i + 1] - table[(size_t) i]);
    }
    static double bessel0 (double x)
    {
        double s = 1, t = 1;
        for (int k = 1; k < 30; ++k) { t *= (x / (2.0 * k)) * (x / (2.0 * k)); s += t; }
        return s;
    }
};

// On-device neural voice cleaner built on RNNoise (a small recurrent network).
// RNNoise runs at 48 kHz; at any other host rate (e.g. 44.1, 88.2, 96 kHz) it is fed
// through a 48 kHz internal timeline via a windowed-sinc converter.
//
// Studio mode: RNNoise's own output. Best quality, 30 ms delay at 48 kHz
//   (10 ms frame buffering + 10 ms window overlap + 10 ms lookahead); at other rates
//   the audio is converted to 48 kHz and back, adding ~0.7 ms.
//
// Live mode: RNNoise runs alongside the signal only to decide how far to turn
//   down each of its 32 bands. Those gains are applied to the live signal at the
//   host rate through a short STFT (128 points up to 48 kHz, 256 above: ~2.7-2.9 ms).
//   Only the network's side feed is resampled, so the audio path stays short.
//   The network's decisions arrive ~10-20 ms late, so a fast detector on 7 frequency
//   regions opens them the moment a word starts (energy jumps in 3+ regions at once)
//   and, once the network no longer hears a voice, closes regions that have fallen
//   back to their noise floor.
class NeuralCleaner
{
public:
    enum class Mode { live, studio };

    static constexpr int frame = 480;                 // RNNoise frame at 48 kHz
    static constexpr int nativeStudioLatency = 3 * frame; // measured: 1440 samples (30 ms) at 48 kHz
    static constexpr int maxN = 256;
    static constexpr int stagger = 4;                 // live mode runs 4 network copies 2.5 ms apart
    static constexpr double netRate = 48000.0;

    ~NeuralCleaner() { release(); }

    bool prepare (double sampleRate, int numChannels)
    {
        release();
        rate = sampleRate;
        available = rate >= 16000.0 && rate <= 192000.0;
        if (! available) return false;
        native = std::abs (rate - netRate) < 1.0;
        rho = netRate / rate;

        // live-mode STFT sized to keep ~2.7 ms and similar bin widths at high rates
        stftOrder = rate > 60000.0 ? 8 : 7;
        N = 1 << stftOrder; hop = N / 4; nBins = N / 2 + 1;
        fft = std::make_unique<juce::dsp::FFT> (stftOrder);
        for (int i = 0; i < N; ++i)
            win[(size_t) i] = std::sqrt (0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) N));
        // onset-detector regions by frequency: 0-750, -1.5k, -2.6k, -4.1k, -6.4k, -12.4k, rest
        // (at 48 kHz these land exactly on bins 2, 4, 7, 11, 17, 33, where the tuning was done)
        const double groupHz[numGroups] = { 0, 750, 1500, 2625, 4125, 6375, 12375 };
        for (int gi = 0; gi < numGroups; ++gi) groupStart[gi] = (int) std::lround (groupHz[gi] * N / rate);
        groupStart[numGroups] = nBins;
        for (int k = 0, gi = 0; k < nBins; ++k) { while (gi < numGroups - 1 && k >= groupStart[gi + 1]) ++gi; binGroup[(size_t) k] = gi; }

        // rate conversion to/from the network's 48 kHz timeline
        const double lower = juce::jmin (rate, netRate), cutoff = 0.45 * lower;
        up.design (rate, cutoff, lower);
        down.design (netRate, cutoff, lower);
        studioDelay = native ? nativeStudioLatency
                             : (int) std::ceil ((nativeStudioLatency + down.halfWidth) / rho) + up.halfWidth + 2;

        const int nb = rnnoise_get_num_bands();
        edges.resize ((size_t) nb + 2);
        rnnoise_get_band_edges_hz (edges.data());
        numBands = nb;

        chans.resize ((size_t) numChannels);
        for (auto& c : chans)
        {
            c.st = rnnoise_create (nullptr);
            c.extra.clear(); for (int j = 1; j < stagger; ++j) c.extra.push_back (rnnoise_create (nullptr));
            c.in.assign (frame, 0.0f); c.tmpIn.assign (frame, 0.0f); c.tmpOut.assign (frame, 0.0f);
            c.dry.assign ((size_t) studioDelay, 0.0f);
            c.bandG.assign ((size_t) nb, 1.0f);
        }
        reset();
        return true;
    }

    bool isAvailable() const { return available; }
    int latencyFor (Mode m) const { return m == Mode::live ? N : studioDelay; }
    double getSampleRate() const { return rate; }

    void reset()
    {
        for (auto& c : chans)
        {
            std::fill (c.in.begin(), c.in.end(), 0.0f); std::fill (c.dry.begin(), c.dry.end(), 0.0f);
            c.ring.fill (0.0f); c.ola.fill (0.0f); c.outQ.fill (0.0f);
            c.hostRing.fill (0.0f); c.wet.fill (0.0f);
            c.ges.fill (0.0f); c.gnf.fill (0.0f); c.ghold.fill (0.0f); c.gcap.fill (1.0f); c.g.fill (1.0f); c.target.fill (1.0f);
        }
        pos = dpos = spos = rpos = 0; hostCount = 0; netCount = 0;
    }

    // mix: 0 = untouched (but still delayed by the mode's latency), 1 = fully cleaned
    void process (juce::AudioBuffer<float>& buf, float mix, Mode mode)
    {
        if (! available) return;
        const int n = buf.getNumSamples(), nch = juce::jmin (buf.getNumChannels(), (int) chans.size());
        const int dlen = (int) chans[0].dry.size();
        for (int i = 0; i < n; ++i)
        {
            // 1) take the input sample
            for (int ch = 0; ch < nch; ++ch)
            {
                auto& c = chans[(size_t) ch];
                const float x = buf.getReadPointer (ch)[i];
                c.hostRing[(size_t) (hostCount & hostMask)] = x;
                if (mode == Mode::live) c.ring[(size_t) rpos] = x;
            }
            // 2) advance the network's 48 kHz timeline as far as this input allows
            if (native) feedNet (nch, mode, [&] (Chan& c) { return c.hostRing[(size_t) (hostCount & hostMask)]; });
            else
                while ((int64_t) std::floor ((double) netCount / rho) + up.halfWidth <= hostCount)
                {
                    const double p = (double) netCount / rho;
                    const int64_t k0 = (int64_t) std::floor (p);
                    feedNet (nch, mode, [&] (Chan& c) {
                        float acc = 0;
                        for (int64_t k = k0 - up.halfWidth + 1; k <= k0 + up.halfWidth; ++k)
                            if (k >= 0) acc += c.hostRing[(size_t) (k & hostMask)] * up.at (p - (double) k);
                        return acc; });
                }
            // 3) produce the output sample
            for (int ch = 0; ch < nch; ++ch)
            {
                auto& c = chans[(size_t) ch];
                float* d = buf.getWritePointer (ch);
                const float x = d[i];
                if (mode == Mode::studio)
                {
                    const float dry = c.dry[(size_t) dpos];
                    c.dry[(size_t) dpos] = x;
                    d[i] = wetAt (c, hostCount - studioDelay) * mix + dry * (1.0f - mix);
                }
                else d[i] = c.outQ[(size_t) spos];
            }
            if (++dpos >= dlen) dpos = 0;
            rpos = (rpos + 1) & (N - 1);
            if (++spos == hop) { spos = 0; if (mode == Mode::live) for (int ch = 0; ch < nch; ++ch) stftHop (chans[(size_t) ch], mix); }
            ++hostCount;
        }
    }

    float vad = 0.0f; // voice probability of the last frame

private:
    static constexpr int numGroups = 7;
    static constexpr int64_t hostMask = 4095, wetMask = 16383;

    struct Chan
    {
        DenoiseState* st = nullptr;
        std::vector<DenoiseState*> extra;
        std::vector<float> in, dry, tmpIn, tmpOut, bandG;
        std::array<float, maxN> ring {}, outQ {};
        std::array<float, 2 * maxN> ola {};
        std::array<float, maxN / 2 + 1> target {}, g {};
        std::array<float, numGroups + 1> ges {}, gnf {}, ghold {}, gcap {};
        std::array<float, (size_t) hostMask + 1> hostRing {};   // recent input at the host rate
        std::array<float, (size_t) wetMask + 1> wet {};         // RNNoise output on the 48 kHz timeline
        float vad = 0.0f;
    };

    // one sample on the 48 kHz timeline, for every channel
    template <typename Src>
    void feedNet (int nch, Mode mode, Src&& sample48)
    {
        for (int ch = 0; ch < nch; ++ch) { auto& c = chans[(size_t) ch]; c.in[(size_t) pos] = sample48 (c); }
        ++netCount;
        if (++pos == frame)
        {
            pos = 0;
            const int64_t base = netCount - frame - 2 * frame; // output frame = input 960 samples earlier
            for (int ch = 0; ch < nch; ++ch)
            {
                auto& c = chans[(size_t) ch];
                for (int k = 0; k < frame; ++k) c.tmpIn[(size_t) k] = c.in[(size_t) k] * 32768.0f;
                vad = c.vad = rnnoise_process_frame (c.st, c.tmpOut.data(), c.tmpIn.data());
                for (int k = 0; k < frame; ++k) c.wet[(size_t) ((base + k) & wetMask)] = c.tmpOut[(size_t) k] / 32768.0f;
                rnnoise_get_gains (c.st, c.bandG.data());
                bandsToBins (c);
            }
        }
        else if (mode == Mode::live && pos % (frame / stagger) == 0)
        {
            // staggered copies of the network: a fresh decision every frame/stagger samples
            const int j = pos / (frame / stagger) - 1;
            for (int ch = 0; ch < nch; ++ch)
            {
                auto& c = chans[(size_t) ch];
                for (int k = 0; k < frame; ++k) c.tmpIn[(size_t) k] = c.in[(size_t) ((pos + k) % frame)] * 32768.0f;
                c.vad = rnnoise_process_frame (c.extra[(size_t) j], c.tmpOut.data(), c.tmpIn.data());
                rnnoise_get_gains (c.extra[(size_t) j], c.bandG.data());
                bandsToBins (c);
            }
        }
    }

    // RNNoise output at host time t (may be fractional on the 48 kHz timeline)
    float wetAt (const Chan& c, int64_t t) const
    {
        if (t < 0) return 0.0f;
        if (native) return c.wet[(size_t) (t & wetMask)];
        const double p = (double) t * rho;
        const int64_t m0 = (int64_t) std::floor (p);
        float acc = 0;
        for (int64_t m = m0 - down.halfWidth + 1; m <= m0 + down.halfWidth; ++m)
            if (m >= 0) acc += c.wet[(size_t) (m & wetMask)] * down.at (p - (double) m);
        return acc;
    }

    // RNNoise band gains -> one target gain per STFT bin (averaged over the bin's width)
    void bandsToBins (Chan& c)
    {
        const float binHz = (float) rate / (float) N;
        for (int k = 0; k < nBins; ++k)
        {
            const float lo = juce::jmax (0.0f, ((float) k - 0.5f) * binHz), hi = ((float) k + 0.5f) * binHz;
            float sum = 0; int cnt = 0;
            for (float f = lo; f <= hi; f += 25.0f) { sum += gainAt (c, f); ++cnt; }
            c.target[(size_t) k] = cnt ? sum / (float) cnt : 1.0f;
        }
    }
    float gainAt (const Chan& c, float f) const
    {
        if (f >= edges[(size_t) numBands - 1]) return c.bandG[(size_t) numBands - 1];
        int b = 0;
        while (b < numBands - 1 && edges[(size_t) b + 1] <= f) ++b;
        const float t = (f - edges[(size_t) b]) / (edges[(size_t) b + 1] - edges[(size_t) b]);
        return (1.0f - t) * c.bandG[(size_t) b] + t * c.bandG[(size_t) b + 1];
    }

    void stftHop (Chan& c, float mix)
    {
        // analysis: last N input samples, oldest first
        for (int i = 0; i < N; ++i) work[(size_t) i] = c.ring[(size_t) ((rpos + i) & (N - 1))] * win[(size_t) i];
        std::fill (work.begin() + N, work.end(), 0.0f);
        fft->performRealOnlyForwardTransform (work.data(), true);

        // tuned with Tests/CleanTest.cpp (speech + noise at 0-20 dB SNR); per ~0.67 ms hop
        constexpr float floorG = 0.001f;             // up to 60 dB of reduction in silence
        constexpr float release = 0.85f;             // close time ~4 ms
        constexpr float holdDecay = 0.965f, onThr = 8.0f, nfUp = 0.003f, esA = 0.5f;
        constexpr float capLo = 3.0f, capHi = 9.0f, capMin = 0.05f, capVad = 0.5f;
        constexpr int minLit = 3;
        // onset detector on groups of bins (less noise flicker than single bins)
        for (int gi = 0; gi < numGroups; ++gi)
        {
            float e = 1e-12f;
            for (int k = groupStart[gi]; k < groupStart[gi + 1]; ++k)
                e += work[(size_t) (2 * k)] * work[(size_t) (2 * k)] + work[(size_t) (2 * k + 1)] * work[(size_t) (2 * k + 1)];
            auto& es = c.ges[(size_t) gi]; auto& nf = c.gnf[(size_t) gi];
            es = esA * es + (1.0f - esA) * e;
            if (nf <= 0.0f) nf = es;
            nf += (es < nf ? 0.3f : nfUp) * (es - nf);                       // noise floor: falls fast, rises slowly
            const float snrDb = 10.0f * std::log10 (es / (nf + 1e-12f));
            gOn[(size_t) gi] = juce::jlimit (0.0f, 1.0f, (snrDb - onThr) / 6.0f);
            // fast close: once the network stops hearing a voice, a region sitting at its noise floor
            // is closed right away instead of waiting for the network's (10-20 ms late) gains
            c.gcap[(size_t) gi] = juce::jlimit (capMin, 1.0f, (snrDb - capLo) / (capHi - capLo));
        }
        // speech starts across several regions at once; noise flickers in one at a time
        int lit = 0; for (int gi = 0; gi < numGroups; ++gi) lit += gOn[(size_t) gi] > 0.0f;
        for (int gi = 0; gi < numGroups; ++gi)
            c.ghold[(size_t) gi] = juce::jmax (lit >= minLit ? gOn[(size_t) gi] : 0.0f, c.ghold[(size_t) gi] * holdDecay);
        for (int k = 0; k < nBins; ++k)
        {
            const float re = work[(size_t) (2 * k)], im = work[(size_t) (2 * k + 1)];
            const int gi = binGroup[(size_t) k];
            const float net = c.vad < capVad ? juce::jmin (c.target[(size_t) k], c.gcap[(size_t) gi]) : c.target[(size_t) k];
            const float tg = juce::jmax (floorG, juce::jmax (net, c.ghold[(size_t) gi]));
            auto& g = c.g[(size_t) k];
            g = tg > g ? tg : tg + (g - tg) * release;                       // open instantly, close smoothly
            const float a = 1.0f - mix * (1.0f - g);
            work[(size_t) (2 * k)] = re * a; work[(size_t) (2 * k + 1)] = im * a;
        }
        fft->performRealOnlyInverseTransform (work.data());

        // overlap-add (sqrt-Hann^2 at 75% overlap sums to 2)
        for (int i = 0; i < N; ++i) c.ola[(size_t) i] += work[(size_t) i] * win[(size_t) i] * 0.5f;
        for (int i = 0; i < hop; ++i) c.outQ[(size_t) i] = c.ola[(size_t) i];
        std::copy (c.ola.begin() + hop, c.ola.begin() + 2 * N, c.ola.begin());
        std::fill (c.ola.begin() + 2 * N - hop, c.ola.begin() + 2 * N, 0.0f);
    }

    void release() { for (auto& c : chans) { if (c.st) rnnoise_destroy (c.st); for (auto* e : c.extra) rnnoise_destroy (e); } chans.clear(); }

    std::vector<Chan> chans;
    std::vector<float> edges;
    int numBands = 32;
    int stftOrder = 7, N = 128, hop = 32, nBins = 65;
    int groupStart[numGroups + 1] {};
    std::array<int, maxN / 2 + 1> binGroup {};
    std::unique_ptr<juce::dsp::FFT> fft;
    std::array<float, maxN> win {};
    std::array<float, 2 * maxN> work {};
    std::array<float, numGroups + 1> gOn {};
    SincKernel up, down;
    double rate = 48000.0, rho = 1.0;
    int studioDelay = nativeStudioLatency;
    int64_t hostCount = 0, netCount = 0;
    int pos = 0, dpos = 0, spos = 0, rpos = 0;
    bool available = false, native = true;
};
