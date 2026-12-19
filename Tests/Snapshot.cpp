// Feeds a feedback-like signal through the processor, then renders the editor to PNG.
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cstdlib>
int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI gui;
    FeedBustProcessor p;
    const double sr = std::getenv ("FB_RATE") ? std::atof (std::getenv ("FB_RATE")) : 48000.0;
    p.setPlayConfigDetails (2, 2, sr, 256);
    p.prepareToPlay (sr, 256);
    p.apvts.getParameter ("ai")->setValueNotifyingHost (1.0f);
    juce::AudioBuffer<float> b (2, 256); juce::MidiBuffer m; juce::Random r;
    double ph[3] {};
    const double fr[3] { 1187, 2640, 392 };
    for (int blk = 0; blk < 1200; ++blk)
    {
        for (int i = 0; i < 256; ++i)
        {
            float x = (r.nextFloat() - 0.5f) * 0.02f;
            for (int k = 0; k < 3; ++k) { ph[k] += fr[k] / sr; x += 0.2f * (float) std::sin (6.283185 * ph[k]); }
            b.setSample (0, i, x); b.setSample (1, i, x);
        }
        p.processBlock (b, m);
    }
    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
    ed->setSize (900, 560);
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300);
    auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
    juce::File out (argc > 1 ? argv[1] : "snapshot.png"); out.deleteFile();
    juce::FileOutputStream os (out); juce::PNGImageFormat().writeImageToStream (img, os);
    return 0;
}
