#include "SonosStream.h"

using upnp::avTransport;
using upnp::escaped;

namespace
{
const juce::String instance ("<InstanceID>0</InstanceID>");

juce::String descriptionOf (const juce::String& address) { return "http://" + address + ":1400/xml/device_description.xml"; }
juce::String subnetOf (const juce::String& ip) { return ip.upToLastOccurrenceOf (".", true, false); }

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
        if (r.uuid != lead.uuid && ! isIn (others, r))
            leave (r, problem);
    bool ok = true;
    for (auto& r : others)
        if (! isIn (present, r))
            ok = join (r, lead.uuid, problem) && ok;
    return ok;
}

void SonosStream::restore()
{
    if (original.empty())
        return;
    const auto before = std::move (original);
    original.clear();
    juce::String ignored;
    std::map<juce::String, juce::String> leads;
    for (auto& g : readGroups (current))
        for (auto& m : g.members)
            leads[m.uuid] = g.lead;
    if (leads.empty())
        return;
    for (auto& g : before)
        for (auto& m : g.members)
            if (m.uuid == g.lead && leads[m.uuid] != m.uuid)
                leave (m, ignored);
    for (auto& g : before)
        for (auto& m : g.members)
            if (m.uuid != g.lead && leads[m.uuid] != g.lead)
                join (m, g.lead, ignored);
}

bool SonosStream::openRouterPort (const juce::String& localIp, juce::String& outside, juce::String& problem)
{
    if (gateway.controls.empty())
        for (auto& location : upnp::search ("urn:schemas-upnp-org:device:InternetGatewayDevice:1", 3.0, quit))
        {
            upnp::Device d;
            if (upnp::describe (location, d) && (d.find (":WANIPConnection:").isNotEmpty() || d.find (":WANPPPConnection:").isNotEmpty()))
            {
                gateway = d;
                break;
            }
        }
    auto service = gateway.find (":WANIPConnection:");
    if (service.isEmpty())
        service = gateway.find (":WANPPPConnection:");
    if (service.isEmpty())
    {
        problem = "The Sonos speakers are on another network, and your router didn't offer to open a port. Turn on UPnP in the eero app and try again.";
        return false;
    }
    gateway.name = "The router";
    const auto reply = upnp::soap (gateway, service, "GetExternalIPAddress", {}, 5000, problem);
    outside = reply != nullptr ? upnp::textOf (*reply, "NewExternalIPAddress") : juce::String();
    if (outside.isEmpty())
        return false;
    for (const int lease : { 86400, 0 })
    {
        juce::String args;
        args << "<NewRemoteHost></NewRemoteHost><NewExternalPort>" << routerPort << "</NewExternalPort><NewProtocol>TCP</NewProtocol>"
             << "<NewInternalPort>" << routerPort << "</NewInternalPort><NewInternalClient>" << localIp << "</NewInternalClient>"
             << "<NewEnabled>1</NewEnabled><NewPortMappingDescription>Undertow Rack</NewPortMappingDescription><NewLeaseDuration>"
             << lease << "</NewLeaseDuration>";
        if (upnp::soap (gateway, service, "AddPortMapping", args, 8000, problem) != nullptr)
        {
            portOpen = true;
            return true;
        }
    }
    return false;
}

void SonosStream::closeRouterPort()
{
    if (! portOpen)
        return;
    portOpen = false;
    auto service = gateway.find (":WANIPConnection:");
    if (service.isEmpty())
        service = gateway.find (":WANPPPConnection:");
    juce::String args, ignored;
    args << "<NewRemoteHost></NewRemoteHost><NewExternalPort>" << routerPort << "</NewExternalPort><NewProtocol>TCP</NewProtocol>";
    upnp::soap (gateway, service, "DeletePortMapping", args, 3000, ignored);
}

void SonosStream::disconnect()
{
    juce::String ignored;
    if (current.canPlay())
    {
        upnp::soap (current, avTransport, "Stop", instance, 3000, ignored);
        restore();
    }
    current = {};
    leadRoom = {};
    closeRouterPort();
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
    if (current.canPlay() && leadRoom.uuid != lead.uuid)
        upnp::soap (current, avTransport, "Stop", instance, 3000, problem);

    upnp::Device d;
    if (! upnp::describe (lead.location, d, &localIp) || ! d.canPlay())
        return failed ("Couldn't reach " + lead.name + ". Look for Sonos rooms again.");
    d.name = lead.name;
    if (original.empty())
        original = readGroups (d);
    current = d;
    setPlaying (d);
    leadRoom = lead;

    const bool across = subnetOf (d.host) != subnetOf (localIp);
    if (across && ! portOpen && ! openRouterPort (localIp, outside, problem))
        return failed (problem);
    if (across && outside.isEmpty())
    {
        auto service = gateway.find (":WANIPConnection:");
        if (service.isEmpty())
            service = gateway.find (":WANPPPConnection:");
        const auto reply = upnp::soap (gateway, service, "GetExternalIPAddress", {}, 5000, problem);
        outside = reply != nullptr ? upnp::textOf (*reply, "NewExternalIPAddress") : juce::String();
    }
    if (cancelled())
        return;
    if (! openServer ({}, localIp, across ? routerPort : 0, Format::wav))
        return failed ("Couldn't open a port for the stream. Is tvcast.py still running?");
    if (! arrange (d, lead, others, problem))
        return failed (problem);
    if (cancelled())
        return;

    const auto url = streamUrl (across ? outside : juce::String());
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
