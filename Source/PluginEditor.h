#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "PluginProcessor.h"

namespace fb
{
const juce::Colour pink { 0xffff4f8b }, soft { 0xffffb3c7 }, ink { 0xffffe9ee }, dim { 0xffc99aac };

// A rotary knob drawn as one (or a pair of) cartoon breast(s); the nipple is the pointer.
class BoobKnob : public juce::Slider
{
public:
    explicit BoobKnob (int countIn) : count (countIn)
    {
        setSliderStyle (RotaryHorizontalVerticalDrag);
        setTextBoxStyle (NoTextBox, true, 0, 0);
        setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
        setMouseDragSensitivity (220);
        setVelocityBasedMode (false);
        setWantsKeyboardFocus (true);
    }
    void paint (juce::Graphics&) override;
    bool keyPressed (const juce::KeyPress&) override;
private:
    int count;
    void drawOne (juce::Graphics&, juce::Point<float> c, float r, float angle);
};

class SpectrumView : public juce::Component, private juce::Timer
{
public:
    explicit SpectrumView (FeedbackSuppressor& s) : sup (s) { smooth.fill (-120.0f); startTimerHz (30); }
    void paint (juce::Graphics&) override;
private:
    void timerCallback() override;
    FeedbackSuppressor& sup;
    std::array<float, FeedbackSuppressor::numBins> mag {};
    std::array<float, FeedbackSuppressor::numNotches> nf {}, ng {};
    std::array<float, FeedbackSuppressor::numBins> smooth {};
};
} // namespace fb

class FeedBustEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit FeedBustEditor (FeedBustProcessor&);
    ~FeedBustEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
private:
    void timerCallback() override;
    FeedBustProcessor& proc;
    fb::SpectrumView spectrum;
    fb::BoobKnob strength { 2 }, clean { 1 }, output { 1 };
    juce::TextButton aiBtn { "AI Clean" }, modeBtn { "Live" }, bypassBtn { "Bypass" }, clearBtn { "Clear notches" };
    juce::Label status, howl;
    using SA = juce::AudioProcessorValueTreeState::SliderAttachment;
    using BA = juce::AudioProcessorValueTreeState::ButtonAttachment;
    std::unique_ptr<SA> aStrength, aClean, aOut;
    std::unique_ptr<BA> aAi, aBypass, aStudio;
    juce::Rectangle<int> labelArea[3];
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FeedBustEditor)
};
