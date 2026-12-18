#include "Strips.h"

namespace ui
{
juce::Colour colours::aux (int index)
{
    static const juce::Colour list[] { juce::Colour (0xff4fa3e0), juce::Colour (0xff9b87f5),
                                       juce::Colour (0xffe9a63a), juce::Colour (0xffe46f9f) };
    return list[(size_t) juce::jlimit (0, 3, index)];
}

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
    s.textFromValueFunction = [] (double v) { return v > Mixer::minDb ? dbText (v) + " dB" : juce::String ("off"); };
    s.valueFromTextFunction = [] (const juce::String& t) {
        const auto x = t.trim();
        return x.startsWithIgnoreCase ("-inf") || x.startsWithIgnoreCase ("off") ? (double) Mixer::minDb : x.getDoubleValue();
    };
}

void drawSectionLabel (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text,
                       juce::Colour colour = colours::dim)
{
    if (r.isEmpty())
        return;
    g.setColour (colour);
    g.setFont (juce::Font (font (9.5f, true)).withExtraKerningFactor (0.08f));
    g.drawText (text, r, juce::Justification::centredLeft, false);
    const int textW = juce::GlyphArrangement::getStringWidthInt (juce::Font (font (9.5f, true)).withExtraKerningFactor (0.08f), text);
    g.setColour (colours::stripEdge);
    g.drawHorizontalLine (r.getCentreY(), (float) (r.getX() + textW + 6), (float) r.getRight());
}

void drawPanel (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour fill)
{
    g.setColour (fill);
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (colours::stripEdge);
    g.drawRoundedRectangle (r, 4.0f, 1.0f);
}

void setupValueLabel (juce::Label& l)
{
    l.setFont (juce::Font (font (11.5f)));
    l.setColour (juce::Label::textColourId, colours::text);
    l.setColour (juce::Label::backgroundColourId, juce::Colours::black.withAlpha (0.35f));
    l.setJustificationType (juce::Justification::centred);
    l.setEditable (false, true);
    l.setTooltip ("Double-click to type a level");
}

void bindFaderLabel (juce::Slider& fader, juce::Label& label)
{
    label.onTextChange = [&fader, &label] {
        fader.setValue (fader.valueFromTextFunction (label.getText()), juce::sendNotificationSync);
        label.setText (dbText (fader.getValue()), juce::dontSendNotification);
    };
}

void setupSmallText (juce::Label& l, float size = 10.5f)
{
    l.setFont (juce::Font (font (size)));
    l.setColour (juce::Label::textColourId, colours::dim);
    l.setJustificationType (juce::Justification::topLeft);
    l.setMinimumHorizontalScale (0.9f);
    l.setInterceptsMouseClicks (false, false);
}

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
    if (style == juce::Slider::LinearBar)
    {
        // Send level: a coloured bar with its value written on it
        const auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h);
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillRoundedRectangle (r, 3.0f);
        const bool off = s.getValue() <= s.getMinimum();
        if (! off)
        {
            g.setColour (s.findColour (juce::Slider::trackColourId).withAlpha (0.8f));
            g.fillRoundedRectangle (r.withRight (juce::jmax (r.getX() + 3.0f, pos)), 3.0f);
        }
        g.setColour (off ? colours::dim.withAlpha (0.7f) : colours::text);
        g.setFont (juce::Font (font (10.5f, ! off)));
        g.drawText (s.getTextFromValue (s.getValue()), r.reduced (4.0f, 0.0f), juce::Justification::centred, false);
        return;
    }

    if (style != juce::Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, style, s);
        return;
    }

    const float cx = (float) x + (float) w * 0.5f;
    const float top = (float) y + 6.0f, bottom = (float) (y + h) - 6.0f;

    g.setColour (juce::Colours::black.withAlpha (0.6f));
    g.fillRoundedRectangle (cx - 2.5f, top, 5.0f, bottom - top, 2.5f);

    // Scale
    g.setFont (juce::Font (font (8.5f)));
    for (double db : { 12.0, 6.0, 0.0, -6.0, -12.0, -24.0, -48.0 })
    {
        const float py = (float) s.getPositionOfValue (db);
        const float len = db == 0.0 ? 8.0f : 4.0f;
        g.setColour (colours::dim.withAlpha (db == 0.0 ? 0.8f : 0.5f));
        g.drawHorizontalLine ((int) py, cx - 6.0f - len, cx - 6.0f);
        g.drawText (juce::String ((int) db), juce::Rectangle<float> ((float) x, py - 5.0f, cx - 16.0f - (float) x, 10.0f),
                    juce::Justification::centredRight, false);
    }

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
void LevelMeter::setPeaks (float left, float right, bool over)
{
    if (over)
        clipTicks = 30 * 4; // stays lit ~4 s (click the meter to clear)
    else if (clipTicks > 0 && --clipTicks == 0)
        repaint();
    const float in[2] { meterPos (left), meterPos (right) };
    bool changed = false;
    for (int i = 0; i < 2; ++i)
    {
        const float v = juce::jmax (in[i], shown[i] - 0.025f); // falls ~50 dB/s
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

    g.setColour (colours::text.withAlpha (0.25f));
    const float zero = area.getBottom() - (60.0f / 66.0f) * h;
    g.drawHorizontalLine ((int) zero, area.getX(), area.getRight());

    if (clipTicks > 0) // reached 0 dBFS
    {
        g.setColour (colours::mute);
        g.fillRoundedRectangle (area.withHeight (5.0f), 1.5f);
    }
}

//==============================================================================
InsertSlot::InsertSlot (SlotHost& h, PluginChain& c, int s, juce::String t, bool pre, juce::String o)
    : host (h), chain (c), slot (s), tag (std::move (t)), preamp (pre), owner (std::move (o))
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setTooltip (preamp ? "Preamp slot: the first plug-in in the chain.\nClick to choose; right-click for options."
                       : "Insert " + tag + ". Click to choose a plug-in, or open the loaded one.\nRight-click for Bypass / Replace / Remove.");
}

void InsertSlot::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (0.5f);
    const auto* plugin = chain.getPlugin (slot);
    const bool loading = chain.isLoading (slot);
    const bool bypassed = chain.isBypassed (slot);
    const bool filled = plugin != nullptr || loading;

    g.setColour (filled ? colours::slot.brighter (0.1f) : colours::slot.darker (0.2f));
    g.fillRoundedRectangle (r, 3.0f);

    // Tag column
    const auto tagArea = getLocalBounds().removeFromLeft (preamp ? 30 : 18);
    g.setColour (preamp ? colours::accent.withAlpha (0.25f) : juce::Colours::black.withAlpha (0.2f));
    g.fillRoundedRectangle (tagArea.toFloat().reduced (0.5f), 3.0f);
    g.setColour (preamp ? colours::accent : colours::dim);
    g.setFont (juce::Font (font (preamp ? 9.0f : 10.0f, true)));
    g.drawText (tag, tagArea, juce::Justification::centred, false);

    g.setColour (bypassed && filled ? colours::bypass : juce::Colours::black.withAlpha (0.5f));
    g.drawRoundedRectangle (r, 3.0f, bypassed && filled ? 1.3f : 1.0f);

    juce::String text;
    if (loading)
        text = "Loading...";
    else if (plugin != nullptr)
        text = chain.getSlotName (slot) + (bypassed ? " (off)" : "");
    else
        text = juce::String::fromUTF8 ("\xe2\x80\x93");

    g.setFont (juce::Font (font (11.5f, plugin != nullptr && ! bypassed)));
    g.setColour (! filled ? colours::dim.withAlpha (0.45f) : (bypassed ? colours::dim : colours::text));
    g.drawFittedText (text, getLocalBounds().withTrimmedLeft (tagArea.getWidth() + 4).withTrimmedRight (4),
                      juce::Justification::centredLeft, 1, 0.75f);
}

void InsertSlot::mouseUp (const juce::MouseEvent& e)
{
    if (e.mouseWasClicked() && getLocalBounds().contains (e.getPosition()))
        host.slotClicked (chain, slot, *this, owner, e.mods.isPopupMenu());
}

SlotList::SlotList (SlotHost& host, PluginChain& chain, bool firstIsPreamp, const juce::String& owner)
    : hasPreamp (firstIsPreamp)
{
    for (int i = 0; i < chain.getNumSlots(); ++i)
    {
        const bool pre = firstIsPreamp && i == 0;
        const juce::String tag = pre ? "PRE" : juce::String (firstIsPreamp ? i : i + 1);
        slots.push_back (std::make_unique<InsertSlot> (host, chain, i, tag, pre, owner));
        addAndMakeVisible (*slots.back());
    }
}

int SlotList::preferredHeight() const
{
    return (int) slots.size() * 23 + (hasPreamp ? 4 : 0);
}

void SlotList::resized()
{
    auto r = getLocalBounds();
    for (size_t i = 0; i < slots.size(); ++i)
    {
        slots[i]->setBounds (r.removeFromTop (21));
        r.removeFromTop (hasPreamp && i == 0 ? 6 : 2);
    }
}

void SlotList::refresh()
{
    for (auto& s : slots)
        s->refresh();
}

//==============================================================================
SendRow::SendRow (int k) : auxIndex (k)
{
    slider.setSliderStyle (juce::Slider::LinearBar);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    setupDbSlider (slider, 6.0, -18.0);
    slider.setDoubleClickReturnValue (true, Mixer::minDb);
    slider.setColour (juce::Slider::trackColourId, colours::aux (k));
    slider.setVelocityBasedMode (false);
    slider.setSliderSnapsToMousePosition (false); // drag from the current level, don't jump
    slider.setTooltip ("Send a copy to AUX " + juce::String (k + 1) + ". Drag to set; double-click to turn off.\n"
                       "The channel still plays in the monitor directly too, so at 0 dB with the return at 0 dB you hear it twice "
                       "(+6 dB). For effects, keep the plug-in 100% wet; to use the aux as a bus, turn off MON on the channel.");
    addAndMakeVisible (slider);
}

void SendRow::paint (juce::Graphics& g)
{
    const auto tagArea = getLocalBounds().removeFromLeft (26).reduced (0, 2);
    g.setColour (colours::aux (auxIndex));
    g.fillRoundedRectangle (tagArea.toFloat(), 3.0f);
    g.setColour (juce::Colours::black);
    g.setFont (juce::Font (font (10.0f, true)));
    g.drawText ("A" + juce::String (auxIndex + 1), tagArea, juce::Justification::centred, false);
}

void SendRow::resized()
{
    slider.setBounds (getLocalBounds().withTrimmedLeft (30).reduced (0, 2));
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
ChannelStrip::ChannelStrip (Mixer::Channel& c, SlotHost& host)
    : channel (c), slots (host, *c.chain, true, c.name)
{
    nameButton.setButtonText (channel.name);
    nameButton.setColour (juce::TextButton::buttonColourId, colours::strip.brighter (0.08f));
    nameButton.onClick = [this] { if (onNameClicked) onNameClicked(); };
    addAndMakeVisible (nameButton);

    setupSmallText (subtitle, 10.0f);
    subtitle.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (subtitle);

    addAndMakeVisible (slots);

    for (int k = 0; k < Mixer::numAux; ++k)
    {
        sends[(size_t) k] = std::make_unique<SendRow> (k);
        auto& s = sends[(size_t) k]->slider;
        s.onValueChange = [this, k, &s] {
            channel.sendDb[k] = (float) s.getValue();
            if (onChanged) onChanged();
        };
        addAndMakeVisible (*sends[(size_t) k]);
    }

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
    setupToggle (mon, colours::accent);
    solo.setTooltip ("Solo (monitor only): hear just the soloed channels and aux returns. Solo as many as you like.\n"
                     "Sends and the record bus aren't affected. The SOLO lamp in the monitor section clears them all.");
    mute.setTooltip ("Mute: take this channel out of the monitor and its sends (REC still records it, pre-fader)");
    mon.setTooltip ("MON: play this channel straight into the monitor mix.\n"
                    "Off: you hear it only through its sends (to use an aux as a bus) or not at all; REC still records it.");
    rec.setTooltip ("REC: put this channel on the record bus (pre-fader), the output other apps record from");
    mon.onClick = [this] { channel.monitorOn = mon.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (mon);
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
    for (int k = 0; k < Mixer::numAux; ++k)
        sends[(size_t) k]->slider.setValue (channel.sendDb[k].load(), juce::dontSendNotification);
    pan.slider.setValue (channel.pan.load(), juce::dontSendNotification);
    solo.setToggleState (channel.solo.load(), juce::dontSendNotification);
    mute.setToggleState (channel.mute.load(), juce::dontSendNotification);
    rec.setToggleState (channel.rec.load(), juce::dontSendNotification);
    mon.setToggleState (channel.monitorOn.load(), juce::dontSendNotification);
    fader.setValue (channel.faderDb.load(), juce::dontSendNotification);
    faderValue.setText (dbText (fader.getValue()), juce::dontSendNotification);
    refreshSlots();
}

void ChannelStrip::refreshSlots() { slots.refresh(); }

void ChannelStrip::setState (sysaudio::SourceState s, const juce::String& detail)
{
    if (s != state)
    {
        state = s;
        repaint();
    }
    nameButton.setTooltip (detail);
}

void ChannelStrip::setSubtitle (const juce::String& text)
{
    subtitle.setText (text, juce::dontSendNotification);
}

void ChannelStrip::setSplit (bool split)
{
    for (juce::Component* c : { (juce::Component*) &pan, (juce::Component*) &solo, (juce::Component*) &rec, (juce::Component*) &mon })
    {
        c->setEnabled (! split);
        c->setAlpha (split ? 0.3f : 1.0f);
    }
    for (auto& s : sends)
    {
        s->setEnabled (! split);
        s->setAlpha (split ? 0.3f : 1.0f);
    }
    fader.setTooltip (split ? "Level going into the stem split" : juce::String());
}

void ChannelStrip::tickMeters()
{
    const auto [l, r] = channel.meter.take();
    meter.setPeaks (l, r, channel.meter.takeOver());
}

void ChannelStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f, 0.0f);
    drawPanel (g, r, colours::strip);

    g.setColour (stateColour (state));
    g.fillRoundedRectangle (r.withHeight (3.0f).reduced (6.0f, 0.0f), 1.5f);

    drawSectionLabel (g, insertsLabel, "INSERTS");
    drawSectionLabel (g, sendsLabel, "SENDS");
    drawSectionLabel (g, outputLabel, "OUTPUT");
}

void ChannelStrip::resized()
{
    auto r = getLocalBounds().reduced (8, 0);
    r.removeFromTop (7);
    nameButton.setBounds (r.removeFromTop (24));
    subtitle.setBounds (r.removeFromTop (layout::headerHeight - 31));

    insertsLabel = r.removeFromTop (16);
    slots.setBounds (r.removeFromTop (slots.preferredHeight()));

    r.removeFromTop (4);
    sendsLabel = r.removeFromTop (16);
    for (auto& s : sends)
        s->setBounds (r.removeFromTop (22));

    r.removeFromTop (4);
    outputLabel = r.removeFromTop (16);
    auto row = r.removeFromTop (50);
    pan.setBounds (row.removeFromLeft (48));
    row.removeFromLeft (6);
    auto sm = row.removeFromTop (24).withY (row.getY() + 6);
    solo.setBounds (sm.removeFromLeft (sm.getWidth() / 2).reduced (1, 0));
    mute.setBounds (sm.reduced (1, 0));
    r.removeFromTop (4);
    // Where it goes: MON (monitor mix, teal like the monitor) and REC (record bus, orange like it)
    auto mr = r.removeFromTop (22);
    mon.setBounds (mr.removeFromLeft (mr.getWidth() / 2).reduced (1, 0));
    rec.setBounds (mr.reduced (1, 0));

    auto bottom = getLocalBounds().reduced (8, 0).withTop (layout::faderTop);
    faderValue.setBounds (bottom.removeFromBottom (24).reduced (0, 3));
    bottom.removeFromBottom (2);
    meter.setBounds (bottom.removeFromRight (14).reduced (0, 6));
    bottom.removeFromRight (2);
    fader.setBounds (bottom);
}

//==============================================================================
AuxStrip::AuxStrip (int i, Mixer::Aux& a, SlotHost& host)
    : aux (a), index (i), slots (host, *a.chain, false, a.name)
{
    nameLabel.setText (aux.name, juce::dontSendNotification);
    nameLabel.setFont (juce::Font (font (13.0f, true)));
    nameLabel.setJustificationType (juce::Justification::centred);
    nameLabel.setColour (juce::Label::backgroundColourId, colours::aux (index));
    nameLabel.setColour (juce::Label::textColourId, juce::Colours::black);
    addAndMakeVisible (nameLabel);

    setupSmallText (subtitle, 10.0f);
    subtitle.setJustificationType (juce::Justification::centred);
    subtitle.setText ("Effects return", juce::dontSendNotification);
    addAndMakeVisible (subtitle);

    addAndMakeVisible (slots);

    setupSmallText (fedBy);
    addAndMakeVisible (fedBy);

    prePost.setClickingTogglesState (true);
    prePost.setColour (juce::TextButton::buttonOnColourId, colours::aux (index).withAlpha (0.8f));
    prePost.setTooltip ("POST: channels send after their fader (fader changes the send).\n"
                        "PRE: channels send before their fader (independent of it).");
    prePost.onClick = [this] {
        aux.preFader = prePost.getToggleState();
        prePost.setButtonText (aux.preFader ? "PRE-FADER" : "POST-FADER");
        if (onChanged) onChanged();
    };
    addAndMakeVisible (prePost);

    setupToggle (mute, colours::mute);
    setupToggle (rec, colours::rec);
    setupToggle (solo, colours::solo);
    solo.setTooltip ("Solo this return in the monitor (sends and the record bus aren't affected)");
    solo.onClick = [this] { aux.solo = solo.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (solo);
    mute.setTooltip ("Mute this return");
    rec.setTooltip ("Put this return on the record bus (when PRINT FX is on)");
    mute.onClick = [this] { aux.mute = mute.getToggleState(); if (onChanged) onChanged(); };
    rec.onClick = [this] { aux.rec = rec.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (mute);
    addAndMakeVisible (rec);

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
    rec.setToggleState (aux.rec.load(), juce::dontSendNotification);
    solo.setToggleState (aux.solo.load(), juce::dontSendNotification);
    prePost.setToggleState (aux.preFader.load(), juce::dontSendNotification);
    prePost.setButtonText (aux.preFader ? "PRE-FADER" : "POST-FADER");
    fader.setValue (aux.faderDb.load(), juce::dontSendNotification);
    faderValue.setText (dbText (fader.getValue()), juce::dontSendNotification);
    refreshSlots();
}

void AuxStrip::refreshSlots() { slots.refresh(); }

void AuxStrip::setFedBy (const juce::String& text)
{
    if (fedBy.getText() != text)
        fedBy.setText (text, juce::dontSendNotification);
}

void AuxStrip::tickMeters()
{
    const auto [l, r] = aux.meter.take();
    meter.setPeaks (l, r, aux.meter.takeOver());
}

void AuxStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat().reduced (2.0f, 0.0f);
    drawPanel (g, r, colours::strip.darker (0.18f));
    g.setColour (colours::aux (index));
    g.fillRoundedRectangle (r.withHeight (3.0f).reduced (6.0f, 0.0f), 1.5f);

    drawSectionLabel (g, insertsLabel, "INSERTS");
    drawSectionLabel (g, fedLabel, "FED BY", colours::aux (index));
    drawSectionLabel (g, outputLabel, "RETURN");
}

void AuxStrip::resized()
{
    auto r = getLocalBounds().reduced (8, 0);
    r.removeFromTop (7);
    nameLabel.setBounds (r.removeFromTop (24));
    subtitle.setBounds (r.removeFromTop (layout::headerHeight - 31));

    insertsLabel = r.removeFromTop (16);
    slots.setBounds (r.removeFromTop (slots.preferredHeight()));

    r.removeFromTop (4);
    fedLabel = r.removeFromTop (16);
    auto fed = r.removeFromTop (88 + 4 + 16 + 54 - 26 - 22 - 8);
    prePost.setBounds (r.removeFromTop (22));
    fedBy.setBounds (fed);

    r.removeFromTop (8);
    outputLabel = r.removeFromTop (16);
    auto row = r.removeFromTop (22);
    const int third = row.getWidth() / 3;
    solo.setBounds (row.removeFromLeft (third).reduced (1, 0));
    mute.setBounds (row.removeFromLeft (third).reduced (1, 0));
    rec.setBounds (row.reduced (1, 0));

    auto bottom = getLocalBounds().reduced (8, 0).withTop (layout::faderTop);
    faderValue.setBounds (bottom.removeFromBottom (24).reduced (0, 3));
    bottom.removeFromBottom (2);
    meter.setBounds (bottom.removeFromRight (14).reduced (0, 6));
    bottom.removeFromRight (2);
    fader.setBounds (bottom);
}

//==============================================================================
MonitorPanel::MonitorPanel (Mixer& m, SlotHost& host)
    : mixer (m), monitorSlots (host, m.getMonitorChain(), false, "Monitor"),
      recordSlots (host, m.getRecordChain(), false, "Record bus")
{
    for (auto* t : { &title, &recordTitle })
    {
        t->setFont (juce::Font (font (13.0f, true)));
        t->setJustificationType (juce::Justification::centred);
        addAndMakeVisible (*t);
    }
    title.setColour (juce::Label::backgroundColourId, colours::accent.withAlpha (0.25f));
    recordTitle.setColour (juce::Label::backgroundColourId, colours::rec.withAlpha (0.3f));

    setupKnobSlider (volume);
    setupDbSlider (volume, 6.0, -20.0);
    volume.setPopupDisplayEnabled (false, false, nullptr);
    volume.setDoubleClickReturnValue (true, 0.0);
    volume.onValueChange = [this] {
        mixer.monitorDb = (float) volume.getValue();
        volumeValue.setText (volume.getTextFromValue (volume.getValue()), juce::dontSendNotification);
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
    muteButton.setTooltip ("Silence the speakers/headphones (the record bus keeps going)");
    dimButton.setTooltip ("Turn the monitor down 20 dB");
    monoButton.setTooltip ("Sum the monitor mix to mono");
    addAndMakeVisible (muteButton);
    addAndMakeVisible (dimButton);
    addAndMakeVisible (monoButton);
    soloLamp.setColour (juce::TextButton::buttonOnColourId, colours::solo);
    soloLamp.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    soloLamp.setTooltip ("Lit while anything is soloed (you're not hearing the whole mix). Click to clear all solos.");
    soloLamp.onClick = [this] {
        mixer.clearSolos();
        soloLamp.setToggleState (false, juce::dontSendNotification);
        if (onSolosCleared)
            onSolosCleared();
        if (onChanged)
            onChanged();
    };
    addAndMakeVisible (soloLamp);

    addAndMakeVisible (mainMeter);
    addAndMakeVisible (recordMeter);
    addAndMakeVisible (monitorSlots);
    addAndMakeVisible (recordSlots);

    for (auto* l : { &outputLabel, &recordLabel })
    {
        l->setFont (juce::Font (font (10.5f, true)));
        l->setColour (juce::Label::textColourId, colours::dim);
        addAndMakeVisible (*l);
    }
    addAndMakeVisible (outputBox);
    addAndMakeVisible (recordBox);

    setupToggle (printFx, colours::rec);
    printFx.setTooltip ("On: the record bus gets channels with their inserts, plus aux returns that have REC on.\n"
                        "Off: it gets the channels dry (before the preamp and inserts).");
    printFx.onClick = [this] { mixer.printFx = printFx.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (printFx);

    setupSmallText (recordFedBy);
    addAndMakeVisible (recordFedBy);

    for (auto* l : { &limitLamp, &recordLimitLamp })
    {
        l->setFont (juce::Font (font (10.0f, true)));
        l->setJustificationType (juce::Justification::centred);
        l->setText ("LIMIT", juce::dontSendNotification);
        l->setTooltip ("Lights when the mix would go over 0 dBFS and the safety limiter turns the peaks down "
                       "(shows by how much). If it's lit a lot, turn something down.");
        addAndMakeVisible (*l);
    }
    setupSmallText (recordStatus);
    addAndMakeVisible (recordStatus);

    refreshControls();
}

void MonitorPanel::refreshControls()
{
    volume.setValue (mixer.monitorDb.load(), juce::dontSendNotification);
    volumeValue.setText (volume.getTextFromValue (volume.getValue()), juce::dontSendNotification);
    muteButton.setToggleState (mixer.monitorMute.load(), juce::dontSendNotification);
    dimButton.setToggleState (mixer.dim.load(), juce::dontSendNotification);
    monoButton.setToggleState (mixer.mono.load(), juce::dontSendNotification);
    printFx.setToggleState (mixer.printFx.load(), juce::dontSendNotification);
    refreshSlots();
}

void MonitorPanel::refreshSlots()
{
    monitorSlots.refresh();
    recordSlots.refresh();
}

void MonitorPanel::setRecordFedBy (const juce::String& text)
{
    if (recordFedBy.getText() != text)
        recordFedBy.setText (text, juce::dontSendNotification);
}

void MonitorPanel::tickMeters()
{
    if (const bool s = mixer.anySoloed(); s != soloLamp.getToggleState())
        soloLamp.setToggleState (s, juce::dontSendNotification);

    const auto [l, r] = mixer.mainMeter.take();
    mainMeter.setPeaks (l, r, mixer.mainMeter.takeOver());
    const auto [rl, rr] = mixer.recordMeter.take();
    recordMeter.setPeaks (rl, rr, mixer.recordMeter.takeOver());

    // Limiter lamps: lit while the safety limiter is turning peaks down
    auto lamp = [] (juce::Label& label, float db, int& hold) {
        if (db > 0.1f)
            hold = 30;
        else if (hold > 0)
            --hold;
        const bool on = hold > 0;
        label.setColour (juce::Label::backgroundColourId, on ? colours::mute : colours::slot.darker (0.2f));
        label.setColour (juce::Label::textColourId, on ? juce::Colours::black : colours::dim);
        label.setText (on ? "LIMIT " + juce::String (-juce::jmax (db, 0.1f), 1) : juce::String ("LIMIT"),
                       juce::dontSendNotification);
    };
    lamp (limitLamp, mixer.mainLimiter.takeReductionDb(), limitHold);
    lamp (recordLimitLamp, mixer.recordLimiter.takeReductionDb(), recordLimitHold);
}

void MonitorPanel::paint (juce::Graphics& g)
{
    drawPanel (g, getLocalBounds().toFloat().reduced (2.0f, 0.0f), colours::strip.darker (0.18f));
    drawSectionLabel (g, monitorInsertsLabel, "MONITOR INSERTS");
    drawSectionLabel (g, recordInsertsLabel, "RECORD INSERTS");
}

void MonitorPanel::resized()
{
    auto r = getLocalBounds().reduced (10, 0);
    r.removeFromTop (7);
    title.setBounds (r.removeFromTop (24));
    r.removeFromTop (8);

    // Monitor
    auto top = r.removeFromTop (178);
    mainMeter.setBounds (top.removeFromRight (16));
    top.removeFromRight (8);
    volume.setBounds (top.removeFromTop (118).reduced (10, 2));
    volumeValue.setBounds (top.removeFromTop (20));
    top.removeFromTop (6);
    auto buttons = top.removeFromTop (26);
    limitLamp.setBounds (mainMeter.getBounds().getX() - 70, volumeValue.getY(), 66, 18);
    const int bw = buttons.getWidth() / 4;
    muteButton.setBounds (buttons.removeFromLeft (bw).reduced (2, 0));
    dimButton.setBounds (buttons.removeFromLeft (bw).reduced (2, 0));
    monoButton.setBounds (buttons.removeFromLeft (bw).reduced (2, 0));
    soloLamp.setBounds (buttons.reduced (2, 0));

    r.removeFromTop (6);
    monitorInsertsLabel = r.removeFromTop (16);
    monitorSlots.setBounds (r.removeFromTop (monitorSlots.preferredHeight()));
    r.removeFromTop (4);
    auto out = r.removeFromTop (26);
    outputLabel.setBounds (out.removeFromLeft (60));
    outputBox.setBounds (out);

    // Record bus
    r.removeFromTop (14);
    recordTitle.setBounds (r.removeFromTop (24));
    r.removeFromTop (6);
    auto rec = r;
    recordMeter.setBounds (rec.removeFromRight (16).withHeight (16 + recordSlots.preferredHeight() + 30));
    rec.removeFromRight (8);
    recordInsertsLabel = rec.removeFromTop (16);
    recordSlots.setBounds (rec.removeFromTop (recordSlots.preferredHeight()));
    rec.removeFromTop (4);
    auto fxRow = rec.removeFromTop (24);
    printFx.setBounds (fxRow.removeFromLeft (92));
    recordLimitLamp.setBounds (fxRow.removeFromRight (70).reduced (0, 3));
    r.removeFromTop (rec.getY() - r.getY());
    r.removeFromTop (6);
    auto to = r.removeFromTop (26);
    recordLabel.setBounds (to.removeFromLeft (60));
    recordBox.setBounds (to);
    r.removeFromTop (6);
    recordFedBy.setBounds (r.removeFromTop (44));
    recordStatus.setBounds (r.removeFromTop (44));
}

} // namespace ui
