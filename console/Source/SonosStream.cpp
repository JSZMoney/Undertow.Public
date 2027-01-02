#include "SonosStream.h"

using upnp::avTransport;
using upnp::escaped;

namespace
{
const juce::String instance ("<InstanceID>0</InstanceID>");

juce::String descriptionOf (const juce::String& address) { return "http://" + address + ":1400/xml/device_description.xml"; }

juce::String uriArgs (const juce::String& uri, const juce::String& meta)
{
    return instance + "<CurrentURI>" + escaped (uri) + "</CurrentURI><CurrentURIMetaData>" + escaped (meta) + "</CurrentURIMetaData>";
}
}

std::vector<SonosStream::Group> SonosStream::readGroups (const upnp::Device& d)
{
    std::vector<Group> out;
    juce::String problem;
    const auto reply = upnp::soap (d, d.find (":ZoneGroupTopology:"), "GetZoneGroupState", {}, 5000, problem);
    const auto state = reply != nullptr ? juce::parseXML (upnp::textOf (*reply, "ZoneGroupState")) : nullptr;
    const auto* groups = state != nullptr ? upnp::findTag (*state, "ZoneGroups") : nullptr;
    if (groups == nullptr)
        return out;
    for (auto* g : groups->getChildWithTagNameIterator ("ZoneGroup"))
    {
        Group group;
        group.lead = g->getStringAttribute ("Coordinator");
        for (auto* m : g->getChildWithTagNameIterator ("ZoneGroupMember"))
            if (m->getStringAttribute ("Invisible") != "1")
                group.members.push_back ({ m->getStringAttribute ("UUID"), m->getStringAttribute ("ZoneName"), m->getStringAttribute ("Location") });
        if (! group.members.empty())
            out.push_back (std::move (group));
    }
    return out;
}

void SonosStream::search (const juce::StringArray& addresses)
{
    if (searching.exchange (true))
        return;
    finder.addJob ([this, addresses] {
        std::vector<Room> found;
        const auto look = [&] (const juce::String& location) {
            upnp::Device d;
            if (! found.empty() || quit || ! upnp::describe (location, d))
                return;
            for (auto& g : readGroups (d))
                found.insert (found.end(), g.members.begin(), g.members.end());
        };
        for (auto& a : addresses)
            look (descriptionOf (a));
        if (found.empty())
            for (auto& location : upnp::search ("urn:schemas-upnp-org:device:ZonePlayer:1", 3.0, quit))
                look (location);
        std::sort (found.begin(), found.end(), [] (auto& a, auto& b) { return a.name.compareNatural (b.name) < 0; });
        if (! found.empty())
        {
            const juce::ScopedLock sl (lock);
            rooms = std::move (found);
        }
        searching = false;
    });
}

std::vector<SonosStream::Room> SonosStream::getRooms() const
{
    const juce::ScopedLock sl (lock);
    return rooms;
}

juce::StringArray SonosStream::getWanted() const
{
    const juce::ScopedLock sl (lock);
    return wanted;
}

std::vector<SonosStream::Room> SonosStream::wantedRooms() const
{
    const juce::ScopedLock sl (lock);
    std::vector<Room> out;
    for (auto& r : rooms)
        if (wanted.contains (r.uuid))
            out.push_back (r);
    return out;
}

void SonosStream::setRooms (const juce::StringArray& uuids)
{
    {
        const juce::ScopedLock sl (lock);
        wanted = uuids;
    }
    if (uuids.isEmpty())
    {
        stop();
        return;
    }
    if (getState() != State::live)
    {
        begin ("Sonos");
        return;
    }
    control.addJob ([this] {
        const auto now = wantedRooms();
        const auto lead = std::find_if (now.begin(), now.end(), [this] (auto& r) { return r.uuid == leadRoom.uuid; });
        if (quit || now.empty() || getState() != State::live)
            return;
        if (lead == now.end())
        {
            begin ("Sonos");
            return;
        }
        auto others = now;
        others.erase (others.begin() + (lead - now.begin()));
        juce::String problem;
        arrange (current, leadRoom, others, problem);
    });
}

bool SonosStream::command (const Room& room, const juce::String& action, const juce::String& args, juce::String& problem)
{
    upnp::Device d;
    if (! upnp::describe (room.location, d))
    {
        problem = "Couldn't reach " + room.name + ".";
        return false;
    }
    d.name = room.name;
    return upnp::soap (d, avTransport, action, args, 8000, problem) != nullptr;
}

void SonosStream::silence (const Room& room)
{
    juce::String ignored;
    command (room, "Stop", instance, ignored);
    command (room, "SetAVTransportURI", uriArgs ("x-rincon-queue:" + room.uuid + "#0", {}), ignored);
}

bool SonosStream::isBusy (const Room& room)
{
    upnp::Device d;
    juce::String ignored;
    if (! upnp::describe (room.location, d))
        return true;
    const auto reply = upnp::soap (d, avTransport, "GetTransportInfo", instance, 4000, ignored);
    const auto state = reply != nullptr ? upnp::textOf (*reply, "CurrentTransportState") : juce::String ("PLAYING");
    return state == "PLAYING" || state == "TRANSITIONING";
}

bool SonosStream::isStillOurs() const
{
    juce::String ignored;
    const auto reply = upnp::soap (current, avTransport, "GetMediaInfo", instance, 3000, ignored);
    return reply != nullptr && ourUrl.isNotEmpty() && upnp::textOf (*reply, "CurrentURI") == ourUrl;
}

bool SonosStream::leave (const Room& room, juce::String& problem)
{
    return command (room, "BecomeCoordinatorOfStandaloneGroup", instance, problem);
}

bool SonosStream::join (const Room& room, const juce::String& lead, juce::String& problem)
{
    return command (room, "SetAVTransportURI", uriArgs ("x-rincon:" + lead, {}), problem);
}

bool SonosStream::arrange (const upnp::Device& d, const Room& lead, const std::vector<Room>& others, juce::String& problem)
{
    const auto isIn = [] (const std::vector<Room>& list, const Room& r) {
        return std::any_of (list.begin(), list.end(), [&] (auto& x) { return x.uuid == r.uuid; });
    };
    touched.addIfNotAlreadyThere (lead.uuid);
    for (auto& o : others)
        touched.addIfNotAlreadyThere (o.uuid);
    std::vector<Room> present;
    for (auto& g : readGroups (d))
        if (isIn (g.members, lead))
        {
            if (g.lead != lead.uuid)
            {
                if (! leave (lead, problem))
                    return false;
            }
            else
                present = g.members;
        }
    for (auto& r : present)
        if (r.uuid != lead.uuid && ! isIn (others, r) && leave (r, problem))
        {
            touched.addIfNotAlreadyThere (r.uuid);
            silence (r);
        }
    bool ok = true;
    for (auto& r : others)
        if (! isIn (present, r))
            ok = join (r, lead.uuid, problem) && ok;
    return ok;
}

void SonosStream::restore()
{
    const auto before = std::move (original);
    const auto ours = touched;
    original.clear();
    touched.clear();
    juce::String ignored;

    for (auto& g : readGroups (current))
        if (g.lead == leadRoom.uuid)
            for (auto& m : g.members)
                if (m.uuid != g.lead && ours.contains (m.uuid) && leave (m, ignored))
                    silence (m);

    for (int attempt = 0; attempt < 3; ++attempt)
    {
        juce::Thread::sleep (300);
        std::map<juce::String, juce::String> leads;
        for (auto& g : readGroups (current))
            for (auto& m : g.members)
                leads[m.uuid] = g.lead;
        bool changed = false;
        for (auto& g : before)
        {
            const auto lead = std::find_if (g.members.begin(), g.members.end(), [&] (auto& m) { return m.uuid == g.lead; });
            if (lead == g.members.end() || leads[g.lead] != g.lead)
                continue;
            std::vector<Room> returning;
            for (auto& m : g.members)
                if (m.uuid != g.lead && (ours.contains (m.uuid) || ours.contains (g.lead)) && leads[m.uuid] == m.uuid && ! isBusy (m))
                    returning.push_back (m);
            if (returning.empty() || isBusy (*lead))
                continue;
            for (auto& m : returning)
                changed = join (m, g.lead, ignored) || changed;
        }
        if (! changed)
            return;
    }
}

void SonosStream::disconnect()
{
    juce::String ignored;
    if (current.canPlay() && isStillOurs())
    {
        upnp::soap (current, avTransport, "Stop", instance, 3000, ignored);
        upnp::soap (current, avTransport, "SetAVTransportURI", uriArgs ("x-rincon-queue:" + leadRoom.uuid + "#0", {}), 3000, ignored);
        restore();
    }
    original.clear();
    touched.clear();
    ourUrl.clear();
    current = {};
    leadRoom = {};
    router.close();
}

void SonosStream::connect (const std::function<bool()>& cancelled)
{
    const auto failed = [&] (const juce::String& why) {
        closeServer();
        disconnect();
        if (! cancelled())
            fail (why);
    };

    auto others = wantedRooms();
    if (others.empty())
        return failed ("Pick a room first.");
    const auto lead = others.front();
    others.erase (others.begin());

    juce::String problem, localIp, outside;
    if (current.canPlay() && leadRoom.uuid != lead.uuid && isStillOurs())
        silence (leadRoom);

    upnp::Device d;
    if (! upnp::describe (lead.location, d, &localIp) || ! d.canPlay())
        return failed ("Couldn't reach " + lead.name + ". Look for Sonos rooms again.");
    d.name = lead.name;
    if (original.empty())
        original = readGroups (d);
    current = d;
    setPlaying (d);
    leadRoom = lead;

    const bool across = upnp::subnetOf (d.host) != upnp::subnetOf (localIp);
    if (across && ! router.open (localIp, routerPort, quit, outside, problem))
        return failed (problem);
    if (cancelled())
        return;
    if (! openServer ({}, localIp, across ? routerPort : 0, Format::wav))
        return failed ("Couldn't open a port for the stream. Is tvcast.py still running?");
    for (auto& g : readGroups (d))
        for (auto& m : g.members)
            if (m.uuid == g.lead
                && (m.uuid == lead.uuid || std::any_of (others.begin(), others.end(), [&] (auto& o) { return o.uuid == m.uuid; })))
                command (m, "Stop", instance, problem);
    if (! arrange (d, lead, others, problem))
        return failed (problem);
    if (cancelled())
        return;

    const auto url = streamUrl (across ? outside : juce::String());
    ourUrl = url;
    juce::String meta;
    meta << "<DIDL-Lite xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\" "
            "xmlns:r=\"urn:schemas-rinconnetworks-com:metadata-1-0/\" xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\">"
            "<item id=\"R:0/0/0\" parentID=\"R:0/0\" restricted=\"true\"><dc:title>Undertow Rack</dc:title>"
            "<upnp:class>object.item.audioItem.audioBroadcast</upnp:class><res protocolInfo=\"http-get:*:audio/wav:*\">"
         << escaped (url) << "</res><desc id=\"cdudn\" nameSpace=\"urn:schemas-rinconnetworks-com:metadata-1-0/\">SA_RINCON65031_</desc>"
            "</item></DIDL-Lite>";
    if (upnp::soap (d, avTransport, "SetAVTransportURI", uriArgs (url, meta), 15000, problem) == nullptr)
        return failed (problem);
    if (cancelled())
        return;
    if (upnp::soap (d, avTransport, "Play", instance + "<Speed>1</Speed>", 15000, problem) == nullptr)
        return failed (problem);
    accepted();
}
