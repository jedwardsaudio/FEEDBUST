#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <complex>
#include <vector>

// Adaptive feedback canceller (AFC).
// Learns the path from the plugin's output (what goes to the speakers) back into its
// input (the mic), predicts the feedback in the next block and subtracts it before it
// reaches anything else. Partitioned-block frequency-domain NLMS: block B = 64,
// P partitions -> models delays from B to B + P*B samples (1.3 ms to ~61 ms at 48 kHz).
// Zero added latency: the prediction for a block uses only output that is already gone.
// Run the plugin chain in chunks that end on block boundaries (samplesToBoundary()).
class FeedbackCanceller
{
public:
    static constexpr int B = 64, N = 2 * B, bins = B + 1, fftOrder = 7;
    static constexpr int order = 16, hist = 1024;   // prediction-error filter: 16-pole LPC + pitch predictor

    void prepare (double sampleRate, int numChannels)
    {
        fs = sampleRate;
        P = juce::jlimit (8, 64, (int) std::ceil (0.060 * fs / B));
        fft = std::make_unique<juce::dsp::FFT> (fftOrder);
        ch.assign ((size_t) juce::jmax (1, numChannels), {});
        for (auto& c : ch)
        {
            c.X.assign ((size_t) P, {}); c.W.assign ((size_t) P, {}); c.Xw.assign ((size_t) P, {});
        }
        reset();
    }

    void reset()
    {
        for (auto& c : ch)
        {
            for (auto& x : c.X) x.fill ({});
            for (auto& w : c.W) w.fill ({});
            for (auto& x : c.Xw) x.fill ({});
            c.uwPrev.fill (0); c.uwCur.fill (0); c.eHist.fill (0); c.uHist.fill (0);
            c.pw.fill (1e-6f); c.uPrev.fill (0); c.uPrev2.fill (0); c.uCur.fill (0);
            c.yhat.fill (0); c.err.fill (0); c.mic.fill (0); c.bad = 0; c.head = 0;
        }
        pos = 0; constrainIdx = 0; resets++;
    }

    int samplesToBoundary() const { return B - pos; }
    void setEnabled (bool e) { if (enabled && ! e) reset(); enabled = e; }
    void setStepSize (float m) { mu = m; }

    // subtract predicted feedback from the mic signal (in place). Chunk must not cross a block boundary.
    void cancel (juce::AudioBuffer<float>& buf, int start, int n)
    {
        if (! enabled) return;
        jassert (pos + n <= B);
        for (int c = 0; c < juce::jmin (buf.getNumChannels(), (int) ch.size()); ++c)
        {
            auto& s = ch[(size_t) c];
            float* d = buf.getWritePointer (c, start);
            for (int i = 0; i < n; ++i)
            {
                s.mic[(size_t) (pos + i)] = d[i];
                d[i] -= s.yhat[(size_t) (pos + i)];
                s.err[(size_t) (pos + i)] = d[i];
            }
        }
    }

    // give the final output of the same chunk (what goes to the speakers)
    void pushReference (const juce::AudioBuffer<float>& buf, int start, int n)
    {
        if (! enabled) return;
        for (int c = 0; c < juce::jmin (buf.getNumChannels(), (int) ch.size()); ++c)
        {
            const float* d = buf.getReadPointer (c, start);
            for (int i = 0; i < n; ++i) ch[(size_t) c].uCur[(size_t) (pos + i)] = d[i];
        }
        pos += n;
        if (pos == B) { pos = 0; for (auto& s : ch) blockDone (s); if (++constrainIdx >= P) constrainIdx = 0; }
    }

    std::atomic<int> resets { 0 };
    // how much the canceller is currently removing, in dB (mic energy / error energy)
    std::atomic<float> cancelDb { 0.0f };

private:
    using Spec = std::array<std::complex<float>, bins>;
    struct Chan
    {
        std::vector<Spec> X, W;          // reference spectra history (ring) and filter partitions
        std::vector<Spec> Xw;            // same, for the prewhitened reference (used only to learn)
        std::array<float, B> uwPrev {}, uwCur {};
        std::array<float, hist> eHist {}, uHist {};   // recent error (~ voice) and reference, newest last
        std::array<float, bins> pw {};
        std::array<float, B> uPrev {}, uPrev2 {}, uCur {}, yhat {}, err {}, mic {};
        int head = 0, bad = 0;
        float eMic = 0, eErr = 0;
    };

    void toSpec (const float* t, Spec& out)
    {
        std::copy (t, t + N, work.begin()); std::fill (work.begin() + N, work.end(), 0.0f);
        fft->performRealOnlyForwardTransform (work.data(), true);
        for (int k = 0; k < bins; ++k) out[(size_t) k] = { work[(size_t) (2 * k)], work[(size_t) (2 * k + 1)] };
    }
    void toTime (const Spec& in, float* t)
    {
        for (int k = 0; k < bins; ++k) { work[(size_t) (2 * k)] = in[(size_t) k].real(); work[(size_t) (2 * k + 1)] = in[(size_t) k].imag(); }
        std::fill (work.begin() + 2 * bins, work.end(), 0.0f);
        fft->performRealOnlyInverseTransform (work.data());
        std::copy (work.begin(), work.begin() + N, t);
    }

    void blockDone (Chan& s)
    {
        // 1) adapt using this block's error against the reference that predicted it
        float eM = 0, eE = 0;
        for (int i = 0; i < B; ++i) { eM += s.mic[(size_t) i] * s.mic[(size_t) i]; eE += s.err[(size_t) i] * s.err[(size_t) i]; }
        s.eMic = 0.97f * s.eMic + 0.03f * eM; s.eErr = 0.97f * s.eErr + 0.03f * eE;
        cancelDb = 10.0f * std::log10 ((s.eMic + 1e-9f) / (s.eErr + 1e-9f));

        std::array<float, N> tmp {};
        // --- prediction-error method: learn from whitened signals so the voice's own
        //     predictability (formants, pitch) isn't mistaken for the room ---
        std::copy (s.eHist.begin() + B, s.eHist.end(), s.eHist.begin());
        std::copy (s.err.begin(), s.err.end(), s.eHist.end() - B);
        std::copy (s.uHist.begin() + B, s.uHist.end(), s.uHist.begin());
        std::copy (s.uCur.begin(), s.uCur.end(), s.uHist.end() - B);
        estimateWhitener (s);
        std::array<float, B> ew {};
        whiten (s.eHist, ew);
        whiten (s.uHist, s.uwCur);
        std::copy (ew.begin(), ew.end(), tmp.begin() + B);
        Spec E; toSpec (tmp.data(), E);
        float refE = 0; for (auto v : s.pw) refE += v;
        if (refE > 1e-4f)
            for (int p = 0; p < P; ++p)
            {
                const auto& Xp = s.Xw[(size_t) ((s.head - p + P) % P)];
                auto& Wp = s.W[(size_t) p];
                for (int k = 0; k < bins; ++k)
                    Wp[(size_t) k] = Wp[(size_t) k] * leak + mu * std::conj (Xp[(size_t) k]) * E[(size_t) k] / (s.pw[(size_t) k] * (float) P + 1e-6f);
            }
        // gradient constraint, one partition per block: keep the filter causal/linear
        {
            auto& Wc = s.W[(size_t) constrainIdx];
            toTime (Wc, tmp.data());
            std::fill (tmp.begin() + B, tmp.end(), 0.0f);
            toSpec (tmp.data(), Wc);
        }
        // divergence guard: if cancelling makes things louder for a while, start over
        s.bad = (s.eErr > 2.0f * s.eMic && s.eMic > 1e-6f) ? s.bad + 1 : 0;
        if (s.bad > 150) { for (auto& w : s.W) w.fill ({}); s.bad = 0; s.eErr = s.eMic; resets++; }

        // 2) shift reference history: newest X = FFT([u_{k-1}, u_k]) of the block just finished
        s.uPrev2 = s.uPrev; s.uPrev = s.uCur;
        std::copy (s.uPrev2.begin(), s.uPrev2.end(), tmp.begin());
        std::copy (s.uPrev.begin(), s.uPrev.end(), tmp.begin() + B);
        s.head = (s.head + 1) % P;
        auto& Xn = s.X[(size_t) s.head];
        toSpec (tmp.data(), Xn);
        std::copy (s.uwPrev.begin(), s.uwPrev.end(), tmp.begin());
        std::copy (s.uwCur.begin(), s.uwCur.end(), tmp.begin() + B);
        s.uwPrev = s.uwCur;
        auto& Xwn = s.Xw[(size_t) s.head];
        toSpec (tmp.data(), Xwn);
        for (int k = 0; k < bins; ++k) s.pw[(size_t) k] = 0.9f * s.pw[(size_t) k] + 0.1f * std::norm (Xwn[(size_t) k]);

        // 3) predict the feedback for the next block from references already sent
        Spec Y {};
        for (int p = 0; p < P; ++p)
        {
            const auto& Xp = s.X[(size_t) ((s.head - p + P) % P)];
            const auto& Wp = s.W[(size_t) p];
            for (int k = 0; k < bins; ++k) Y[(size_t) k] += Wp[(size_t) k] * Xp[(size_t) k];
        }
        toTime (Y, tmp.data());
        std::copy (tmp.begin() + B, tmp.end(), s.yhat.begin());
    }

    // LPC (Levinson-Durbin) + one-tap pitch predictor estimated on the recent error (~ the voice)
    void estimateWhitener (Chan& s)
    {
        const int W = 960; // 20 ms analysis
        const float* x = s.eHist.data() + hist - W;
        std::array<double, order + 1> r {};
        for (int lag = 0; lag <= order; ++lag)
        {
            double acc = 0;
            for (int i = lag; i < W; ++i)
            {
                const double w1 = 0.5 - 0.5 * std::cos (2 * juce::MathConstants<double>::pi * i / (W - 1));
                const double w2 = 0.5 - 0.5 * std::cos (2 * juce::MathConstants<double>::pi * (i - lag) / (W - 1));
                acc += x[i] * w1 * x[i - lag] * w2;
            }
            r[(size_t) lag] = acc;
        }
        if (r[0] < 1e-9) { lpc.fill (0); ltpGain = 0; return; }
        r[0] *= 1.0001; // white-noise correction for stability
        std::array<double, order + 1> a {}, tmpA {};
        a[0] = 1; double err = r[0];
        for (int i = 1; i <= order; ++i)
        {
            double acc = r[(size_t) i];
            for (int j = 1; j < i; ++j) acc += a[(size_t) j] * r[(size_t) (i - j)];
            const double k = -acc / err;
            tmpA = a;
            for (int j = 1; j < i; ++j) a[(size_t) j] = tmpA[(size_t) j] + k * tmpA[(size_t) (i - j)];
            a[(size_t) i] = k;
            err *= (1 - k * k);
            if (err <= 0) break;
        }
        for (int i = 0; i <= order; ++i) lpc[(size_t) i] = (float) a[(size_t) i] * (float) std::pow (0.98, i); // slight bandwidth expansion
        // pitch: best lag 2.5-15 ms in the LPC residual
        std::array<float, hist> res {};
        for (int i = order; i < hist; ++i) { float v = 0; for (int j = 0; j <= order; ++j) v += lpc[(size_t) j] * s.eHist[(size_t) (i - j)]; res[(size_t) i] = v; }
        const int lo = (int) (0.0025 * fs), hi = juce::jmin (hist - W - 1, (int) (0.015 * fs));
        double best = 0; int bestLag = 0; double bestG = 0;
        for (int L = lo; L <= hi; ++L)
        {
            double c = 0, e = 0;
            for (int i = hist - W; i < hist; ++i) { c += res[(size_t) i] * res[(size_t) (i - L)]; e += res[(size_t) (i - L)] * res[(size_t) (i - L)]; }
            if (e > 0 && c > 0 && c * c / e > best) { best = c * c / e; bestLag = L; bestG = c / e; }
        }
        ltpLag = bestLag; ltpGain = (float) juce::jlimit (0.0, 0.95, bestG);
    }
    // apply 1 - pitch predictor after the LPC inverse filter to the newest block of h (newest last)
    void whiten (const std::array<float, hist>& h, std::array<float, B>& out)
    {
        auto lpcRes = [&] (int i) { float v = 0; for (int j = 0; j <= order; ++j) v += lpc[(size_t) j] * h[(size_t) (i - j)]; return v; };
        for (int n = 0; n < B; ++n)
        {
            const int i = hist - B + n;
            float v = lpcRes (i);
            if (ltpLag > 0) v -= ltpGain * lpcRes (i - ltpLag);
            out[(size_t) n] = v;
        }
    }
    std::array<float, order + 1> lpc {};
    int ltpLag = 0; float ltpGain = 0;

    double fs = 48000.0;
    int P = 45, pos = 0, constrainIdx = 0;
    float mu = 0.02f, leak = 0.99995f;
    bool enabled = true;
    std::unique_ptr<juce::dsp::FFT> fft;
    std::array<float, 2 * N> work {};
    std::vector<Chan> ch;
};

// Small frequency shift (single-sideband, zero latency). Breaks the loop's
// self-reinforcement and decorrelates the speaker signal from the voice so the
// canceller learns the room instead of the voice. 90-degree split from two
// 4-stage allpass chains (Niemitalo), within 0.7 degrees from 50 Hz to 15 kHz.
class FrequencyShifter
{
public:
    void prepare (double sampleRate, int numChannels) { fs = sampleRate; st.assign ((size_t) juce::jmax (1, numChannels), {}); ph = 0; }
    void setShiftHz (float hz) { shift = hz; }

    void process (juce::AudioBuffer<float>& buf, int start, int n)
    {
        if (shift == 0.0f) return;
        const double inc = 2.0 * juce::MathConstants<double>::pi * shift / fs;
        const int nch = juce::jmin (buf.getNumChannels(), (int) st.size());
        for (int i = 0; i < n; ++i)
        {
            const float c = (float) std::cos (ph), s = (float) std::sin (ph);
            for (int k = 0; k < nch; ++k)
            {
                auto& t = st[(size_t) k];
                float* d = buf.getWritePointer (k, start);
                float a = d[i], b = d[i];
                for (int j = 0; j < 4; ++j) { a = t.a[j].run (a, ca[j]); b = t.b[j].run (b, cb[j]); }
                const float I = t.d1; t.d1 = a;   // path A carries one extra sample of delay
                d[i] = I * c - b * s;
            }
            ph += inc; if (ph > juce::MathConstants<double>::twoPi) ph -= juce::MathConstants<double>::twoPi;
        }
    }

private:
    struct AP { float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        float run (float x, float a2) { const float y = a2 * (x + y2) - x2; x2 = x1; x1 = x; y2 = y1; y1 = y; return y; } };
    struct St { AP a[4], b[4]; float d1 = 0; };
    static constexpr float ca[4] = { 0.6923878f * 0.6923878f, 0.9360654322959f * 0.9360654322959f, 0.9882295226860f * 0.9882295226860f, 0.9987488452737f * 0.9987488452737f };
    static constexpr float cb[4] = { 0.4021921162426f * 0.4021921162426f, 0.8561710882420f * 0.8561710882420f, 0.9722909545651f * 0.9722909545651f, 0.9952884791278f * 0.9952884791278f };
    std::vector<St> st;
    double fs = 48000, ph = 0;
    float shift = 0;
};
