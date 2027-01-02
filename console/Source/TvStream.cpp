#include "TvStream.h"

using upnp::avTransport;
using upnp::escaped;

void TvFinder::search (const juce::String& otherNetwork)
{
    if (searching.exchange (true))
        return;
    jobs.addJob ([this, otherNetwork] {
        auto locations = upnp::search ("urn:schemas-upnp-org:device:MediaRenderer:1", 4.0, quit);
        if (otherNetwork.isNotEmpty())
            for (auto& ip : upnp::scan (otherNetwork, 9197, quit))
                locations.addIfNotAlreadyThere ("http://" + ip + ":9197/dmr");
        std::vector<upnp::Device> found;
        for (const auto& location : locations)
        {
            upnp::Device d;
            if (! quit && found.size() < 16 && upnp::describe (location, d) && d.canPlay()
                && d.find ("ZoneGroupTopology").isEmpty()
                && std::none_of (found.begin(), found.end(), [&] (auto& f) { return f.host == d.host; }))
                found.push_back (d);
        }
        {
            const juce::ScopedLock sl (lock);
            devices = std::move (found);
        }
        searching = false;
    });
}

std::vector<upnp::Device> TvFinder::getDevices() const
{
    const juce::ScopedLock sl (lock);
    return devices;
}

void TvStream::start (const juce::String& location, const juce::String& name, int routerPort)
{
    {
        const juce::ScopedLock sl (lock);
        wantedLocation = location;
    }
    port = routerPort;
    begin (name);
}

void TvStream::disconnect()
{
    juce::String ignored;
    if (current.canPlay())
        upnp::soap (current, avTransport, "Stop", "<InstanceID>0</InstanceID>", 2000, ignored);
    current = {};
    router.close();
}

void TvStream::connect (const std::function<bool()>& cancelled)
{
    juce::String location, localIp, outside, problem;
    {
        const juce::ScopedLock sl (lock);
        location = wantedLocation;
    }
    const auto failed = [&] (const juce::String& why) {
        closeServer();
        router.close();
        if (! cancelled())
            fail (why);
    };

    upnp::Device d;
    if (! upnp::describe (location, d, &localIp) || ! d.canPlay())
        return failed ("Couldn't reach " + getName() + ". Check that it's on, then look for TVs again.");
    const bool across = upnp::subnetOf (d.host) != upnp::subnetOf (localIp);
    if (across && ! router.open (localIp, port, quit, outside, problem))
        return failed (problem);
    const auto format = d.maker.containsIgnoreCase ("Samsung") ? Format::wav : Format::pcm;
    if (! openServer (across ? juce::String() : d.host, localIp, across ? port.load() : 0, format))
        return failed ("Couldn't open a port for the stream.");
    current = d;
    setPlaying (d);
    setName (d.name);

    const juce::String id ("<InstanceID>0</InstanceID>");
    const auto info = format == Format::wav
        ? juce::String ("http-get:*:audio/wav:DLNA.ORG_OP=00;DLNA.ORG_CI=1;DLNA.ORG_FLAGS=01700000000000000000000000000000")
        : juce::String ("http-get:*:audio/L16;rate=44100;channels=2:DLNA.ORG_PN=LPCM;DLNA.ORG_OP=00;DLNA.ORG_CI=1;"
                        "DLNA.ORG_FLAGS=01700000000000000000000000000000");
    juce::String meta, args;
    const auto url = streamUrl (across ? outside : juce::String());
    meta << "<DIDL-Lite xmlns=\"urn:schemas-upnp-org:metadata-1-0/DIDL-Lite/\" "
            "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:upnp=\"urn:schemas-upnp-org:metadata-1-0/upnp/\">"
            "<item id=\"0\" parentID=\"-1\" restricted=\"1\"><dc:title>Undertow Rack</dc:title>"
            "<upnp:class>object.item.audioItem.musicTrack</upnp:class><res protocolInfo=\""
         << info << "\">" << escaped (url) << "</res></item></DIDL-Lite>";
    args << id << "<CurrentURI>" << escaped (url) << "</CurrentURI><CurrentURIMetaData>" << escaped (meta) << "</CurrentURIMetaData>";

    upnp::soap (d, avTransport, "Stop", id, 3000, problem);
    if (cancelled())
        return;
    if (upnp::soap (d, avTransport, "SetAVTransportURI", args, 30000, problem) == nullptr)
        return failed (problem);
    if (cancelled())
        return;
    if (upnp::soap (d, avTransport, "Play", id + "<Speed>1</Speed>", 30000, problem) == nullptr)
        return failed (problem);
    accepted();
}
