#include "PluginEditor.h"
using namespace juce;

namespace fb
{
void BoobKnob::paint (Graphics& g)
{
    const auto b = getLocalBounds().toFloat().reduced (4);
    const float cellW = b.getWidth() / (float) count;
    const float r = jmin (cellW, b.getHeight()) * 0.40f;
    const double v = valueToProportionOfLength (getValue());
    const auto rp = getRotaryParameters();
    const float a = rp.startAngleRadians + (float) v * (rp.endAngleRadians - rp.startAngleRadians);
    for (int i = 0; i < count; ++i)
        drawOne (g, { b.getX() + cellW * ((float) i + 0.5f), b.getCentreY() - r * 0.02f }, r, a);
    if (count == 2) // cleavage
    {
        Path p; const float cx = b.getCentreX(), cy = b.getCentreY();
        p.startNewSubPath (cx, cy - r * 0.3f); p.quadraticTo (cx - r * 0.08f, cy + r * 0.25f, cx, cy + r * 0.7f);
        g.setColour (Colour (0x80b97a63)); g.strokePath (p, PathStrokeType (2.0f));
    }
    if (hasKeyboardFocus (true))
    {
        g.setColour (Colours::white.withAlpha (0.8f));
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.5f), 14.0f, 2.0f);
    }
}

void BoobKnob::drawOne (Graphics& g, Point<float> c, float r, float angle)
{
    const auto rp = getRotaryParameters();
    const float tr = r * 1.17f;
    Path track; track.addCentredArc (c.x, c.y, tr, tr, 0, rp.startAngleRadians, rp.endAngleRadians, true);
    g.setColour (Colours::white.withAlpha (0.13f)); g.strokePath (track, PathStrokeType (r * 0.09f, PathStrokeType::curved, PathStrokeType::rounded));
    if (angle > rp.startAngleRadians + 0.01f)
    {
        Path arc; arc.addCentredArc (c.x, c.y, tr, tr, 0, rp.startAngleRadians, angle, true);
        g.setColour (pink); g.strokePath (arc, PathStrokeType (r * 0.09f, PathStrokeType::curved, PathStrokeType::rounded));
    }
    // shadow
    g.setColour (Colours::black.withAlpha (0.3f));
    g.fillEllipse (c.x - r * 0.85f, c.y + r * 0.92f, r * 1.7f, r * 0.24f);
    // skin
    ColourGradient sk (Colour (0xffffe2cf), c.x - r * 0.35f, c.y - r * 0.45f, Colour (0xffd89a7c), c.x + r * 0.6f, c.y + r * 0.9f, true);
    sk.addColour (0.55, Colour (0xfff4c3a6));
    g.setGradientFill (sk); g.fillEllipse (c.x - r, c.y - r, 2 * r, 2 * r);
    g.setColour (Colour (0xffc98b72)); g.drawEllipse (c.x - r, c.y - r, 2 * r, 2 * r, jmax (1.0f, r * 0.03f));
    // underside crease
    Path u; u.startNewSubPath (c.x - r * 0.75f, c.y + r * 0.55f); u.quadraticTo (c.x, c.y + r * 1.05f, c.x + r * 0.75f, c.y + r * 0.55f);
    g.setColour (Colour (0x73b97a63)); g.strokePath (u, PathStrokeType (r * 0.05f));
    // highlight
    g.setColour (Colours::white.withAlpha (0.35f));
    g.fillEllipse (c.x - r * 0.62f, c.y - r * 0.62f, r * 0.55f, r * 0.33f);
    // areola + nipple = pointer
    const Point<float> n (c.x + r * 0.575f * std::sin (angle), c.y - r * 0.575f * std::cos (angle));
    const float ar = r * 0.25f;
    g.setColour (Colour (0xffd9807f)); g.fillEllipse (n.x - ar, n.y - ar, 2 * ar, 2 * ar);
    g.setColour (Colour (0x99b9636a)); g.drawEllipse (n.x - ar, n.y - ar, 2 * ar, 2 * ar, 1.0f);
    const float nr = r * 0.1f;
    g.setColour (Colour (0xffb2505a)); g.fillEllipse (n.x - nr, n.y - nr, 2 * nr, 2 * nr);
    g.setColour (Colours::white.withAlpha (0.6f)); g.fillEllipse (n.x - nr * 0.7f, n.y - nr * 0.7f, nr * 0.6f, nr * 0.6f);
}

bool BoobKnob::keyPressed (const KeyPress& k)
{
    const double step = (getMaximum() - getMinimum()) * 0.02;
    if (k == KeyPress::upKey || k == KeyPress::rightKey) { setValue (getValue() + step); return true; }
    if (k == KeyPress::downKey || k == KeyPress::leftKey) { setValue (getValue() - step); return true; }
    return Slider::keyPressed (k);
}

static float xFor (float f, float w) { return w * std::log (f / 40.0f) / std::log (20000.0f / 40.0f); }

void SpectrumView::timerCallback()
{
    {
        const SpinLock::ScopedLockType l (sup.uiLock);
        mag = sup.uiMag; nf = sup.uiFreq; ng = sup.uiGain;
    }
    for (size_t i = 0; i < mag.size(); ++i) smooth[i] = jmax (mag[i], smooth[i] - 1.5f);
    repaint();
}

void SpectrumView::paint (Graphics& g)
{
    const auto b = getLocalBounds().toFloat();
    g.setColour (Colour (0xff12070d)); g.fillRoundedRectangle (b, 12.0f);
    g.saveState(); g.reduceClipRegion (getLocalBounds());
    const float w = b.getWidth(), h = b.getHeight();
    g.setFont (FontOptions (12.0f));
    for (float f : { 100.f, 200.f, 500.f, 1000.f, 2000.f, 5000.f, 10000.f })
    {
        const float x = xFor (f, w);
        g.setColour (Colours::white.withAlpha (0.07f)); g.drawVerticalLine ((int) x, 0, h);
        g.setColour (Colours::white.withAlpha (0.35f));
        g.drawText (f >= 1000 ? String (f / 1000, 0) + "k" : String ((int) f), (int) x + 3, (int) h - 18, 40, 16, Justification::left);
    }
    const double fs = sup.getSampleRate();
    Path p; p.startNewSubPath (0, h);
    for (float x = 0; x <= w; x += 2)
    {
        const float f = 40.0f * std::pow (500.0f, x / w);
        const int i = jlimit (0, (int) smooth.size() - 1, roundToInt (f * FeedbackSuppressor::fftSize / fs));
        p.lineTo (x, jlimit (0.0f, h, h - (smooth[(size_t) i] + 100.0f) / 100.0f * h));
    }
    p.lineTo (w, h); p.closeSubPath();
    g.setGradientFill (ColourGradient (pink.withAlpha (0.8f), 0, 0, pink.withAlpha (0.06f), 0, h, false));
    g.fillPath (p);
    for (size_t k = 0; k < nf.size(); ++k)
    {
        if (ng[k] > -0.5f) continue;
        const float x = xFor (nf[k], w), y = (-ng[k] / 36.0f) * h * 0.6f;
        g.setColour (Colour (0xffffe2cf));
        g.drawLine (x, 0, x, y, 2.0f); g.fillEllipse (x - 4, y - 4, 8, 8);
        g.drawText (String (roundToInt (nf[k])) + " Hz", (int) jmin (x + 6, w - 64), (int) y - 8, 64, 16, Justification::left);
    }
    g.restoreState();
}
} // namespace fb

FeedBustEditor::FeedBustEditor (FeedBustProcessor& p) : AudioProcessorEditor (p), proc (p), spectrum (p.suppressor)
{
    addAndMakeVisible (spectrum);
    for (auto* k : { &strength, &clean, &output }) addAndMakeVisible (k);
    aStrength = std::make_unique<SA> (p.apvts, "strength", strength);
    aClean = std::make_unique<SA> (p.apvts, "clean", clean);
    aOut = std::make_unique<SA> (p.apvts, "output", output);
    strength.setDoubleClickReturnValue (true, 1.0); clean.setDoubleClickReturnValue (true, 1.0); output.setDoubleClickReturnValue (true, 0.0);
    for (auto* b : { &aiBtn, &modeBtn, &bypassBtn, &clearBtn })
    {
        addAndMakeVisible (b);
        b->setColour (TextButton::buttonColourId, Colours::white.withAlpha (0.07f));
        b->setColour (TextButton::buttonOnColourId, fb::pink);
        b->setColour (TextButton::textColourOffId, fb::ink);
        b->setColour (TextButton::textColourOnId, Colours::white);
    }
    aiBtn.setClickingTogglesState (true); bypassBtn.setClickingTogglesState (true); modeBtn.setClickingTogglesState (true);
    modeBtn.setTooltip ("Live: 2.7 ms delay, for wedges and in-ears. Studio: 30 ms, strongest cleaning.");
    aAi = std::make_unique<BA> (p.apvts, "ai", aiBtn);
    aBypass = std::make_unique<BA> (p.apvts, "bypass", bypassBtn);
    aStudio = std::make_unique<BA> (p.apvts, "studio", modeBtn);
    modeBtn.setColour (TextButton::buttonOnColourId, Colour (0xff8a4bd6));
    clearBtn.onClick = [this] { proc.suppressor.requestClear(); };
    for (auto* l : { &status, &howl })
    {
        addAndMakeVisible (l); l->setInterceptsMouseClicks (false, false);
        l->setFont (FontOptions (14.0f, Font::bold));
    }
    status.setColour (Label::textColourId, fb::soft);
    howl.setJustificationType (Justification::centred);
    setResizable (true, true);
    setResizeLimits (560, 380, 1800, 1200);
    setSize (780, 500);
    startTimerHz (10);
}
FeedBustEditor::~FeedBustEditor() = default;

void FeedBustEditor::timerCallback()
{
    const auto& s = proc.suppressor;
    int active = 0;
    { const SpinLock::ScopedLockType l (s.uiLock); for (float g : s.uiGain) active += g < -0.5f; }
    String t = String (active) + (active == 1 ? " notch" : " notches") + String (CharPointer_UTF8 (" active  \xc2\xb7  ")) + String (s.caught.load()) + " rings caught";
    const bool studio = modeBtn.getToggleState();
    const auto& nc = proc.cleaner;
    auto ms = [&] (NeuralCleaner::Mode m) { return String (1000.0 * nc.latencyFor (m) / nc.getSampleRate(), 1) + " ms"; };
    modeBtn.setButtonText (studio ? "Studio " + ms (NeuralCleaner::Mode::studio) : "Live " + ms (NeuralCleaner::Mode::live));
    modeBtn.setEnabled (aiBtn.getToggleState());
    if (aiBtn.getToggleState())
        t << String (CharPointer_UTF8 ("  \xc2\xb7  AI clean "))
          << (proc.aiAvailable ? "+" + ms (studio ? NeuralCleaner::Mode::studio : NeuralCleaner::Mode::live) : String ("needs 16-192 kHz"));
    status.setText (t, dontSendNotification);
    const bool ring = s.ringing.load();
    howl.setText (ring ? "Ringing!" : "No feedback", dontSendNotification);
    howl.setColour (Label::backgroundColourId, ring ? Colour (0xffff3b3b) : Colours::white.withAlpha (0.08f));
    howl.setColour (Label::textColourId, ring ? Colours::white : fb::dim);
}

void FeedBustEditor::paint (Graphics& g)
{
    g.setGradientFill (ColourGradient (Colour (0xff3a1a2c), 0, 0, Colour (0xff1e0c16), 0, (float) getHeight(), false));
    g.fillAll();
    g.setFont (FontOptions (24.0f, Font::bold));
    g.setColour (fb::ink); g.drawText ("Feed", 16, 12, 60, 30, Justification::left);
    g.setColour (fb::pink); g.drawText ("Bust", 70, 12, 60, 30, Justification::left);
    const char* names[] = { "Clean", "Strength", "Output" };
    const char* ids[] = { "clean", "strength", "output" };
    for (int i = 0; i < 3; ++i)
    {
        const auto r = labelArea[i];
        g.setFont (FontOptions (16.0f, Font::bold)); g.setColour (fb::ink);
        g.drawText (names[i], r.withHeight (20), Justification::centred);
        g.setFont (FontOptions (14.0f, Font::bold)); g.setColour (fb::soft);
        g.drawText (proc.apvts.getParameter (ids[i])->getCurrentValueAsText(), r.withTrimmedTop (20).withHeight (18), Justification::centred);
    }
}

void FeedBustEditor::resized()
{
    auto r = getLocalBounds().reduced (14);
    auto top = r.removeFromTop (40);
    top.removeFromLeft (130);
    clearBtn.setBounds (top.removeFromRight (130).reduced (3));
    bypassBtn.setBounds (top.removeFromRight (90).reduced (3));
    modeBtn.setBounds (top.removeFromRight (120).reduced (3));
    aiBtn.setBounds (top.removeFromRight (100).reduced (3));
    r.removeFromTop (6);
    auto spec = r.removeFromTop ((int) (r.getHeight() * 0.42f));
    spectrum.setBounds (spec);
    status.setBounds (spec.getX() + 10, spec.getY() + 6, spec.getWidth() - 140, 20);
    howl.setBounds (spec.getRight() - 120, spec.getY() + 6, 110, 22);
    r.removeFromTop (10);
    auto labels = r.removeFromBottom (40);
    const int w = r.getWidth();
    auto left = r.removeFromLeft (w / 4), right = r.removeFromRight (w / 4);
    clean.setBounds (left); strength.setBounds (r); output.setBounds (right);
    labelArea[0] = labels.removeFromLeft (w / 4); labelArea[2] = labels.removeFromRight (w / 4); labelArea[1] = labels;
    for (auto* k : { &strength, &clean, &output }) k->onValueChange = [this] { repaint (labelArea[0].getUnion (labelArea[2]).getUnion (labelArea[1])); };
}
