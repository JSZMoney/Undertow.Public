#include "CastPanel.h"
#include "Strips.h"

namespace colours = ui::colours;
using State = CastTarget::State;

CastControl::CastControl (TvStream& t, SonosStream& s, juce::PropertiesFile& p) : tv (t), sonos (s), settings (p)
{
    offset = settings.getDoubleValue ("castOffset", 0.0);
    tv.setReference (settings.getDoubleValue ("castLagTv", -1.0));
    sonos.setReference (settings.getDoubleValue ("castLagSonos", -1.0));
    if (getSonosAddress().isNotEmpty())
        findSonos();
}

void CastControl::findSonos()
{
    juce::StringArray addresses;
    addresses.add (getSonosAddress());
    for (auto& r : sonos.getRooms())
        addresses.addIfNotAlreadyThere (r.location.fromFirstOccurrenceOf ("//", false, false).upToFirstOccurrenceOf (":", false, false));
    addresses.removeEmptyStrings();
    sonos.search (addresses);
}

void CastControl::setSonosAddress (const juce::String& address)
{
    settings.setValue ("sonosAddress", address.trim().retainCharacters ("0123456789."));
    findSonos();
}

std::vector<upnp::Device> CastControl::tvChoices() const
{
    auto devices = tv.getDevices();
    const auto location = settings.getValue ("tvLocation"), name = settings.getValue ("tvName");
    if (location.isNotEmpty()
        && std::none_of (devices.begin(), devices.end(), [&] (auto& d) { return d.location == location || d.name == name; }))
    {
        upnp::Device last;
        last.name = name;
        last.location = location;
        devices.insert (devices.begin(), last);
    }
    return devices;
}

void CastControl::startTv (const upnp::Device& d)
{
    settings.setValue ("tvLocation", d.location);
    settings.setValue ("tvName", d.name);
    tv.start (d.location, d.name);
}

void CastControl::setRoom (const juce::String& uuid, bool on)
{
    auto wanted = sonos.getWanted();
    wanted.removeString (uuid);
    if (on)
        wanted.add (uuid);
    sonos.setRooms (wanted);
}

void CastControl::stopAll()
{
    meter.cancel();
    if (tv.isActive())
        tv.stop();
    if (sonos.isActive())
        sonos.setRooms ({});
}

void CastControl::setOffset (double seconds)
{
    offset = juce::jlimit (-5.0, 5.0, seconds);
    settings.setValue ("castOffset", offset);
}

void CastControl::measure (bool tvSide)
{
    measuringTv = tvSide;
    note.clear();
    if (! meter.start (tvSide ? static_cast<CastTarget&> (tv) : sonos))
        return;
}

juce::String CastControl::status() const
{
    if (meter.getState() == DelayMeter::State::listening)
        return "Listening for chirps. Keep the Mac near the speaker and stay quiet.";
    if (meter.getState() == DelayMeter::State::working)
        return "Working it out...";
    if (note.isNotEmpty())
        return note;
    if (tv.getState() == State::connecting || tv.getState() == State::waiting)
        return "Connecting to " + tv.getName() + "...";
    if (sonos.getState() == State::connecting || sonos.getState() == State::waiting)
        return "Connecting to Sonos...";
    if (tv.isSearching() || sonos.isSearching())
        return "Looking...";
    if (! anyLive())
        return {};
    juce::String s ("Casting.");
    for (auto* t : { static_cast<const CastTarget*> (&tv), static_cast<const CastTarget*> (&sonos) })
        if (t->isPulling())
            s << (t == &tv ? " TV: " : " Sonos: ")
              << (t->isTracking() ? (juce::String (juce::roundToInt (t->getDrift() * 1000.0)) + " ms off.") : juce::String ("checking its timing..."));
    return s;
}

void CastControl::watch (CastTarget& t, State& seen, const juce::String& title)
{
    const auto state = t.getState();
    if (state == seen)
        return;
    const auto before = seen;
    seen = state;
    if (state == State::live)
        note.clear();
    if (state == State::failed || (state == State::idle && before == State::live))
    {
        const auto why = t.getError();
        if (&t == &sonos)
            sonos.setRooms ({});
        else
            t.stop();
        seen = State::idle;
        if (state == State::failed && onError)
            onError (title, why);
    }
}

void CastControl::tick()
{
    watch (tv, seenTv, "Couldn't cast to the TV");
    watch (sonos, seenSonos, "Couldn't cast to Sonos");

    const bool both = tv.isPulling() && sonos.isPulling();
    tv.hold = both ? juce::jmax (0.0, offset) : 0.0;
    sonos.hold = both ? juce::jmax (0.0, -offset) : 0.0;

    meter.tick();
    if (meter.getState() == DelayMeter::State::failed)
    {
        note = meter.getError();
        meter.clear();
    }
    else if (meter.getState() == DelayMeter::State::done)
    {
        (measuringTv ? tvDelay : sonosDelay) = meter.getDelay();
        auto& target = measuringTv ? static_cast<CastTarget&> (tv) : sonos;
        settings.setValue (measuringTv ? "castLagTv" : "castLagSonos", target.getLag());
        target.setReference (target.getLag());
        note = juce::String (measuringTv ? "TV" : "Sonos") + " delay: " + juce::String (meter.getDelay(), 2) + " s. ";
        if (tvDelay >= 0.0 && sonosDelay >= 0.0)
        {
            setOffset (sonosDelay - tvDelay);
            note << "Timing set.";
        }
        else
            note << (measuringTv ? "Now measure at a Sonos speaker." : "Now measure at the TV.");
        meter.clear();
    }
}

CastPanel::Row::Row()
{
    volume.setSliderStyle (juce::Slider::LinearBar);
    volume.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    volume.setRange (0.0, 100.0, 1.0);
    volume.setTextValueSuffix ("%");
    volume.setColour (juce::Slider::trackColourId, colours::accent.withAlpha (0.45f));
    addAndMakeVisible (on);
    addAndMakeVisible (volume);
}

void CastPanel::Row::resized()
{
    auto r = getLocalBounds();
    volume.setBounds (r.removeFromRight (130).reduced (0, 3));
    on.setBounds (r);
}

CastPanel::CastPanel (CastControl& c, std::function<bool()> isPowered, std::function<bool()> isMacMuted, std::function<void (bool)> setMac)
    : cast (c), powered (std::move (isPowered)), macMuted (std::move (isMacMuted))
{
    for (auto* l : { &tvTitle, &sonosTitle, &delayTitle })
    {
        l->setFont (juce::Font (juce::FontOptions (12.0f, juce::Font::bold)));
        l->setColour (juce::Label::textColourId, colours::accent);
        addAndMakeVisible (l);
    }
    for (auto* l : { &delayText, &statusText })
    {
        l->setFont (juce::Font (juce::FontOptions (12.5f)));
        l->setColour (juce::Label::textColourId, colours::dim);
        l->setMinimumHorizontalScale (1.0f);
        addAndMakeVisible (l);
    }
    statusText.setJustificationType (juce::Justification::topLeft);

    findTv.onClick = [this] { cast.findTvs(); };
    findSonos.onClick = [this] { cast.findSonos(); };
    sonosAddress.setTooltip ("If your Sonos is on another network, type one speaker's IP address (Sonos app > Settings > About My System)");
    sonosAddress.onClick = [this] {
        dialog = std::make_unique<juce::AlertWindow> ("Sonos speaker", "IP address of any one of your speakers:", juce::MessageBoxIconType::NoIcon, this);
        dialog->addTextEditor ("ip", cast.getSonosAddress());
        dialog->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        dialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        juce::Component::SafePointer<CastPanel> safe (this);
        dialog->enterModalState (true, juce::ModalCallbackFunction::create ([safe] (int result) {
            if (safe == nullptr || safe->dialog == nullptr)
                return;
            const auto text = safe->dialog->getTextEditorContents ("ip");
            juce::MessageManager::callAsync ([safe] { if (safe != nullptr) safe->dialog.reset(); });
            if (result == 1)
                safe->cast.setSonosAddress (text);
        }), false);
    };
    measureTv.setTooltip ("Put the Mac near the TV's speakers, then click. It plays three chirps.");
    measureSonos.setTooltip ("Put the Mac near a Sonos speaker that's playing, then click. It plays three chirps.");
    measureTv.onClick = [this] { cast.measure (true); };
    measureSonos.onClick = [this] { cast.measure (false); };
    for (auto* b : { &findTv, &findSonos, &sonosAddress, &measureTv, &measureSonos })
        addAndMakeVisible (b);

    offset.setSliderStyle (juce::Slider::LinearHorizontal);
    offset.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    offset.setRange (-5.0, 5.0, 0.01);
    offset.setDoubleClickReturnValue (true, 0.0);
    offset.onValueChange = [this] { cast.setOffset (offset.getValue()); };
    addAndMakeVisible (offset);

    muteMac.setToggleState (macMuted(), juce::dontSendNotification);
    muteMac.onClick = [this, setMac] { setMac (muteMac.getToggleState()); };
    addAndMakeVisible (muteMac);

    setSize (400, 460);
    rebuild();
    startTimerHz (10);
}

juce::String CastPanel::layoutKey() const
{
    juce::String k;
    for (auto& d : cast.tvChoices())
        k << d.location << d.name << ";";
    k << "|";
    for (auto& r : cast.sonos.getRooms())
        k << r.uuid << r.name << r.location << ";";
    return k;
}

void CastPanel::setUpVolume (Row& row, const juce::String& location)
{
    row.location = location;
    row.volume.onValueChange = [this, location, slider = &row.volume] { cast.volumes.set (location, juce::roundToInt (slider->getValue())); };
    cast.volumes.request (location);
    addAndMakeVisible (row);
}

void CastPanel::rebuild()
{
    shownKey = layoutKey();
    tvRows.clear();
    roomRows.clear();
    for (auto& d : cast.tvChoices())
    {
        auto row = std::make_unique<Row>();
        row->on.setButtonText (d.name);
        row->on.onClick = [this, d, button = &row->on] {
            if (button->getToggleState())
                cast.startTv (d);
            else
                cast.tv.stop();
        };
        setUpVolume (*row, d.location);
        tvRows.push_back (std::move (row));
    }
    for (auto& r : cast.sonos.getRooms())
    {
        auto row = std::make_unique<Row>();
        row->uuid = r.uuid;
        row->on.setButtonText (r.name);
        row->on.onClick = [this, id = r.uuid, button = &row->on] { cast.setRoom (id, button->getToggleState()); };
        setUpVolume (*row, r.location);
        roomRows.push_back (std::move (row));
    }
    const int rows = (int) tvRows.size() + (int) roomRows.size();
    setSize (400, 348 + rows * 28);
    resized();
    timerCallback();
}

void CastPanel::timerCallback()
{
    if (layoutKey() != shownKey)
    {
        rebuild();
        return;
    }
    const bool power = powered();
    const auto wanted = cast.sonos.getWanted();
    const auto refresh = [&] (Row& row, bool on) {
        row.on.setToggleState (on, juce::dontSendNotification);
        row.on.setEnabled (power);
        const int v = cast.volumes.get (row.location);
        row.volume.setEnabled (v >= 0);
        if (v >= 0 && ! row.volume.isMouseButtonDown())
            row.volume.setValue (v, juce::dontSendNotification);
    };
    for (auto& r : tvRows)
        refresh (*r, cast.tv.isActive() && cast.tv.getName() == r->on.getButtonText());
    for (auto& r : roomRows)
        refresh (*r, wanted.contains (r->uuid));

    findTv.setEnabled (! cast.tv.isSearching());
    findSonos.setEnabled (! cast.sonos.isSearching());
    const bool free = cast.meter.getState() == DelayMeter::State::idle;
    measureTv.setEnabled (free && cast.tv.isPulling());
    measureSonos.setEnabled (free && cast.sonos.isPulling());
    if (! offset.isMouseButtonDown())
        offset.setValue (cast.getOffset(), juce::dontSendNotification);
    const double o = cast.getOffset();
    delayText.setText (std::abs (o) < 0.005 ? juce::String ("No extra delay. Drag left to hold back Sonos, right to hold back the TV.")
                                            : juce::String (o > 0.0 ? "TV" : "Sonos") + " held back " + juce::String (std::abs (o), 2) + " s",
                       juce::dontSendNotification);
    statusText.setText (power ? cast.status() : "Turn POWER on to cast.", juce::dontSendNotification);
}

void CastPanel::paint (juce::Graphics& g) { g.fillAll (colours::background); }

void CastPanel::resized()
{
    auto r = getLocalBounds().reduced (16, 12);
    const auto header = [&] (juce::Label& title, std::initializer_list<juce::TextButton*> buttons) {
        auto line = r.removeFromTop (26);
        for (auto* b : buttons)
        {
            b->setBounds (line.removeFromRight (112));
            line.removeFromRight (6);
        }
        title.setBounds (line);
        r.removeFromTop (4);
    };
    header (tvTitle, { &findTv });
    for (auto& row : tvRows)
        row->setBounds (r.removeFromTop (28));
    r.removeFromTop (14);
    header (sonosTitle, { &findSonos, &sonosAddress });
    for (auto& row : roomRows)
        row->setBounds (r.removeFromTop (28));
    r.removeFromTop (14);
    header (delayTitle, {});
    delayText.setBounds (r.removeFromTop (22));
    offset.setBounds (r.removeFromTop (28));
    r.removeFromTop (6);
    auto line = r.removeFromTop (28);
    measureTv.setBounds (line.removeFromLeft (line.getWidth() / 2 - 4));
    line.removeFromLeft (8);
    measureSonos.setBounds (line);
    r.removeFromTop (12);
    muteMac.setBounds (r.removeFromTop (26));
    r.removeFromTop (6);
    statusText.setBounds (r);
}
