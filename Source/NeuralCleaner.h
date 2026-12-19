#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cmath>
#include <vector>
extern "C" {
#include <rnnoise.h>
}

// On-device neural voice cleaner built on RNNoise (a small recurrent network).
//
// Studio mode: RNNoise's own output. Best quality, 30 ms delay
//   (10 ms frame buffering + 10 ms window overlap + 10 ms lookahead).
//
// Live mode: RNNoise runs alongside the signal only to decide how far to turn
//   down each of its 32 bands. Those gains are applied to the live signal through
//   a short 128-point STFT (2.7 ms delay). The network's decisions arrive
//   ~10-20 ms late, so a fast detector on 7 frequency regions opens them the moment
//   a word starts (energy jumps in 3+ regions at once) and, once the network no
//   longer hears a voice, closes regions that have fallen back to their noise floor.
class NeuralCleaner
{
public:
    enum class Mode { live, studio };

    static constexpr int frame = 480;
    static constexpr int studioLatency = 3 * frame;           // measured: 1440 samples (30 ms)
    static constexpr int stftOrder = 7, N = 1 << stftOrder;   // 128-point STFT
    static constexpr int hop = N / 4, nBins = N / 2 + 1;
    static constexpr int stagger = 4;                         // live mode runs 4 network copies 2.5 ms apart
    static constexpr int liveLatency = N;                     // 128 samples = 2.7 ms (measured in CleanTest)

    ~NeuralCleaner() { release(); }

    bool prepare (double sampleRate, int numChannels)
    {
        release();
        available = std::abs (sampleRate - 48000.0) < 1.0;
        if (! available) return false;

        fft = std::make_unique<juce::dsp::FFT> (stftOrder);
        for (int i = 0; i < N; ++i)
            win[(size_t) i] = std::sqrt (0.5f - 0.5f * std::cos (2.0f * juce::MathConstants<float>::pi * (float) i / (float) N));

        // map RNNoise's 32 bands (gain defined at each band edge, linear between) onto STFT bins
        const int nb = rnnoise_get_num_bands();
        edges.resize ((size_t) nb + 2);
        rnnoise_get_band_edges_hz (edges.data());
        numBands = nb;

        chans.resize ((size_t) numChannels);
        for (auto& c : chans)
        {
            c.st = rnnoise_create (nullptr);
            c.extra.clear(); for (int j = 1; j < stagger; ++j) c.extra.push_back (rnnoise_create (nullptr));
            c.in.assign (frame, 0.0f); c.out.assign (frame, 0.0f);
            c.dry.assign (studioLatency, 0.0f); c.tmpIn.assign (frame, 0.0f); c.tmpOut.assign (frame, 0.0f);
            c.bandG.assign ((size_t) nb, 1.0f);
            c.ring.fill (0.0f); c.ola.fill (0.0f); c.outQ.fill (0.0f);
            c.ges.fill (0.0f); c.gnf.fill (0.0f); c.ghold.fill (0.0f); c.gcap.fill (1.0f); c.g.fill (1.0f);
        }
        pos = dpos = 0; spos = 0; rpos = 0;
        return true;
    }

    bool isAvailable() const { return available; }
    static int latencyFor (Mode m) { return m == Mode::live ? liveLatency : studioLatency; }

    void reset()
    {
        for (auto& c : chans)
        {
            std::fill (c.in.begin(), c.in.end(), 0.0f); std::fill (c.out.begin(), c.out.end(), 0.0f);
            std::fill (c.dry.begin(), c.dry.end(), 0.0f);
            c.ring.fill (0.0f); c.ola.fill (0.0f); c.outQ.fill (0.0f);
        }
        pos = dpos = spos = rpos = 0;
    }

    // mix: 0 = untouched (but still delayed by the mode's latency), 1 = fully cleaned
    void process (juce::AudioBuffer<float>& buf, float mix, Mode mode)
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
                c.in[(size_t) pos] = x;
                if (mode == Mode::studio)
                {
                    const float dry = c.dry[(size_t) dpos];
                    c.dry[(size_t) dpos] = x;
                    d[i] = c.out[(size_t) pos] * mix + dry * (1.0f - mix);
                }
                else
                {
                    c.ring[(size_t) rpos] = x;
                    d[i] = c.outQ[(size_t) spos];
                }
            }
            if (++dpos == studioLatency) dpos = 0;
            rpos = (rpos + 1) & (N - 1);
            if (++spos == hop) { spos = 0; if (mode == Mode::live) for (int ch = 0; ch < nch; ++ch) stftHop (chans[(size_t) ch], mix); }
            if (++pos == frame)
            {
                pos = 0;
                for (int ch = 0; ch < nch; ++ch)
                {
                    auto& c = chans[(size_t) ch];
                    for (int k = 0; k < frame; ++k) c.tmpIn[(size_t) k] = c.in[(size_t) k] * 32768.0f;
                    vad = c.vad = rnnoise_process_frame (c.st, c.tmpOut.data(), c.tmpIn.data());
                    for (int k = 0; k < frame; ++k) c.out[(size_t) k] = c.tmpOut[(size_t) k] / 32768.0f;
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
    }

    float vad = 0.0f; // voice probability of the last frame

private:
    struct Chan
    {
        DenoiseState* st = nullptr;
        std::vector<DenoiseState*> extra;
        std::vector<float> in, out, dry, tmpIn, tmpOut, bandG;
        std::array<float, N> ring {}, outQ {};
        std::array<float, 2 * N> ola {};
        std::array<float, nBins> target {}, g {};
        std::array<float, 8> ges {}, gnf {}, ghold {}, gcap {};
        float vad = 0.0f;
    };

    // RNNoise band gains -> one target gain per STFT bin (averaged over the bin's width)
    void bandsToBins (Chan& c)
    {
        const float binHz = 48000.0f / (float) N;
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

        // tuned with Tests/CleanTest.cpp (speech + noise at 0-20 dB SNR)
        // tuned with Tests/CleanTest.cpp (speech + noise at 0-20 dB SNR); per 0.67 ms hop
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
        std::copy (c.ola.begin() + hop, c.ola.end(), c.ola.begin());
        std::fill (c.ola.end() - hop, c.ola.end(), 0.0f);
    }

    void release() { for (auto& c : chans) { if (c.st) rnnoise_destroy (c.st); for (auto* e : c.extra) rnnoise_destroy (e); } chans.clear(); }

    std::vector<Chan> chans;
    std::vector<float> edges;
    int numBands = 32;
    // bin groups for onset detection: ~0-560 Hz, -1.3k, -2.4k, -4k, -6.2k, -12k, -24k
    static constexpr int numGroups = 7;
    static constexpr int groupStart[numGroups + 1] = { 0, 2, 4, 7, 11, 17, 33, nBins };
    static constexpr std::array<int, nBins> binGroup = [] { std::array<int, nBins> a {}; int gi = 0;
        for (int k = 0; k < nBins; ++k) { while (k >= groupStart[gi + 1]) ++gi; a[(size_t) k] = gi; } return a; }();
    std::unique_ptr<juce::dsp::FFT> fft;
    std::array<float, N> win {};
    std::array<float, 2 * N> work {};
    std::array<float, 8> gOn {};
    int pos = 0, dpos = 0, spos = 0, rpos = 0;
    bool available = false;
};
