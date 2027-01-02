#include "CastPanel.h"
#include "Strips.h"

namespace colours = ui::colours;
using State = CastTarget::State;

static const juce::String sonosId ("Sonos");

CastControl::CastControl (Tvs& t, SonosStream& s, juce::PropertiesFile& p) : sonos (s), tvs (t), settings (p)
{
    known = settings.getXmlValue ("castDevices");
    if (known == nullptr)
    {
        known = std::make_unique<juce::XmlElement> ("CAST");
        const double offset = settings.getDoubleValue ("castOffset", 0.0);
        if (const auto name = settings.getValue ("tvName"); name.isNotEmpty())
        {
            auto* tv = entry (name);
            tv->setAttribute ("location", settings.getValue ("tvLocation"));
            tv->setAttribute ("delay", juce::jmax (0.0, -offset));
            tv->setAttribute ("lag", settings.getDoubleValue ("castLagTv", -1.0));
        }
        entry (sonosId)->setAttribute ("delay", juce::jmax (0.0, offset));
        entry (sonosId)->setAttribute ("lag", settings.getDoubleValue ("castLagSonos", -1.0));
        save();
    }
    sonos.setReference (entry (sonosId)->getDoubleAttribute ("lag", -1.0));
    if (getSonosAddress().isNotEmpty())
        findSonos();
}

juce::XmlElement* CastControl::entry (const juce::String& id) const
{
    if (auto* e = known->getChildByAttribute ("id", id))
        return e;
    auto* e = known->createNewChildElement ("DEVICE");
    e->setAttribute ("id", id);
    return e;
}

void CastControl::save() { settings.setValue ("castDevices", known.get()); }

void CastControl::findTvs() { finder.search (upnp::subnetOf (getSonosAddress())); }

void CastControl::findSonos()
{
    juce::StringArray addresses;
    addresses.add (getSonosAddress());
    for (auto& r : sonos.getRooms())
        addresses.addIfNotAlreadyThere (upnp::hostOf (r.location));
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
    auto devices = finder.getDevices();
    for (auto* e : known->getChildIterator())
    {
        const auto id = e->getStringAttribute ("id"), location = e->getStringAttribute ("location");
        if (location.isEmpty() || std::any_of (devices.begin(), devices.end(), [&] (auto& d) { return d.name == id; }))
            continue;
        upnp::Device d;
        d.name = id;
        d.location = location;
        devices.push_back (d);
    }
    std::sort (devices.begin(), devices.end(), [] (auto& a, auto& b) { return a.name.compareNatural (b.name) < 0; });
    return devices;
}

bool CastControl::isTvOn (const juce::String& name) const
{
    for (size_t i = 0; i < tvs.size(); ++i)
        if (tvNames[i] == name && tvs[i].isActive())
            return true;
    return false;
}

void CastControl::setTv (const upnp::Device& d, bool on)
{
    for (size_t i = 0; i < tvs.size(); ++i)
        if (tvNames[i] == d.name && tvs[i].isActive())
        {
            if (! on)
            {
                seenTvs[i] = CastTarget::State::idle;
                tvs[i].stop();
            }
            return;
        }
    if (! on)
        return;
    for (size_t i = 0; i < tvs.size(); ++i)
        if (! tvs[i].isActive())
        {
            auto* e = entry (d.name);
            e->setAttribute ("location", d.location);
            save();
            tvNames[i] = d.name;
            tvs[i].setReference (e->getDoubleAttribute ("lag", -1.0));
            tvs[i].gain = 1.0f;
            if (e->hasAttribute ("volume"))
                volumes.setOwn (d.location, e->getIntAttribute ("volume", 100));
            tvs[i].start (d.location, d.name, 53541 + (int) i);
            return;
        }
}

void CastControl::setRoom (const juce::String& uuid, bool on)
{
    auto wanted = sonos.getWanted();
    wanted.removeString (uuid);
    if (on)
        wanted.add (uuid);
    if (wanted.isEmpty())
        seenSonos = CastTarget::State::idle;
    sonos.setRooms (wanted);
}

bool CastControl::anyActive() const
{
    return sonos.isActive() || std::any_of (tvs.begin(), tvs.end(), [] (auto& t) { return t.isActive(); });
}

void CastControl::prepareToQuit()
{
    for (auto& t : tvs)
        t.prepareToQuit();
    sonos.prepareToQuit();
}

void CastControl::stopAll()
{
    meter.cancel();
    for (size_t i = 0; i < tvs.size(); ++i)
        if (tvs[i].isActive())
        {
            seenTvs[i] = CastTarget::State::idle;
            tvs[i].stop();
        }
    if (sonos.isActive())
    {
        seenSonos = CastTarget::State::idle;
        sonos.setRooms ({});
    }
}

std::vector<CastControl::Active> CastControl::playing() const
{
    std::vector<Active> out;
    for (size_t i = 0; i < tvs.size(); ++i)
        if (tvs[i].isPulling())
            out.push_back ({ &tvs[i], tvNames[i] });
    if (sonos.isPulling())
        out.push_back ({ &sonos, sonosId });
    return out;
}

double CastControl::getDelay (const juce::String& id) const { return entry (id)->getDoubleAttribute ("delay", 0.0); }

void CastControl::setDelay (const juce::String& id, double seconds)
{
    entry (id)->setAttribute ("delay", juce::jlimit (0.0, maxDelay, seconds));
    save();
}

void CastControl::measure (const juce::String& id)
{
    note.clear();
    for (auto& a : playing())
        if (a.id == id)
        {
            measuring = id;
            meter.start (*a.target);
        }
}

juce::String CastControl::status() const
{
    if (meter.getState() == DelayMeter::State::listening)
        return "Listening for chirps from " + measuring + ". Keep the Mac near it and stay quiet.";
    if (meter.getState() == DelayMeter::State::working)
        return "Working it out...";
    juce::StringArray lines;
    if (note.isNotEmpty())
        lines.add (note);
    for (size_t i = 0; i < tvs.size(); ++i)
        if (tvs[i].getState() == State::connecting || tvs[i].getState() == State::waiting)
            lines.add ("Connecting to " + tvNames[i] + "...");
    if (sonos.getState() == State::connecting || sonos.getState() == State::waiting)
        lines.add ("Connecting to Sonos...");
    if (finder.isSearching() || sonos.isSearching())
        lines.add ("Looking...");
    for (auto& a : playing())
        lines.add (a.id + ": " + (a.target->isTracking() ? juce::String (juce::roundToInt (a.target->getDrift() * 1000.0)) + " ms off"
                                                         : juce::String ("checking its timing...")));
    return lines.joinIntoString ("\n");
}

void CastControl::watch (CastTarget& t, State& seen)
{
    const auto state = t.getState();
    if (state == seen)
        return;
    const auto before = seen;
    seen = state;
    if (state == State::failed || (state == State::idle && before == State::live))
    {
        const auto why = t.getError(), name = t.getName();
        if (&t == &sonos)
            sonos.setRooms ({});
        else
            t.stop();
        seen = State::idle;
        if (state == State::failed && onError)
            onError ("Couldn't cast to " + name, why);
    }
}

void CastControl::tick()
{
    for (size_t i = 0; i < tvs.size(); ++i)
        watch (tvs[i], seenTvs[i]);
    watch (sonos, seenSonos);

    for (size_t i = 0; i < tvs.size(); ++i)
        if (tvs[i].isActive())
        {
            auto* e = entry (tvNames[i]);
            const auto location = e->getStringAttribute ("location");
            if (! volumes.isRefused (location))
                continue;
            const int v = volumes.get (location);
            tvs[i].gain = (float) (v * v) / 10000.0f;
            if (e->getIntAttribute ("volume", -1) != v)
            {
                e->setAttribute ("volume", v);
                save();
            }
        }

    const auto now = playing();
    double longest = 0.0;
    for (auto& a : now)
        longest = juce::jmax (longest, getDelay (a.id));
    const bool mac = isMacMuted != nullptr && ! isMacMuted();
    if (mac)
        longest = juce::jmax (longest, getDelay (macId));
    for (auto& a : now)
        a.target->hold = longest - getDelay (a.id);
    if (onMacHold)
        onMacHold (mac ? longest - getDelay (macId) : 0.0);

    meter.tick();
    if (meter.getState() == DelayMeter::State::failed)
    {
        note = meter.getError();
        meter.clear();
    }
    else if (meter.getState() == DelayMeter::State::done)
    {
        for (auto& a : now)
            if (a.id == measuring)
            {
                entry (a.id)->setAttribute ("lag", a.target->getLag());
                a.target->setReference (a.target->getLag());
            }
        setDelay (measuring, meter.getDelay());
        note = measuring + " measured: " + juce::String (meter.getDelay(), 2) + " s late.";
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

CastPanel::DelayRow::DelayRow()
{
    name.setColour (juce::Label::textColourId, colours::text);
    name.setMinimumHorizontalScale (0.7f);
    delay.setSliderStyle (juce::Slider::LinearBar);
    delay.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    delay.setRange (0.0, CastControl::maxDelay, 0.01);
    delay.setNumDecimalPlacesToDisplay (2);
    delay.setTextValueSuffix (" s");
    delay.setColour (juce::Slider::trackColourId, colours::accent.withAlpha (0.45f));
    measure.setTooltip ("Put the Mac near this one, then click. It plays three chirps and times them with the mic.");
    addAndMakeVisible (name);
    addAndMakeVisible (delay);
    addAndMakeVisible (measure);
}

void CastPanel::DelayRow::resized()
{
    auto r = getLocalBounds();
    measure.setBounds (r.removeFromRight (76).reduced (0, 2));
    r.removeFromRight (6);
    delay.setBounds (r.removeFromRight (150).reduced (0, 3));
    name.setBounds (r);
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
    for (auto* b : { &findTv, &findSonos, &sonosAddress })
        addAndMakeVisible (b);

    muteMac.setToggleState (macMuted(), juce::dontSendNotification);
    muteMac.onClick = [this, setMac] { setMac (muteMac.getToggleState()); };
    addAndMakeVisible (muteMac);
    syncVolumes.setToggleState (cast.areVolumesSynced(), juce::dontSendNotification);
    syncVolumes.setTooltip ("Moving one volume moves every ticked TV and room by the same amount");
    syncVolumes.onClick = [this] { cast.setVolumesSynced (syncVolumes.getToggleState()); };
    addAndMakeVisible (syncVolumes);

    setSize (420, 460);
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
    k << "|";
    for (auto& a : cast.playing())
        k << a.id << ";";
    k << (int) macMuted();
    return k;
}

void CastPanel::setUpVolume (Row& row, const juce::String& location)
{
    row.location = location;
    row.volume.onDragStart = [this, location] {
        volumesAtDrag.clear();
        const auto rows = activeRows();
        if (cast.areVolumesSynced() && std::any_of (rows.begin(), rows.end(), [&] (auto* r) { return r->location == location; }))
            for (auto* r : rows)
                if (const int v = cast.volumes.get (r->location); v >= 0)
                    volumesAtDrag[r->location] = v;
    };
    row.volume.onDragEnd = [this] { volumesAtDrag.clear(); };
    row.volume.onValueChange = [this, location, slider = &row.volume] {
        const int v = juce::roundToInt (slider->getValue());
        cast.volumes.set (location, v);
        if (const auto start = volumesAtDrag.find (location); start != volumesAtDrag.end())
            for (auto& [other, before] : volumesAtDrag)
                if (other != location)
                    cast.volumes.set (other, before + v - start->second);
    };
    cast.volumes.request (location);
    addAndMakeVisible (row);
}

std::vector<CastPanel::Row*> CastPanel::activeRows() const
{
    std::vector<Row*> out;
    const auto wanted = cast.sonos.getWanted();
    for (auto& r : tvRows)
        if (cast.isTvOn (r->id))
            out.push_back (r.get());
    for (auto& r : roomRows)
        if (wanted.contains (r->id))
            out.push_back (r.get());
    return out;
}

void CastPanel::rebuild()
{
    shownKey = layoutKey();
    tvRows.clear();
    roomRows.clear();
    delayRows.clear();
    for (auto& d : cast.tvChoices())
    {
        auto row = std::make_unique<Row>();
        row->on.setButtonText (d.name);
        row->id = d.name;
        row->on.onClick = [this, d, button = &row->on] { cast.setTv (d, button->getToggleState()); };
        setUpVolume (*row, d.location);
        tvRows.push_back (std::move (row));
    }
    for (auto& r : cast.sonos.getRooms())
    {
        auto row = std::make_unique<Row>();
        row->id = r.uuid;
        row->on.setButtonText (r.name);
        row->on.onClick = [this, id = r.uuid, button = &row->on] { cast.setRoom (id, button->getToggleState()); };
        setUpVolume (*row, r.location);
        roomRows.push_back (std::move (row));
    }
    juce::StringArray ids;
    for (auto& a : cast.playing())
        ids.add (a.id);
    if (! ids.isEmpty() && ! macMuted())
        ids.add (CastControl::macId);
    for (auto& id : ids)
    {
        auto row = std::make_unique<DelayRow>();
        row->id = id;
        row->name.setText (id, juce::dontSendNotification);
        row->delay.setValue (cast.getDelay (id), juce::dontSendNotification);
        row->delay.onValueChange = [this, id, slider = &row->delay] { cast.setDelay (id, slider->getValue()); };
        row->measure.onClick = [this, id] { cast.measure (id); };
        row->measure.setVisible (id != CastControl::macId);
        addAndMakeVisible (*row);
        delayRows.push_back (std::move (row));
    }
    const int rows = (int) tvRows.size() + (int) roomRows.size() + (int) delayRows.size();
    setSize (420, 330 + rows * 28 + (int) delayRows.size() * 16);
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
    if (++ticks % 30 == 0 && ! isMouseButtonDown (true))
        for (auto* r : activeRows())
            cast.volumes.request (r->location);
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
        refresh (*r, cast.isTvOn (r->id));
    for (auto& r : roomRows)
        refresh (*r, wanted.contains (r->id));

    findTv.setEnabled (! cast.isFindingTvs());
    findSonos.setEnabled (! cast.sonos.isSearching());
    const bool free = cast.meter.getState() == DelayMeter::State::idle;
    for (auto& r : delayRows)
    {
        r->measure.setEnabled (free);
        if (! r->delay.isMouseButtonDown())
            r->delay.setValue (cast.getDelay (r->id), juce::dontSendNotification);
    }
    delayText.setText (delayRows.empty() ? "Start casting, then measure each one or drag by ear."
                                         : "Sounds late? Drag it right. Sounds early? Drag it left.",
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
    for (auto& row : delayRows)
        row->setBounds (r.removeFromTop (28));
    r.removeFromTop (12);
    auto toggles = r.removeFromTop (26);
    syncVolumes.setBounds (toggles.removeFromRight (130));
    muteMac.setBounds (toggles);
    r.removeFromTop (6);
    statusText.setBounds (r);
}
