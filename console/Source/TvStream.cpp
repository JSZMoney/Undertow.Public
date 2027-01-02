#include "TvStream.h"

using upnp::avTransport;
using upnp::escaped;

void TvStream::search()
{
    if (searching.exchange (true))
        return;
    finder.addJob ([this] {
        std::vector<upnp::Device> found;
        for (const auto& location : upnp::search ("urn:schemas-upnp-org:device:MediaRenderer:1", 4.0, quit))
        {
            upnp::Device d;
            if (! quit && found.size() < 16 && upnp::describe (location, d) && d.canPlay()
                && d.find ("ZoneGroupTopology").isEmpty())
                found.push_back (d);
        }
        {
            const juce::ScopedLock sl (lock);
            devices = std::move (found);
        }
        searching = false;
    });
}

std::vector<upnp::Device> TvStream::getDevices() const
{
    const juce::ScopedLock sl (lock);
    return devices;
}

void TvStream::start (const juce::String& location, const juce::String& name)
{
    {
        const juce::ScopedLock sl (lock);
        wantedLocation = location;
    }
    begin (name);
}

void TvStream::disconnect()
{
    juce::String ignored;
    if (current.canPlay())
        upnp::soap (current, avTransport, "Stop", "<InstanceID>0</InstanceID>", 2000, ignored);
    current = {};
}

void TvStream::connect (const std::function<bool()>& cancelled)
{
    juce::String location, localIp, problem;
    {
        const juce::ScopedLock sl (lock);
        location = wantedLocation;
    }
    const auto failed = [&] (const juce::String& why) {
        closeServer();
        if (! cancelled())
            fail (why);
    };

    upnp::Device d;
    if (! upnp::describe (location, d, &localIp) || ! d.canPlay())
        return failed ("Couldn't reach " + getName() + ". Check that it's on and on the same network as this Mac, "
                       "then look for TVs again.");
    if (! openServer (d.host, localIp, 0, Format::pcm))
        return failed ("Couldn't open a port for the stream.");
    current = d;
    setPlaying (d);
    setName (d.name);

    const juce::String id ("<InstanceID>0</InstanceID>");
    const juce::String info ("http-get:*:audio/L16;rate=44100;channels=2:DLNA.ORG_PN=LPCM;DLNA.ORG_OP=00;DLNA.ORG_CI=1;"
                             "DLNA.ORG_FLAGS=01700000000000000000000000000000");
    juce::String meta, args;
    const auto url = streamUrl ({});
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
