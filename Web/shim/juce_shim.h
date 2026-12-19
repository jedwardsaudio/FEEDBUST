#pragma once
// Minimal stand-ins for the JUCE pieces FeedBust's DSP headers use, so the exact
// same FeedbackSuppressor.h / NeuralCleaner.h compile to WebAssembly without JUCE.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

#define jassert(x) ((void) 0)

namespace juce
{
template <typename T> constexpr T jmin (T a, T b) { return b < a ? b : a; }
template <typename T> constexpr T jmax (T a, T b) { return a < b ? b : a; }
template <typename T> constexpr T jlimit (T lo, T hi, T v) { return v < lo ? lo : (hi < v ? hi : v); }
inline int roundToInt (double v) { return (int) std::lround (v); }
template <typename T> struct MathConstants { static constexpr T pi = (T) 3.141592653589793238, twoPi = (T) 6.283185307179586477; };

struct SpinLock
{
    struct ScopedLockType { explicit ScopedLockType (const SpinLock&) {} };
    struct ScopedTryLockType { explicit ScopedTryLockType (const SpinLock&) {} bool isLocked() const { return true; } };
};

template <typename T>
class AudioBuffer
{
public:
    AudioBuffer (T* const* data, int nch, int n) : AudioBuffer (data, nch, 0, n) {}
    AudioBuffer (T* const* data, int nch, int start, int n) : num (n)
    {
        for (int c = 0; c < nch && c < 8; ++c) ptrs[c] = data[c] + start;
        chans = std::min (nch, 8);
    }
    int getNumSamples() const { return num; }
    int getNumChannels() const { return chans; }
    T* getWritePointer (int c, int s = 0) { return ptrs[c] + s; }
    const T* getReadPointer (int c, int s = 0) const { return ptrs[c] + s; }
    T* const* getArrayOfWritePointers() { return ptrs; }
    T getSample (int c, int i) const { return ptrs[c][i]; }
    void setSample (int c, int i, T v) { ptrs[c][i] = v; }
private:
    T* ptrs[8] {};
    int chans = 0, num = 0;
};

namespace dsp
{
// Same conventions as juce::dsp::FFT's real-only transforms (data holds 2*size floats).
class FFT
{
public:
    explicit FFT (int order) : n (1 << order), buf ((size_t) n)
    {
        tw.resize ((size_t) n / 2);
        for (int k = 0; k < n / 2; ++k) tw[(size_t) k] = std::polar (1.0f, -2.0f * MathConstants<float>::pi * (float) k / (float) n);
    }
    // in: n reals; out: n/2+1 complex values interleaved (re, im)
    void performRealOnlyForwardTransform (float* d, bool = false)
    {
        for (int i = 0; i < n; ++i) buf[(size_t) i] = { d[i], 0.0f };
        run (false);
        for (int k = 0; k <= n / 2; ++k) { d[2 * k] = buf[(size_t) k].real(); d[2 * k + 1] = buf[(size_t) k].imag(); }
    }
    // in: n/2+1 complex values interleaved; out: n reals, scaled by 1/n
    void performRealOnlyInverseTransform (float* d)
    {
        for (int k = 0; k <= n / 2; ++k) buf[(size_t) k] = { d[2 * k], d[2 * k + 1] };
        for (int k = 1; k < n / 2; ++k) buf[(size_t) (n - k)] = std::conj (buf[(size_t) k]);
        run (true);
        for (int i = 0; i < n; ++i) d[i] = buf[(size_t) i].real() / (float) n;
    }
    // in: n reals; out: magnitudes of bins 0..n/2
    void performFrequencyOnlyForwardTransform (float* d, bool = false)
    {
        for (int i = 0; i < n; ++i) buf[(size_t) i] = { d[i], 0.0f };
        run (false);
        for (int k = 0; k <= n / 2; ++k) d[k] = std::abs (buf[(size_t) k]);
    }
private:
    void run (bool inverse)
    {
        for (int i = 1, j = 0; i < n; ++i)          // bit reversal
        {
            int bit = n >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap (buf[(size_t) i], buf[(size_t) j]);
        }
        for (int len = 2; len <= n; len <<= 1)
        {
            const int step = n / len;
            for (int i = 0; i < n; i += len)
                for (int k = 0; k < len / 2; ++k)
                {
                    auto w = tw[(size_t) (k * step)]; if (inverse) w = std::conj (w);
                    const auto u = buf[(size_t) (i + k)], v = buf[(size_t) (i + k + len / 2)] * w;
                    buf[(size_t) (i + k)] = u + v; buf[(size_t) (i + k + len / 2)] = u - v;
                }
        }
    }
    int n;
    std::vector<std::complex<float>> buf, tw;
};
} // namespace dsp
} // namespace juce
