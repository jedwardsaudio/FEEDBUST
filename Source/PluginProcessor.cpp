#include "PluginProcessor.h"
#include "PluginEditor.h"

juce::AudioProcessorValueTreeState::ParameterLayout FeedBustProcessor::layout()
{
    using namespace juce;
    auto pct = AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v * 100)) + "%"; });
    auto db = AudioParameterFloatAttributes().withStringFromValueFunction ([] (float v, int) { return String (v, 1) + " dB"; });
    return { std::make_unique<AudioParameterFloat> (ParameterID { "strength", 1 }, "Strength", NormalisableRange<float> (0, 1), 1.0f, pct),
             std::make_unique<AudioParameterBool>  (ParameterID { "ai", 1 }, "AI Clean", false),
             std::make_unique<AudioParameterFloat> (ParameterID { "clean", 1 }, "Clean", NormalisableRange<float> (0, 1), 1.0f, pct),
             std::make_unique<AudioParameterFloat> (ParameterID { "output", 1 }, "Output", NormalisableRange<float> (-24, 12, 0.1f), 0.0f, db),
             std::make_unique<AudioParameterBool>  (ParameterID { "bypass", 1 }, "Bypass", false),
             std::make_unique<AudioParameterBool>  (ParameterID { "studio", 1 }, "AI Studio mode", false,
                 AudioParameterBoolAttributes().withStringFromValueFunction ([] (bool b, int) { return b ? String ("Studio (30 ms)") : String ("Live (2.7 ms)"); })) };
}

FeedBustProcessor::FeedBustProcessor()
    : AudioProcessor (BusesProperties().withInput ("Input", juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "FeedBust", layout())
{
    pStrength = apvts.getRawParameterValue ("strength");
    pClean = apvts.getRawParameterValue ("clean");
    pOut = apvts.getRawParameterValue ("output");
    pAi = apvts.getRawParameterValue ("ai");
    pBypass = apvts.getRawParameterValue ("bypass");
    pStudio = apvts.getRawParameterValue ("studio");
}

bool FeedBustProcessor::isBusesLayoutSupported (const BusesLayout& l) const
{
    const auto out = l.getMainOutputChannelSet();
    if (out != juce::AudioChannelSet::mono() && out != juce::AudioChannelSet::stereo()) return false;
    return l.getMainInputChannelSet() == out;
}

void FeedBustProcessor::prepareToPlay (double sr, int)
{
    const int ch = juce::jmax (1, getTotalNumOutputChannels());
    suppressor.prepare (sr, ch);
    aiAvailable = cleaner.prepare (sr, ch);
    outGain.reset (sr, 0.03);
    outGain.setCurrentAndTargetValue (juce::Decibels::decibelsToGain (pOut->load()));
    aiWasOn = pAi->load() > 0.5f && aiAvailable;
    studioWas = pStudio->load() > 0.5f;
    setLatencySamples (currentLatency());
}

void FeedBustProcessor::processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals nd;
    for (int i = getTotalNumInputChannels(); i < getTotalNumOutputChannels(); ++i) buf.clear (i, 0, buf.getNumSamples());

    const bool bypass = pBypass->load() > 0.5f;
    suppressor.setStrength (pStrength->load());
    suppressor.process (buf, bypass);

    const bool aiOn = pAi->load() > 0.5f && aiAvailable, studio = pStudio->load() > 0.5f;
    if (aiOn != aiWasOn || studio != studioWas)
    {
        if (studio != studioWas) cleaner.reset();
        aiWasOn = aiOn; studioWas = studio;
        setLatencySamples (currentLatency());
    }
    if (aiOn) cleaner.process (buf, bypass ? 0.0f : pClean->load(), studio ? NeuralCleaner::Mode::studio : NeuralCleaner::Mode::live);

    outGain.setTargetValue (bypass ? 1.0f : juce::Decibels::decibelsToGain (pOut->load()));
    if (outGain.isSmoothing() || std::abs (outGain.getTargetValue() - 1.0f) > 1e-6f)
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            const float g = outGain.getNextValue();
            for (int ch = 0; ch < buf.getNumChannels(); ++ch) buf.getWritePointer (ch)[i] *= g;
        }
}

void FeedBustProcessor::getStateInformation (juce::MemoryBlock& mb)
{
    if (auto xml = apvts.copyState().createXml()) copyXmlToBinary (*xml, mb);
}
void FeedBustProcessor::setStateInformation (const void* d, int n)
{
    if (auto xml = getXmlFromBinary (d, n)) if (xml->hasTagName (apvts.state.getType())) apvts.replaceState (juce::ValueTree::fromXml (*xml));
}

juce::AudioProcessorEditor* FeedBustProcessor::createEditor() { return new FeedBustEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new FeedBustProcessor(); }
