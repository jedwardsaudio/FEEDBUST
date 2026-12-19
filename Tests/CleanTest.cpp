// AI Clean test: spoken sentences + noise (fan/air, crowd rumble, 120 Hz hum) through
// Studio and Live modes. Reports delay, noise reduction, speech quality and how much
// of each word's start survives. Writes WAVs to listen to.
// usage: CleanTest outdir speech1.wav [speech2.wav ...]
#include "NeuralCleaner.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cstdio>
#include <random>
#include <cstdlib>

using Mode = NeuralCleaner::Mode;
static double fsT = 48000.0;

static void writeWav (const juce::File& f, const std::vector<float>& x)
{
    f.deleteFile();
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::AudioFormatWriter> w (fmt.createWriterFor (new juce::FileOutputStream (f), fsT, 1, 16, {}, 0));
    juce::AudioBuffer<float> b (1, (int) x.size());
    b.copyFrom (0, 0, x.data(), (int) x.size());
    w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

static int declared = 0;
static std::vector<float> run (const std::vector<float>& in, Mode m, float mix = 1.0f)
{
    NeuralCleaner nc; nc.prepare (fsT, 1); declared = nc.latencyFor (m);
    std::vector<float> out (in);
    for (size_t i = 0; i < out.size(); i += 128)
    {
        float* p = out.data() + i;
        juce::AudioBuffer<float> b (&p, 1, (int) std::min<size_t> (128, out.size() - i));
        nc.process (b, mix, m);
    }
    return out;
}

static int measureDelay (const std::vector<float>& ref, const std::vector<float>& out)
{
    int best = 0; double bc = -1e30;
    for (int lag = 0; lag < 4000; ++lag)
    {
        double s = 0; for (size_t i = 0; i + lag < out.size(); i += 2) s += (double) ref[i] * out[i + (size_t) lag];
        if (s > bc) { bc = s; best = lag; }
    }
    return best;
}

int main (int argc, char** argv)
{
    if (argc < 3) { std::printf ("usage: CleanTest outdir speech.wav...  (FB_RATE=44100 to test another rate)\n"); return 1; }
    if (auto* r = std::getenv ("FB_RATE")) fsT = std::atof (r);
    juce::File outDir (argv[1]); outDir.createDirectory();
    juce::AudioFormatManager fm; fm.registerBasicFormats();

    // load + resample speech to 48 kHz, 0.6 s gaps
    const size_t leadIn = (size_t) (2 * fsT);
    std::vector<float> clean (leadIn + (size_t) (0.6 * fsT), 0.0f);
    for (int a = 2; a < argc; ++a)
    {
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (juce::File (argv[a])));
        juce::AudioBuffer<float> b (1, (int) r->lengthInSamples); r->read (&b, 0, b.getNumSamples(), 0, true, false);
        const double ratio = r->sampleRate / fsT;
        std::vector<float> o ((size_t) (b.getNumSamples() / ratio));
        juce::LagrangeInterpolator li; li.process (ratio, b.getReadPointer (0), o.data(), (int) o.size());
        clean.insert (clean.end(), o.begin(), o.end());
        clean.insert (clean.end(), (size_t) (0.6 * fsT), 0.0f);
    }
    float pk = 0; for (float v : clean) pk = std::max (pk, std::abs (v));
    for (auto& v : clean) v *= 0.3f / pk;

    // noise: pink-ish air noise + slowly swelling low rumble + 120 Hz hum with harmonics
    std::mt19937 rng (3); std::normal_distribution<float> nd;
    std::vector<float> noise (clean.size());
    float b0 = 0, b1 = 0, b2 = 0, lp = 0;
    for (size_t i = 0; i < noise.size(); ++i)
    {
        const float w = nd (rng);
        b0 = 0.99765f * b0 + w * 0.099f; b1 = 0.963f * b1 + w * 0.2965f; b2 = 0.57f * b2 + w * 1.0527f;
        const float pink = (b0 + b1 + b2 + w * 0.1848f) * 0.05f;
        lp += 0.01f * (nd (rng) - lp);
        const double t = (double) i / fsT;
        const float swell = 0.6f + 0.4f * (float) std::sin (2 * M_PI * 0.3 * t);
        const float hum = 0.4f * (float) (std::sin (2 * M_PI * 120 * t) + 0.5 * std::sin (2 * M_PI * 240 * t) + 0.25 * std::sin (2 * M_PI * 360 * t));
        noise[i] = pink + 0.6f * lp * swell + 0.02f * hum;
    }
    double es = 0, en = 0; for (size_t i = 0; i < clean.size(); ++i) { es += clean[i] * clean[i]; en += noise[i] * noise[i]; }
    const double snrIn = std::getenv ("FB_SNR") ? std::atof (std::getenv ("FB_SNR")) : 5.0; const float k = (float) std::sqrt (es / en / std::pow (10.0, snrIn / 10.0));
    std::vector<float> in (clean.size());
    for (size_t i = 0; i < in.size(); ++i) { noise[i] *= k; in[i] = clean[i] + noise[i]; }

    // speech activity (from the clean track) and word onsets
    std::vector<char> active (clean.size(), 0);
    { float env = 0; for (size_t i = 0; i < clean.size(); ++i) { env = std::max (std::abs (clean[i]), env * 0.9995f); active[i] = env > 0.01f; } }
    std::vector<char> deep (clean.size(), 0);
    {
        const size_t W = (size_t) (0.25 * fsT); size_t lastA = 0; bool any = false;
        std::vector<size_t> nextA (clean.size(), SIZE_MAX); size_t nx = SIZE_MAX;
        for (size_t i = clean.size(); i-- > 0;) { if (active[i]) nx = i; nextA[i] = nx; }
        for (size_t i = 0; i < clean.size(); ++i)
        {
            if (active[i]) { lastA = i; any = true; }
            const bool farPrev = ! any || i - lastA > W, farNext = nextA[i] == SIZE_MAX || nextA[i] - i > W;
            deep[i] = ! active[i] && farPrev && farNext;
        }
    }
    std::vector<size_t> onsets; size_t lastActive = 0; bool was = false;
    for (size_t i = 0; i < clean.size(); ++i)
    {
        if (active[i] && ! was && i - lastActive > 0.12 * fsT) onsets.push_back (i);
        if (active[i]) lastActive = i;
        was = active[i];
    }

    writeWav (outDir.getChildFile ("1-input-noisy.wav"), in);
    writeWav (outDir.getChildFile ("0-clean.wav"), clean);
    std::printf ("Speech + noise at %.0f dB SNR, %.1f s, %zu word onsets, %.1f kHz\n\n", snrIn, clean.size() / fsT, onsets.size(), fsT / 1000);
    std::printf ("%-8s %8s %14s %16s %18s\n", "mode", "delay", "noise removed", "speech quality", "word starts kept");
    for (auto m : { Mode::studio, Mode::live })
    {
        auto out = run (in, m);
        const int d = measureDelay (clean, out);
        {   // the delay the plugin reports must be exact, or a part-wet Studio mix comb-filters
            const auto dryOnly = run (in, m, 0.0f); const int dd = measureDelay (in, dryOnly);
            std::printf ("  [%s: declared %d samples, wet measured %d, dry measured %d]\n", m == Mode::live ? "Live" : "Studio", declared, d, dd);
        }
        double nIn = 0, nOut = 0, sig = 0, err = 0, onC = 0, onO = 0, dIn = 0, dOut = 0;
        for (size_t i = leadIn; i + (size_t) d < out.size(); ++i)
        {
            const float o = out[i + (size_t) d];
            if (! active[i]) { nIn += in[i] * in[i]; nOut += o * o; }
            if (deep[i]) { dIn += in[i] * in[i]; dOut += o * o; }
            sig += clean[i] * clean[i]; err += (o - clean[i]) * (o - clean[i]);
        }
        for (auto s : onsets) for (size_t i = s; i < s + (size_t) (0.03 * fsT) && i + (size_t) d < out.size(); ++i)
        { onC += clean[i] * clean[i]; const float o = out[i + (size_t) d]; onO += o * o; }
        double sdrIn = 0; { double e2 = 0; for (size_t i = 0; i < in.size(); ++i) e2 += noise[i] * noise[i]; sdrIn = 10 * std::log10 (sig / e2); }
        std::printf ("%-8s %5.1f ms %11.1f dB %9.1f dB (+%.1f) %14.1f dB   [deep silence %.1f dB]\n", m == Mode::live ? "Live" : "Studio", d * 1000.0 / fsT,
                     10 * std::log10 (nIn / nOut), 10 * std::log10 (sig / err), 10 * std::log10 (sig / err) - sdrIn, 10 * std::log10 (onO / onC), 10 * std::log10 (dIn / dOut));
        writeWav (outDir.getChildFile (m == Mode::live ? "3-ai-clean-live.wav" : "2-ai-clean-studio.wav"), out);
    }
    std::printf ("\nnoise removed: level drop in the gaps between words. speech quality: clean-speech-to-error ratio (input %.1f dB).\n"
                 "word starts kept: output vs clean energy in each word's first 30 ms (0 dB = fully kept).\n", snrIn);
    return 0;
}
