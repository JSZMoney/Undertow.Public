#include "Strips.h"

namespace ui
{
juce::String utf8 (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

juce::String dbText (double db, bool showPlus)
{
    if (db <= Mixer::minDb)
        return "-inf";
    const juce::String v (db, 1);
    return (showPlus && db > 0.05) ? "+" + v : v;
}

namespace
{
juce::FontOptions font (float size, bool bold = false)
{
    return juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain);
}

float meterPos (float linear)
{
    if (linear <= 0.0f)
        return 0.0f;
    const float db = juce::Decibels::gainToDecibels (linear, -100.0f);
    return juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 66.0f); // -60 .. +6 dB
}

void setupKnobSlider (juce::Slider& s)
{
    s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    s.setPopupDisplayEnabled (true, true, nullptr);
    s.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
}

void setupDbSlider (juce::Slider& s, double maxDb, double midDb)
{
    s.setRange (Mixer::minDb, maxDb, 0.1);
    s.setSkewFactorFromMidPoint (midDb);
    s.textFromValueFunction = [] (double v) { return dbText (v) + (v > Mixer::minDb ? " dB" : ""); };
    s.valueFromTextFunction = [] (const juce::String& t) {
        return t.trim().startsWithIgnoreCase ("-inf") ? (double) Mixer::minDb : t.getDoubleValue();
    };
}
} // namespace

//==============================================================================
ConsoleLook::ConsoleLook()
{
    setColourScheme (juce::LookAndFeel_V4::getMidnightColourScheme());
    setColour (juce::ResizableWindow::backgroundColourId, colours::background);
    setColour (juce::ComboBox::backgroundColourId, colours::slot);
    setColour (juce::ComboBox::outlineColourId, colours::stripEdge);
    setColour (juce::ComboBox::textColourId, colours::text);
    setColour (juce::TextButton::buttonColourId, colours::slot);
    setColour (juce::TextButton::buttonOnColourId, colours::accent);
    setColour (juce::TextButton::textColourOffId, colours::text);
    setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    setColour (juce::Label::textColourId, colours::text);
    setColour (juce::Slider::thumbColourId, colours::accent);
    setColour (juce::Slider::rotarySliderFillColourId, colours::accent);
    setColour (juce::Slider::trackColourId, colours::accent.darker (0.5f));
    setColour (juce::PopupMenu::backgroundColourId, colours::strip);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, colours::accent.darker (0.4f));
    setColour (juce::TooltipWindow::backgroundColourId, colours::strip.brighter (0.1f));
    setColour (juce::BubbleComponent::backgroundColourId, colours::strip.brighter (0.15f));
    setColour (juce::BubbleComponent::outlineColourId, colours::stripEdge);
    setColour (juce::ScrollBar::thumbColourId, colours::stripEdge.brighter (0.2f));
}

void ConsoleLook::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float start, float end,
                                    juce::Slider& s)
{
    const auto bounds = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (2.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float angle = start + pos * (end - start);
    const bool bipolar = (bool) s.getProperties().getWithDefault ("bipolar", false);

    // Track and value arcs
    const float arcR = radius - 2.0f;
    juce::Path track;
    track.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, start, end, true);
    g.setColour (colours::stripEdge);
    g.strokePath (track, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    const float from = bipolar ? (start + end) * 0.5f : start;
    if (std::abs (angle - from) > 0.01f)
    {
        juce::Path value;
        value.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, juce::jmin (from, angle), juce::jmax (from, angle), true);
        g.setColour (s.isEnabled() ? colours::accent : colours::dim);
        g.strokePath (value, juce::PathStrokeType (3.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Cap
    const float capR = arcR - 5.0f;
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3a434b), centre.x, centre.y - capR,
                                             juce::Colour (0xff20262b), centre.x, centre.y + capR, false));
    g.fillEllipse (centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f);
    g.setColour (juce::Colours::black.withAlpha (0.5f));
    g.drawEllipse (centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f, 1.0f);

    juce::Path pointer;
    pointer.addRoundedRectangle (-1.25f, -capR + 2.0f, 2.5f, capR * 0.55f, 1.0f);
    g.setColour (colours::text);
    g.fillPath (pointer, juce::AffineTransform::rotation (angle).translated (centre));
}

void ConsoleLook::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos,
                                    float maxPos, juce::Slider::SliderStyle style, juce::Slider& s)
{
    if (style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, style, s);
        return;
    }

    const float cx = (float) x + (float) w * 0.5f;
    const float top = (float) y + 6.0f, bottom = (float) (y + h) - 6.0f;

    // Groove and scale marks
    g.setColour (juce::Colours::black.withAlpha (0.6f));
    g.fillRoundedRectangle (cx - 2.5f, top, 5.0f, bottom - top, 2.5f);

    g.setColour (colours::dim.withAlpha (0.5f));
    for (double db : { 12.0, 6.0, 0.0, -6.0, -12.0, -24.0, -48.0 })
    {
        const float py = (float) s.getPositionOfValue (db);
        const float len = db == 0.0 ? 9.0f : 5.0f;
        g.drawHorizontalLine ((int) py, cx - 7.0f - len, cx - 7.0f);
    }

    // Cap
    const float capW = juce::jmin (30.0f, (float) w - 4.0f), capH = 34.0f;
    const auto cap = juce::Rectangle<float> (capW, capH).withCentre ({ cx, pos });
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff4a545c), cap.getX(), cap.getY(),
                                             juce::Colour (0xff232a30), cap.getX(), cap.getBottom(), false));
    g.fillRoundedRectangle (cap, 3.0f);
    g.setColour (juce::Colours::black.withAlpha (0.6f));
    g.drawRoundedRectangle (cap, 3.0f, 1.0f);
    g.setColour (s.isEnabled() ? colours::accent : colours::dim);
    g.fillRect (cap.getX() + 4.0f, pos - 1.0f, cap.getWidth() - 8.0f, 2.0f);
}

void ConsoleLook::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down)
{
    auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    auto c = b.getToggleState() ? b.findColour (juce::TextButton::buttonOnColourId)
                                : b.findColour (juce::TextButton::buttonColourId);
    if (! b.isEnabled())
        c = c.withMultipliedAlpha (0.5f);
    else if (down)
        c = c.brighter (0.15f);
    else if (over)
        c = c.brighter (0.07f);
    g.setColour (c);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    g.drawRoundedRectangle (r, 3.0f, 1.0f);
}

juce::Font ConsoleLook::getTextButtonFont (juce::TextButton&, int height)
{
    return juce::Font (font (juce::jmin (13.0f, (float) height * 0.58f), true));
}

juce::Font ConsoleLook::getLabelFont (juce::Label& l)
{
    return l.getFont();
}

//==============================================================================
void LevelMeter::setPeaks (float left, float right)
{
    const float in[2] { meterPos (left), meterPos (right) };
    bool changed = false;
    for (int i = 0; i < 2; ++i)
    {
        const float v = juce::jmax (in[i], shown[i] - 0.025f); // fall ~ 50 dB/s
        if (v >= hold[i] || --holdTicks[i] <= 0)
        {
            hold[i] = juce::jmax (v, hold[i] - 0.01f);
            if (v >= hold[i])
                holdTicks[i] = 40;
        }
        if (v != shown[i])
            changed = true;
        shown[i] = v;
    }
    if (changed || hold[0] > 0.0f || hold[1] > 0.0f)
        repaint();
}

void LevelMeter::paint (juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();
    const float gap = 2.0f;
    const float barW = (area.getWidth() - gap) * 0.5f;
    const float h = area.getHeight();

    const float yellowAt = (-12.0f + 60.0f) / 66.0f, redAt = (-3.0f + 60.0f) / 66.0f;
    juce::ColourGradient grad (colours::mute, 0.0f, area.getY(), colours::accent, 0.0f, area.getBottom(), false);
    grad.addColour (1.0 - redAt, colours::solo);
    grad.addColour (1.0 - yellowAt, colours::accent.brighter (0.2f));

    for (int i = 0; i < 2; ++i)
    {
        const auto bar = juce::Rectangle<float> (area.getX() + (float) i * (barW + gap), area.getY(), barW, h);
        g.setColour (juce::Colours::black.withAlpha (0.55f));
        g.fillRoundedRectangle (bar, 1.5f);

        const float level = shown[i] * h;
        if (level > 0.5f)
        {
            g.setGradientFill (grad);
            g.fillRect (bar.withTop (bar.getBottom() - level));
        }
        if (hold[i] > 0.01f)
        {
            g.setColour (hold[i] >= redAt ? colours::mute : colours::text.withAlpha (0.7f));
            g.fillRect (bar.getX(), bar.getBottom() - hold[i] * h, barW, 1.5f);
        }
    }

    // 0 dB tick
    g.setColour (colours::text.withAlpha (0.25f));
    const float zero = area.getBottom() - (60.0f / 66.0f) * h;
    g.drawHorizontalLine ((int) zero, area.getX(), area.getRight());
}

//==============================================================================
InsertSlot::InsertSlot (SlotHost& h, PluginChain& c, int s, bool pre, juce::String o)
    : host (h), chain (c), slot (s), preamp (pre), owner (std::move (o))
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void InsertSlot::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const auto* plugin = chain.getPlugin (slot);
    const bool loading = chain.isLoading (slot);
    const bool bypassed = chain.isBypassed (slot);
    const bool filled = plugin != nullptr || loading;

    g.setColour (filled ? colours::slot.brighter (0.08f) : colours::slot.darker (0.25f));
    g.fillRoundedRectangle (r, 3.0f);

    g.setColour (bypassed && filled ? colours::bypass : (preamp ? colours::accent.withAlpha (filled ? 0.9f : 0.45f)
                                                                : juce::Colours::black.withAlpha (0.5f)));
    g.drawRoundedRectangle (r, 3.0f, preamp || bypassed ? 1.2f : 1.0f);

    juce::String text;
    if (loading)
        text = "Loading...";
    else if (plugin != nullptr)
        text = chain.getSlotName (slot);
    else
        text = preamp ? "PREAMP" : "";

    g.setFont (juce::Font (font (11.5f, plugin != nullptr && ! bypassed)));
    g.setColour (! filled ? colours::dim.withAlpha (0.6f) : (bypassed ? colours::dim : colours::text));
    g.drawFittedText (text, getLocalBounds().reduced (5, 0), juce::Justification::centred, 1, 0.7f);

    if (! filled && ! preamp)
    {
        g.setColour (colours::dim.withAlpha (0.35f));
        g.fillEllipse (r.getCentreX() - 1.5f, r.getCentreY() - 1.5f, 3.0f, 3.0f);
    }
}

void InsertSlot::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()))
        host.slotClicked (chain, slot, *this, owner, e.mods.isPopupMenu());
}

//==============================================================================
Knob::Knob (const juce::String& caption)
{
    setupKnobSlider (slider);
    addAndMakeVisible (slider);
    label.setText (caption, juce::dontSendNotification);
    label.setFont (juce::Font (font (9.5f, true)));
    label.setColour (juce::Label::textColourId, colours::dim);
    label.setJustificationType (juce::Justification::centred);
    label.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (label);
}

void Knob::resized()
{
    auto r = getLocalBounds();
    label.setBounds (r.removeFromBottom (12));
    slider.setBounds (r);
}

void setupFader (juce::Slider& s)
{
    s.setSliderStyle (juce::Slider::LinearVertical);
    s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    setupDbSlider (s, Mixer::maxDb, -12.0);
    s.setDoubleClickReturnValue (true, 0.0);
    s.setPopupDisplayEnabled (true, false, nullptr);
}

void setupToggle (juce::TextButton& b, juce::Colour on)
{
    b.setClickingTogglesState (true);
    b.setColour (juce::TextButton::buttonOnColourId, on);
    b.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
}

//==============================================================================
namespace
{
juce::Colour stateColour (sysaudio::SourceState s)
{
    switch (s)
    {
        case sysaudio::SourceState::live: return colours::accent;
        case sysaudio::SourceState::notRunning: return colours::dim;
        case sysaudio::SourceState::unavailable: return colours::mute;
        case sysaudio::SourceState::off: break;
    }
    return colours::stripEdge.brighter (0.3f);
}

void setupValueLabel (juce::Label& l)
{
    l.setFont (juce::Font (font (11.0f)));
    l.setColour (juce::Label::textColourId, colours::text);
    l.setColour (juce::Label::backgroundColourId, juce::Colours::black.withAlpha (0.35f));
    l.setJustificationType (juce::Justification::centred);
    l.setEditable (false, true);
}

void bindFaderLabel (juce::Slider& fader, juce::Label& label)
{
    label.onTextChange = [&fader, &label] {
        fader.setValue (fader.valueFromTextFunction (label.getText()), juce::sendNotificationSync);
        label.setText (dbText (fader.getValue()), juce::dontSendNotification);
    };
}
} // namespace

ChannelStrip::ChannelStrip (Mixer::Channel& c, SlotHost& host) : channel (c)
{
    nameButton.setButtonText (channel.name);
    nameButton.setColour (juce::TextButton::buttonColourId, colours::strip.brighter (0.06f));
    nameButton.onClick = [this] { if (onNameClicked) onNameClicked(); };
    addAndMakeVisible (nameButton);

    for (int i = 0; i < Mixer::channelSlots; ++i)
    {
        slots.push_back (std::make_unique<InsertSlot> (host, *channel.chain, i, i == 0, channel.name));
        addAndMakeVisible (*slots.back());
    }

    for (int k = 0; k < Mixer::numAux; ++k)
    {
        auto& s = (k == 0 ? send1 : send2).slider;
        setupDbSlider (s, 6.0, -18.0);
        s.setDoubleClickReturnValue (true, Mixer::minDb);
        s.onValueChange = [this, k, &s] {
            channel.sendDb[k] = (float) s.getValue();
            if (onChanged) onChanged();
        };
    }
    addAndMakeVisible (send1);
    addAndMakeVisible (send2);

    pan.slider.setRange (-1.0, 1.0, 0.01);
    pan.slider.getProperties().set ("bipolar", true);
    pan.slider.setDoubleClickReturnValue (true, 0.0);
    pan.slider.textFromValueFunction = [] (double v) {
        const int p = juce::roundToInt (std::abs (v) * 100.0);
        return p == 0 ? juce::String ("C") : (v < 0 ? "L" : "R") + juce::String (p);
    };
    pan.slider.onValueChange = [this] {
        channel.pan = (float) pan.slider.getValue();
        if (onChanged) onChanged();
    };
    addAndMakeVisible (pan);

    setupToggle (solo, colours::solo);
    setupToggle (mute, colours::mute);
    setupToggle (rec, colours::rec);
    solo.setTooltip ("Solo: hear only soloed channels");
    mute.setTooltip ("Mute this channel in the monitor mix and its aux sends");
    rec.setTooltip ("Send this channel to the record bus (pre-fader)");
    solo.onClick = [this] { channel.solo = solo.getToggleState(); if (onChanged) onChanged(); };
    mute.onClick = [this] { channel.mute = mute.getToggleState(); if (onChanged) onChanged(); };
    rec.onClick = [this] { channel.rec = rec.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (solo);
    addAndMakeVisible (mute);
    addAndMakeVisible (rec);

    setupFader (fader);
    fader.onValueChange = [this] {
        channel.faderDb = (float) fader.getValue();
        faderValue.setText (dbText (fader.getValue()), juce::dontSendNotification);
        if (onChanged) onChanged();
    };
    addAndMakeVisible (fader);
    addAndMakeVisible (meter);

    setupValueLabel (faderValue);
    bindFaderLabel (fader, faderValue);
    addAndMakeVisible (faderValue);

    refreshControls();
}

void ChannelStrip::refreshControls()
{
    nameButton.setButtonText (channel.name);
    send1.slider.setValue (channel.sendDb[0].load(), juce::dontSendNotification);
    send2.slider.setValue (channel.sendDb[1].load(), juce::dontSendNotification);
    pan.slider.setValue (channel.pan.load(), juce::dontSendNotification);
    solo.setToggleState (channel.solo.load(), juce::dontSendNotification);
    mute.setToggleState (channel.mute.load(), juce::dontSendNotification);
    rec.setToggleState (channel.rec.load(), juce::dontSendNotification);
    fader.setValue (channel.faderDb.load(), juce::dontSendNotification);
    faderValue.setText (dbText (fader.getValue()), juce::dontSendNotification);
    refreshSlots();
}

void ChannelStrip::refreshSlots()
{
    for (auto& s : slots)
        s->refresh();
}

void ChannelStrip::setState (sysaudio::SourceState s, const juce::String& detail)
{
    if (s != state)
    {
        state = s;
        repaint();
    }
    nameButton.setTooltip (detail);
}

void ChannelStrip::tickMeters()
{
    const auto [l, r] = channel.meter.take();
    meter.setPeaks (l, r);
}

void ChannelStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f, 0.0f);
    g.setColour (colours::strip);
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (colours::stripEdge);
    g.drawRoundedRectangle (r, 4.0f, 1.0f);

    // Source state: a coloured bar along the top
    g.setColour (stateColour (state));
    g.fillRoundedRectangle (r.withHeight (3.0f).reduced (6.0f, 0.0f), 1.5f);

    // Section separators
    g.setColour (colours::stripEdge);
    for (auto* c : { (juce::Component*) &send1, (juce::Component*) &solo, (juce::Component*) &fader })
        g.drawHorizontalLine (c->getY() - 4, r.getX() + 6.0f, r.getRight() - 6.0f);
}

void ChannelStrip::resized()
{
    auto r = getLocalBounds().reduced (7, 6);
    r.removeFromTop (2);
    nameButton.setBounds (r.removeFromTop (24));
    r.removeFromTop (6);

    for (int i = 0; i < (int) slots.size(); ++i)
    {
        slots[(size_t) i]->setBounds (r.removeFromTop (i == 0 ? 24 : 21));
        r.removeFromTop (i == 0 ? 5 : 2);
    }

    r.removeFromTop (8);
    auto sends = r.removeFromTop (50);
    send1.setBounds (sends.removeFromLeft (sends.getWidth() / 2));
    send2.setBounds (sends);
    pan.setBounds (r.removeFromTop (50).withSizeKeepingCentre (44, 50));

    r.removeFromTop (8);
    auto buttons = r.removeFromTop (22);
    solo.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).reduced (1, 0));
    mute.setBounds (buttons.reduced (1, 0));
    r.removeFromTop (3);
    rec.setBounds (r.removeFromTop (20).reduced (1, 0));

    r.removeFromTop (8);
    faderValue.setBounds (r.removeFromBottom (18));
    r.removeFromBottom (4);
    meter.setBounds (r.removeFromRight (12).reduced (0, 6));
    r.removeFromRight (2);
    fader.setBounds (r);
}

//==============================================================================
AuxStrip::AuxStrip (Mixer::Aux& a, SlotHost& host) : aux (a)
{
    nameLabel.setText (aux.name, juce::dontSendNotification);
    nameLabel.setFont (juce::Font (font (13.0f, true)));
    nameLabel.setJustificationType (juce::Justification::centred);
    nameLabel.setColour (juce::Label::backgroundColourId, colours::accent.withAlpha (0.18f));
    addAndMakeVisible (nameLabel);

    for (int i = 0; i < Mixer::auxSlots; ++i)
    {
        slots.push_back (std::make_unique<InsertSlot> (host, *aux.chain, i, false, aux.name));
        addAndMakeVisible (*slots.back());
    }

    setupToggle (mute, colours::mute);
    mute.onClick = [this] { aux.mute = mute.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (mute);

    setupFader (fader);
    fader.onValueChange = [this] {
        aux.faderDb = (float) fader.getValue();
        faderValue.setText (dbText (fader.getValue()), juce::dontSendNotification);
        if (onChanged) onChanged();
    };
    addAndMakeVisible (fader);
    addAndMakeVisible (meter);

    setupValueLabel (faderValue);
    bindFaderLabel (fader, faderValue);
    addAndMakeVisible (faderValue);

    refreshControls();
}

void AuxStrip::refreshControls()
{
    mute.setToggleState (aux.mute.load(), juce::dontSendNotification);
    fader.setValue (aux.faderDb.load(), juce::dontSendNotification);
    faderValue.setText (dbText (fader.getValue()), juce::dontSendNotification);
    refreshSlots();
}

void AuxStrip::refreshSlots()
{
    for (auto& s : slots)
        s->refresh();
}

void AuxStrip::tickMeters()
{
    const auto [l, r] = aux.meter.take();
    meter.setPeaks (l, r);
}

void AuxStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f, 0.0f);
    g.setColour (colours::strip.darker (0.15f));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (colours::stripEdge);
    g.drawRoundedRectangle (r, 4.0f, 1.0f);

    g.setColour (colours::dim.withAlpha (0.7f));
    g.setFont (juce::Font (font (10.0f)));
    const auto note = juce::Rectangle<int> (getWidth(), 60).withY (slots.back()->getBottom() + 16).reduced (10, 0);
    g.drawFittedText ("Effects return.\nTurn up AUX sends on channels to feed it.", note,
                      juce::Justification::centredTop, 4);
}

void AuxStrip::resized()
{
    auto r = getLocalBounds().reduced (7, 6);
    r.removeFromTop (2);
    nameLabel.setBounds (r.removeFromTop (24));
    r.removeFromTop (6);
    r.removeFromTop (29); // lines up with the channels' preamp slot

    for (auto& s : slots)
    {
        s->setBounds (r.removeFromTop (21));
        r.removeFromTop (2);
    }

    // Line up with the channels' buttons and fader
    r.removeFromTop (8 + 50 + 50 + 8 + 22 + 3);
    mute.setBounds (r.removeFromTop (20).reduced (1, 0));

    r.removeFromTop (8);
    faderValue.setBounds (r.removeFromBottom (18));
    r.removeFromBottom (4);
    meter.setBounds (r.removeFromRight (12).reduced (0, 6));
    r.removeFromRight (2);
    fader.setBounds (r);
}

//==============================================================================
MonitorPanel::MonitorPanel (Mixer& m) : mixer (m)
{
    title.setFont (juce::Font (font (13.0f, true)));
    title.setJustificationType (juce::Justification::centred);
    title.setColour (juce::Label::backgroundColourId, colours::accent.withAlpha (0.18f));
    addAndMakeVisible (title);

    setupKnobSlider (volume);
    setupDbSlider (volume, 6.0, -20.0);
    volume.setPopupDisplayEnabled (false, false, nullptr);
    volume.setDoubleClickReturnValue (true, 0.0);
    volume.onValueChange = [this] {
        mixer.monitorDb = (float) volume.getValue();
        volumeValue.setText (dbText (volume.getValue()) + " dB", juce::dontSendNotification);
        if (onChanged) onChanged();
    };
    addAndMakeVisible (volume);

    volumeValue.setFont (juce::Font (font (13.0f, true)));
    volumeValue.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (volumeValue);

    setupToggle (muteButton, colours::mute);
    setupToggle (dimButton, colours::solo);
    setupToggle (monoButton, colours::accent);
    muteButton.onClick = [this] { mixer.monitorMute = muteButton.getToggleState(); if (onChanged) onChanged(); };
    dimButton.onClick = [this] { mixer.dim = dimButton.getToggleState(); if (onChanged) onChanged(); };
    monoButton.onClick = [this] { mixer.mono = monoButton.getToggleState(); if (onChanged) onChanged(); };
    dimButton.setTooltip ("Turn the monitor down 20 dB");
    monoButton.setTooltip ("Sum the monitor mix to mono");
    addAndMakeVisible (muteButton);
    addAndMakeVisible (dimButton);
    addAndMakeVisible (monoButton);

    addAndMakeVisible (mainMeter);
    addAndMakeVisible (recordMeter);

    for (auto* l : { &outputLabel, &recordLabel, &inputLabel })
    {
        l->setFont (juce::Font (font (11.0f, true)));
        l->setColour (juce::Label::textColourId, colours::dim);
        addAndMakeVisible (*l);
    }
    for (auto* b : { &outputBox, &recordBox, &inputBox })
        addAndMakeVisible (*b);

    setupToggle (printFx, colours::rec);
    printFx.setTooltip ("On: the record bus gets channels with their inserts and the aux returns.\n"
                        "Off: it gets the channels dry (before the preamp and inserts).");
    printFx.onClick = [this] { mixer.printFx = printFx.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (printFx);

    recordStatus.setFont (juce::Font (font (10.5f)));
    recordStatus.setColour (juce::Label::textColourId, colours::dim);
    recordStatus.setJustificationType (juce::Justification::topLeft);
    addAndMakeVisible (recordStatus);

    refreshControls();
}

void MonitorPanel::refreshControls()
{
    volume.setValue (mixer.monitorDb.load(), juce::dontSendNotification);
    volumeValue.setText (dbText (volume.getValue()) + " dB", juce::dontSendNotification);
    muteButton.setToggleState (mixer.monitorMute.load(), juce::dontSendNotification);
    dimButton.setToggleState (mixer.dim.load(), juce::dontSendNotification);
    monoButton.setToggleState (mixer.mono.load(), juce::dontSendNotification);
    printFx.setToggleState (mixer.printFx.load(), juce::dontSendNotification);
}

void MonitorPanel::tickMeters()
{
    const auto [l, r] = mixer.mainMeter.take();
    mainMeter.setPeaks (l, r);
    const auto [rl, rr] = mixer.recordMeter.take();
    recordMeter.setPeaks (rl, rr);
}

void MonitorPanel::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f, 0.0f);
    g.setColour (colours::strip.darker (0.15f));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (colours::stripEdge);
    g.drawRoundedRectangle (r, 4.0f, 1.0f);
    g.drawHorizontalLine (outputLabel.getY() - 8, r.getX() + 8.0f, r.getRight() - 8.0f);
    g.drawHorizontalLine (recordLabel.getY() - 8, r.getX() + 8.0f, r.getRight() - 8.0f);
    g.drawHorizontalLine (inputLabel.getY() - 8, r.getX() + 8.0f, r.getRight() - 8.0f);

}

void MonitorPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 6);
    r.removeFromTop (2);
    title.setBounds (r.removeFromTop (24));
    r.removeFromTop (10);

    auto top = r.removeFromTop (196);
    mainMeter.setBounds (top.removeFromRight (16));
    top.removeFromRight (8);
    volume.setBounds (top.removeFromTop (130).reduced (8));
    volumeValue.setBounds (top.removeFromTop (20));
    top.removeFromTop (8);
    auto buttons = top.removeFromTop (26);
    const int bw = buttons.getWidth() / 3;
    muteButton.setBounds (buttons.removeFromLeft (bw).reduced (2, 0));
    dimButton.setBounds (buttons.removeFromLeft (bw).reduced (2, 0));
    monoButton.setBounds (buttons.reduced (2, 0));

    r.removeFromTop (18);
    outputLabel.setBounds (r.removeFromTop (16));
    outputBox.setBounds (r.removeFromTop (26));

    r.removeFromTop (18);
    recordLabel.setBounds (r.removeFromTop (16));
    auto rec = r.removeFromTop (118);
    recordMeter.setBounds (rec.removeFromRight (16).withTrimmedBottom (34));
    rec.removeFromRight (8);
    recordBox.setBounds (rec.removeFromTop (26));
    rec.removeFromTop (6);
    printFx.setBounds (rec.removeFromTop (22).removeFromLeft (90));
    rec.removeFromTop (4);
    recordStatus.setBounds (rec);

    r.removeFromTop (18);
    inputLabel.setBounds (r.removeFromTop (16));
    inputBox.setBounds (r.removeFromTop (26));
}

} // namespace ui
