#include "TapePanel.h"

namespace ui
{
namespace
{
constexpr double skipSeconds = 5.0;

juce::String clockText (double seconds)
{
    const int s = juce::jmax (0, (int) seconds);
    return juce::String::formatted ("%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
}

juce::Path triangle (juce::Rectangle<float> r, bool right)
{
    juce::Path p;
    if (right)
        p.addTriangle (r.getTopLeft(), r.getBottomLeft(), { r.getRight(), r.getCentreY() });
    else
        p.addTriangle (r.getTopRight(), r.getBottomRight(), { r.getX(), r.getCentreY() });
    return p;
}
}

TransportButton::TransportButton (Icon i, const juce::String& name, const juce::String& tip)
    : Button (name), icon (i)
{
    setTooltip (tip);
}

void TransportButton::setIcon (Icon i)
{
    if (icon != i)
    {
        icon = i;
        repaint();
    }
}

void TransportButton::setLit (bool on)
{
    if (lit != on)
    {
        lit = on;
        repaint();
    }
}

void TransportButton::paintButton (juce::Graphics& g, bool over, bool down)
{
    const bool isRecord = icon == Icon::record;
    const auto onColour = isRecord ? colours::rec : colours::accent;
    auto back = lit ? onColour : colours::slot;
    if (! isEnabled())
        back = back.withMultipliedAlpha (0.5f);
    else if (down)
        back = back.brighter (0.15f);
    else if (over)
        back = back.brighter (0.07f);
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (back);
    g.fillRoundedRectangle (r, 3.0f);
    g.setColour (juce::Colours::black.withAlpha (0.45f));
    g.drawRoundedRectangle (r, 3.0f, 1.0f);

    const auto c = r.withSizeKeepingCentre (12.0f, 12.0f);
    g.setColour (lit ? juce::Colours::black
                     : (isRecord ? colours::rec : colours::text).withMultipliedAlpha (isEnabled() ? 1.0f : 0.35f));
    switch (icon)
    {
        case Icon::toStart:
            g.fillRect (c.withWidth (2.5f));
            g.fillPath (triangle (c.withTrimmedLeft (3.5f), false));
            break;
        case Icon::rewind:
            g.fillPath (triangle (c.withWidth (7.0f).translated (-1.0f, 0.0f), false));
            g.fillPath (triangle (c.withTrimmedLeft (5.0f).translated (1.0f, 0.0f), false));
            break;
        case Icon::forward:
            g.fillPath (triangle (c.withWidth (7.0f).translated (-1.0f, 0.0f), true));
            g.fillPath (triangle (c.withTrimmedLeft (5.0f).translated (1.0f, 0.0f), true));
            break;
        case Icon::play:
            if (pauseShown)
            {
                g.fillRect (c.withWidth (4.0f).translated (1.0f, 0.0f));
                g.fillRect (c.withLeft (c.getRight() - 4.0f).translated (-1.0f, 0.0f));
            }
            else
            {
                g.fillPath (triangle (c.withTrimmedLeft (1.0f), true));
            }
            break;
        case Icon::stop: g.fillRect (c.reduced (1.0f)); break;
        case Icon::record: g.fillEllipse (c); break;
        case Icon::eject:
        {
            juce::Path p;
            p.addTriangle ({ c.getCentreX(), c.getY() }, { c.getX(), c.getY() + 7.0f }, { c.getRight(), c.getY() + 7.0f });
            g.fillPath (p);
            g.fillRect (c.withTop (c.getBottom() - 3.0f));
            break;
        }
    }
}

TapePanel::TapePanel (TapeDeck& d)
    : deck (d),
      toStart (TransportButton::Icon::toStart, "Back to start", "Back to the start"),
      rewind (TransportButton::Icon::rewind, "Rewind", "Back 5 seconds (hold to keep going)"),
      playButton (TransportButton::Icon::play, "Play", "Play / pause the tape"),
      forward (TransportButton::Icon::forward, "Forward", "Ahead 5 seconds (hold to keep going)"),
      stopButton (TransportButton::Icon::stop, "Stop", "Stop (and save the recording)"),
      recordButton (TransportButton::Icon::record, "Record", "Record the record bus to a new WAV file. Click again to stop."),
      ejectButton (TransportButton::Icon::eject, "Load", "Choose an audio file to play (or drop one on the deck)")
{
    for (auto* b : { &toStart, &rewind, &playButton, &forward, &stopButton, &recordButton, &ejectButton })
        addAndMakeVisible (*b);

    toStart.onClick = [this] { deck.seek (0.0); };
    rewind.onClick = [this] { deck.seek (deck.getPosition() - skipSeconds); };
    forward.onClick = [this] { deck.seek (juce::jmin (deck.getPosition() + skipSeconds, deck.getLength())); };
    rewind.setRepeatSpeed (350, 120);
    forward.setRepeatSpeed (350, 120);
    playButton.onClick = [this] { togglePlay(); };
    recordButton.onClick = [this] { toggleRecord(); };
    ejectButton.onClick = [this] { chooseFile(); };
    stopButton.onClick = [this] {
        if (deck.isRecording())
            toggleRecord();
        else
            deck.stop();
        updateButtons();
    };

    title.setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
    title.setMinimumHorizontalScale (0.75f);
    title.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (title);
    time.setFont (juce::Font (juce::FontOptions (12.0f)));
    time.setJustificationType (juce::Justification::centredRight);
    time.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (time);

    position.setSliderStyle (juce::Slider::LinearHorizontal);
    position.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    position.setRange (0.0, 1.0);
    position.setScrollWheelEnabled (false);
    position.setTitle ("Tape position");
    position.onValueChange = [this] { deck.seek (position.getValue() * deck.getLength()); };
    addAndMakeVisible (position);

    playsTo.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
    playsTo.setColour (juce::Label::textColourId, colours::dim);
    playsTo.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (playsTo);

    setupToggle (toMonitor, colours::accent);
    setupToggle (toRecord, colours::rec);
    toMonitor.setTooltip ("Play the tape into the monitor (what you hear)");
    toRecord.setTooltip ("Play the tape into the record bus, so apps recording from it get the tape too");
    toMonitor.onClick = [this] { deck.toMonitor = toMonitor.getToggleState(); if (onChanged) onChanged(); };
    toRecord.onClick = [this] { deck.toRecord = toRecord.getToggleState(); if (onChanged) onChanged(); };
    addAndMakeVisible (toMonitor);
    addAndMakeVisible (toRecord);

    level.setSliderStyle (juce::Slider::LinearBar);
    level.setSliderSnapsToMousePosition (false);
    level.setRange (TapeDeck::minDb, TapeDeck::maxDb, 0.1);
    level.setSkewFactorFromMidPoint (-12.0);
    level.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    level.setDoubleClickReturnValue (true, 0.0);
    level.setColour (juce::Slider::trackColourId, colours::accent.darker (0.3f));
    level.textFromValueFunction = [] (double v) { return v > TapeDeck::minDb ? dbText (v) + " dB" : juce::String ("off"); };
    level.setTooltip ("Playback level. Double-click for 0 dB. It doesn't change what gets recorded.");
    level.onValueChange = [this] { deck.levelDb = (float) level.getValue(); if (onChanged) onChanged(); };
    addAndMakeVisible (level);

    refreshControls();
    updateButtons();
}

void TapePanel::refreshControls()
{
    toMonitor.setToggleState (deck.toMonitor.load(), juce::dontSendNotification);
    toRecord.setToggleState (deck.toRecord.load(), juce::dontSendNotification);
    level.setValue (deck.levelDb.load(), juce::dontSendNotification);
}

void TapePanel::say (const juce::String& text)
{
    message = text;
    messageTicks = 30 * 5;
    updateButtons();
}

void TapePanel::toggleRecord()
{
    messageTicks = 0;
    if (deck.isRecording())
    {
        const bool lost = deck.lostAudio();
        deck.stopRecording();
        if (onTapeChanged)
            onTapeChanged();
        if (lost)
            say ("Saved, but the disk couldn't keep up: there are gaps");
        else if (! deck.hasTape())
            say ("Nothing was recorded");
    }
    else if (isEngineRunning && ! isEngineRunning())
    {
        say ("Turn Power on to record");
    }
    else
    {
        juce::String error;
        if (! deck.startRecording (error))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Couldn't start recording", error, "OK", this);
    }
    updateButtons();
    repaint();
}

void TapePanel::togglePlay()
{
    messageTicks = 0;
    if (deck.isRecording())
        return;
    if (deck.isPlaying())
        deck.pause();
    else if (! deck.hasTape())
        chooseFile();
    else if (isEngineRunning && ! isEngineRunning())
        say ("Turn Power on to play");
    else
        deck.play();
    updateButtons();
}

void TapePanel::chooseFile()
{
    if (deck.isRecording())
        return;
    auto start = deck.getFile().existsAsFile() ? deck.getFile() : TapeDeck::outputRoot();
    if (! start.exists())
        start = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Load a tape", start, deck.wildcard());
    juce::Component::SafePointer<TapePanel> safe (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe] (const juce::FileChooser& c) {
                              if (safe != nullptr && c.getResult().existsAsFile())
                                  safe->loadFile (c.getResult());
                          });
}

void TapePanel::loadFile (const juce::File& f)
{
    messageTicks = 0;
    juce::String error;
    if (! deck.load (f, error))
        say (error);
    else if (onTapeChanged)
        onTapeChanged();
    updateButtons();
    repaint();
}

void TapePanel::filesDropped (const juce::StringArray& files, int, int)
{
    dragOver = false;
    if (! files.isEmpty())
        loadFile (juce::File (files[0]));
    repaint();
}

void TapePanel::showTapeMenu()
{
    const auto file = deck.getFile();
    juce::PopupMenu menu;
    if (file != juce::File())
        menu.addSectionHeader (file.getFileName());
    menu.addItem (1, "Load a tape...", ! deck.isRecording());
    menu.addItem (2, "Show this file", file.existsAsFile());
    menu.addItem (3, "Show recordings folder");
    menu.addSeparator();
    menu.addItem (4, "Eject", deck.hasTape());
    juce::Component::SafePointer<TapePanel> safe (this);
    menu.showMenuAsync (juce::PopupMenu::Options().withMousePosition(), [safe, file] (int result) {
        if (safe == nullptr)
            return;
        if (result == 1)
            safe->chooseFile();
        else if (result == 2)
            file.revealToUser();
        else if (result == 3)
        {
            TapeDeck::outputRoot().createDirectory();
            TapeDeck::outputRoot().revealToUser();
        }
        else if (result == 4)
        {
            safe->deck.eject();
            if (safe->onTapeChanged)
                safe->onTapeChanged();
            safe->updateButtons();
            safe->repaint();
        }
    });
}

void TapePanel::mouseUp (const juce::MouseEvent& e)
{
    if (cassette.contains (e.getPosition()) && e.mouseWasClicked())
        showTapeMenu();
}

void TapePanel::mouseMove (const juce::MouseEvent& e)
{
    setMouseCursor (cassette.contains (e.getPosition()) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
}

void TapePanel::updateButtons()
{
    const bool rec = deck.isRecording(), tape = deck.hasTape(), playing = deck.isPlaying();
    for (auto* b : { &toStart, &rewind, &forward })
        b->setEnabled (tape);
    playButton.setEnabled (! rec);
    ejectButton.setEnabled (! rec);
    stopButton.setEnabled (rec || tape);
    position.setEnabled (tape);
    recordButton.setLit (rec);
    playButton.setLit (playing);
    if (playButton.pauseShown != playing)
    {
        playButton.pauseShown = playing;
        playButton.repaint();
    }

    const bool silent = rec && deck.getSilentTime() > 2.0;
    juce::String text;
    if (messageTicks > 0)
        text = message;
    else if (rec && deck.lostAudio())
        text = "Recording, but the disk can't keep up";
    else if (silent)
        text = "Silent: turn on a REC button";
    else if (rec)
        text = "Recording: " + deck.getFile().getFileNameWithoutExtension();
    else if (tape)
        text = deck.getFile().getFileNameWithoutExtension();
    else
        text = "No tape";
    title.setText (text, juce::dontSendNotification);
    title.setColour (juce::Label::textColourId, messageTicks > 0 || silent ? colours::solo : (rec ? colours::rec : (tape ? colours::text : colours::dim)));

    const double pos = deck.getPosition(), len = deck.getLength();
    time.setText (rec || ! tape ? clockText (pos) : clockText (pos) + " / " + clockText (len), juce::dontSendNotification);
    if (! position.isMouseButtonDown())
        position.setValue (tape && len > 0.0 ? pos / len : 0.0, juce::dontSendNotification);
}

void TapePanel::tick()
{
    if (messageTicks > 0)
        --messageTicks;
    if (++ticks % 30 == 0 && ! deck.checkDiskSpace())
    {
        if (onTapeChanged)
            onTapeChanged();
        say ("Stopped and saved: the disk is almost full");
    }

    const bool running = isEngineRunning == nullptr || isEngineRunning();
    if (running && (deck.isRecording() || deck.isPlaying()))
    {
        reelAngle = std::fmod (reelAngle + 0.09f, juce::MathConstants<float>::twoPi);
        repaint (cassette);
    }
    updateButtons();
}

void TapePanel::paintCassette (juce::Graphics& g, juce::Rectangle<float> r)
{
    const bool rec = deck.isRecording(), tape = deck.hasTape() || rec;

    if (! tape)
    {
        g.setColour (juce::Colours::black.withAlpha (0.35f));
        g.fillRoundedRectangle (r, 6.0f);
        g.setColour (dragOver ? colours::accent : colours::stripEdge.brighter (0.2f));
        g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);
        g.setColour (colours::dim);
        g.setFont (juce::Font (juce::FontOptions (11.0f)));
        g.drawFittedText ("Press record,\nor drop a file here", r.toNearestInt().reduced (8), juce::Justification::centred, 2);
        return;
    }

    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff3b444c), r.getX(), r.getY(),
                                             juce::Colour (0xff252c32), r.getX(), r.getBottom(), false));
    g.fillRoundedRectangle (r, 6.0f);
    g.setColour (dragOver ? colours::accent : juce::Colours::black.withAlpha (0.6f));
    g.drawRoundedRectangle (r.reduced (0.5f), 6.0f, 1.0f);

    auto label = r.reduced (9.0f, 8.0f).withTrimmedBottom (r.getHeight() * 0.2f);
    g.setColour (juce::Colour (0xffd9d4c5));
    g.fillRoundedRectangle (label, 3.0f);
    const auto stripe = label.withTop (label.getBottom() - 7.0f);
    g.setColour (rec ? colours::rec : colours::accent);
    g.fillRect (stripe);
    g.setColour (juce::Colour (0xff23282c));
    g.setFont (juce::Font (juce::FontOptions (9.5f, juce::Font::bold)));
    g.drawText (deck.getFile().getFileNameWithoutExtension(), label.withHeight (15.0f).reduced (6.0f, 0.0f),
                juce::Justification::centredLeft, true);

    const auto window = label.withTrimmedTop (16.0f).withTrimmedBottom (11.0f).reduced (12.0f, 0.0f);
    g.setColour (juce::Colour (0xff14181b));
    g.fillRoundedRectangle (window, window.getHeight() * 0.5f);

    const double len = deck.getLength();
    const float done = rec ? (float) (1.0 - std::exp (-deck.getPosition() / 900.0))
                           : (len > 0.0 ? (float) juce::jlimit (0.0, 1.0, deck.getPosition() / len) : 0.0f);
    const float hub = window.getHeight() * 0.27f;
    const float small = window.getHeight() * 0.31f, big = window.getHeight() * 0.5f;
    const float cy = window.getCentreY();
    const float xs[] { window.getX() + window.getHeight() * 0.5f, window.getRight() - window.getHeight() * 0.5f };
    const float packs[] { small + (big - small) * std::sqrt (1.0f - done), small + (big - small) * std::sqrt (done) };
    for (int i = 0; i < 2; ++i)
    {
        g.setColour (juce::Colour (0xff5a4334));
        g.fillEllipse (juce::Rectangle<float> (packs[i] * 2.0f, packs[i] * 2.0f).withCentre ({ xs[i], cy }));
        g.setColour (juce::Colour (0xffe8e4d8));
        g.fillEllipse (juce::Rectangle<float> (hub * 2.0f, hub * 2.0f).withCentre ({ xs[i], cy }));
        g.setColour (juce::Colour (0xff14181b));
        for (int t = 0; t < 6; ++t)
        {
            juce::Path tooth;
            tooth.addRectangle (-1.0f, -hub * 0.95f, 2.0f, hub * 0.45f);
            g.fillPath (tooth, juce::AffineTransform::rotation (-reelAngle + (float) t * juce::MathConstants<float>::pi / 3.0f)
                                   .translated (xs[i], cy));
        }
        g.fillEllipse (juce::Rectangle<float> (hub * 0.7f, hub * 0.7f).withCentre ({ xs[i], cy }));
    }

    juce::Path foot;
    const float fy = r.getBottom() - r.getHeight() * 0.15f;
    foot.startNewSubPath (r.getX() + r.getWidth() * 0.26f, r.getBottom() - 1.0f);
    foot.lineTo (r.getX() + r.getWidth() * 0.29f, fy);
    foot.lineTo (r.getX() + r.getWidth() * 0.71f, fy);
    foot.lineTo (r.getX() + r.getWidth() * 0.74f, r.getBottom() - 1.0f);
    foot.closeSubPath();
    g.setColour (juce::Colour (0xff1b2125));
    g.fillPath (foot);
}

void TapePanel::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (2.0f, 0.0f);
    g.setColour (colours::strip.darker (0.18f));
    g.fillRoundedRectangle (r, 4.0f);
    g.setColour (dragOver ? colours::accent : colours::stripEdge);
    g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, 1.0f);
    paintCassette (g, cassette.toFloat());
}

void TapePanel::resized()
{
    auto r = getLocalBounds().reduced (12, 10);
    cassette = r.removeFromLeft (juce::jlimit (110, 172, r.getWidth() * 2 / 5));
    r.removeFromLeft (12);

    auto top = r.removeFromTop (20);
    time.setBounds (top.removeFromRight (110));
    title.setBounds (top);
    position.setBounds (r.removeFromTop (22));
    r.removeFromTop (4);

    auto row = r.removeFromTop (28);
    const int w = row.getWidth() / 7;
    for (auto* b : { &toStart, &rewind, &playButton, &forward, &stopButton, &recordButton })
        b->setBounds (row.removeFromLeft (w).reduced (1, 0));
    ejectButton.setBounds (row.reduced (1, 0));

    auto bottom = r.removeFromBottom (22);
    playsTo.setBounds (bottom.removeFromLeft (62));
    toMonitor.setBounds (bottom.removeFromLeft (44).reduced (1, 0));
    toRecord.setBounds (bottom.removeFromLeft (44).reduced (1, 0));
    bottom.removeFromLeft (6);
    level.setBounds (bottom.reduced (0, 1));
}
}
