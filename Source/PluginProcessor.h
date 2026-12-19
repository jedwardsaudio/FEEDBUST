#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include "FeedbackSuppressor.h"
#include "NeuralCleaner.h"

class FeedBustProcessor : public juce::AudioProcessor
{
public:
    FeedBustProcessor();
    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "FeedBust"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    juce::AudioProcessorValueTreeState apvts;
    FeedbackSuppressor suppressor;
    NeuralCleaner cleaner;
    std::atomic<bool> aiAvailable { true };

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout layout();
    std::atomic<float>* pStrength, * pClean, * pOut, * pAi, * pBypass, * pStudio;
    juce::SmoothedValue<float> outGain;
    bool aiWasOn = false, studioWas = false;
    int currentLatency() const { return aiWasOn ? NeuralCleaner::latencyFor (studioWas ? NeuralCleaner::Mode::studio : NeuralCleaner::Mode::live) : 0; }
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FeedBustProcessor)
};
