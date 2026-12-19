#pragma once
#include "FeedbackSuppressor.h"
#include "FeedbackCanceller.h"

// The feedback-fighting part of the plugin, in signal order:
//   mic -> canceller (subtract predicted feedback) -> notches -> frequency shift -> [rest of plugin]
// and the final output goes back in via pushReference() so the canceller knows what the speakers play.
// Process in chunks from chunkSize() so the canceller's 64-sample blocks line up.
struct FeedbackChain
{
    FeedbackCanceller afc;
    FeedbackSuppressor notches;
    FrequencyShifter shifter;

    void prepare (double sr, int nch) { afc.prepare (sr, nch); notches.prepare (sr, nch); shifter.prepare (sr, nch); }

    int chunkSize (int remaining) const { return juce::jmin (remaining, afc.samplesToBoundary()); }

    void configure (float strength, bool cancel, bool shift, bool bypass)
    {
        notches.setStrength (strength);
        afc.setEnabled (cancel && ! bypass);
        shifter.setShiftHz (shift && ! bypass ? shiftHz : 0.0f);
    }

    void process (juce::AudioBuffer<float>& buf, int start, int n, bool bypass)
    {
        afc.cancel (buf, start, n);
        juce::AudioBuffer<float> sub (buf.getArrayOfWritePointers(), buf.getNumChannels(), start, n);
        notches.process (sub, bypass);
        shifter.process (buf, start, n);
    }

    void pushReference (const juce::AudioBuffer<float>& buf, int start, int n) { afc.pushReference (buf, start, n); }

    float shiftHz = 4.0f;
};
