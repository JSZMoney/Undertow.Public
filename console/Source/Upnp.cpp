#include "Upnp.h"

#include <arpa/inet.h>
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>

namespace upnp
{
namespace
{
constexpr size_t maxReply = 1 << 20;

bool parseUrl (const juce::String& url, Address& a)
{
    if (! url.startsWithIgnoreCase ("http://"))
        return false;
    const auto rest = url.substring (7);
    const auto authority = rest.upToFirstOccurrenceOf ("/", false, false);
    a.path = rest.containsChar ('/') ? "/" + rest.fromFirstOccurrenceOf ("/", false, false) : "/";
    a.host = authority.upToFirstOccurrenceOf (":", false, false);
    a.port = authority.containsChar (':') ? authority.fromFirstOccurrenceOf (":", false, false).getIntValue() : 80;
    return a.host.isNotEmpty() && a.port > 0 && a.port < 65536
           && ! url.containsAnyOf ("\r\n ");
}

juce::String localAddressOf (const juce::StreamingSocket& s)
{
    sockaddr_in a {};
    socklen_t size = sizeof (a);
    char text[INET_ADDRSTRLEN] {};
    if (getsockname (s.getRawSocketHandle(), reinterpret_cast<sockaddr*> (&a), &size) != 0
        || inet_ntop (AF_INET, &a.sin_addr, text, sizeof (text)) == nullptr)
        return {};
    return text;
}

juce::String unchunk (const std::string& body)
{
    std::string out;
    size_t at = 0;
    for (;;)
    {
        const auto line = body.find ("\r\n", at);
        if (line == std::string::npos)
            break;
        const auto size = std::strtoul (body.substr (at, line - at).c_str(), nullptr, 16);
        if (size == 0 || size > maxReply || line + 2 + size > body.size())
            break;
        out += body.substr (line + 2, size);
        at = line + 2 + size + 2;
    }
    return juce::String::fromUTF8 (out.data(), (int) out.size());
}

int httpRequest (const Address& a, const juce::String& method, const juce::String& headers,
                 const juce::String& body, int timeoutMs, juce::String& reply, juce::String* localIp = nullptr)
{
    juce::StreamingSocket s;
    if (! s.connect (a.host, a.port, juce::jmin (timeoutMs, 4000)))
        return 0;
    if (localIp != nullptr)
        *localIp = localAddressOf (s);

    juce::String head;
    head << method << " " << a.path << " HTTP/1.1\r\nHost: " << a.host << ":" << a.port
         << "\r\nConnection: close\r\n" << headers;
    if (method == "POST")
        head << "Content-Length: " << (int) body.getNumBytesAsUTF8() << "\r\n";
    const auto message = head + "\r\n" + body;
    if (! sendAll (s, message))
        return 0;

    juce::MemoryBlock data;
    const double deadline = now() + timeoutMs * 0.001;
    while (now() < deadline && data.getSize() < maxReply)
    {
        const int ready = s.waitUntilReady (true, 200);
        if (ready < 0)
            break;
        if (ready == 0)
            continue;
        char chunk[4096];
        const int got = s.read (chunk, sizeof (chunk), false);
        if (got <= 0)
            break;
        data.append (chunk, (size_t) got);

        const auto text = data.toString();
        const auto head1 = text.upToFirstOccurrenceOf ("\r\n\r\n", true, false);
        if (const int at = head1.indexOfIgnoreCase ("\r\nContent-Length:"); at >= 0 && head1.endsWith ("\r\n\r\n"))
            if ((int) data.getSize() >= (int) head1.getNumBytesAsUTF8() + head1.substring (at + 17).trimStart().getIntValue())
                break;
    }

    const auto text = data.toString();
    const auto replyHead = text.upToFirstOccurrenceOf ("\r\n\r\n", false, false);
    reply = text.fromFirstOccurrenceOf ("\r\n\r\n", false, false);
    if (replyHead.containsIgnoreCase ("Transfer-Encoding: chunked"))
        reply = unchunk (reply.toStdString());
    return replyHead.fromFirstOccurrenceOf (" ", false, false).getIntValue();
}

void collectServices (const juce::XmlElement& e, const Address& base, std::map<juce::String, juce::String>& out)
{
    if (e.getTagNameWithoutNamespace() == "service")
    {
        auto path = textOf (e, "controlURL");
        Address c;
        if (parseUrl (path, c))
            path = c.path;
        else if (! path.startsWithChar ('/'))
            path = base.path.upToLastOccurrenceOf ("/", true, false) + path;
        if (! path.containsAnyOf ("\r\n "))
            out.emplace (textOf (e, "serviceType"), path);
    }
    for (auto* c : e.getChildIterator())
        collectServices (*c, base, out);
}
}

juce::String subnetOf (const juce::String& ip) { return ip.upToLastOccurrenceOf (".", true, false); }
juce::String hostOf (const juce::String& location) { return location.fromFirstOccurrenceOf ("//", false, false).upToFirstOccurrenceOf ("/", false, false).upToFirstOccurrenceOf (":", false, false); }
double now() { return juce::Time::getMillisecondCounterHiRes() * 0.001; }

int sendFlags (int fd)
{
   #if JUCE_MAC
    const int one = 1;
    setsockopt (fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof (one));
    return 0;
   #else
    juce::ignoreUnused (fd);
    return MSG_NOSIGNAL;
   #endif
}

bool sendAll (const juce::StreamingSocket& s, const juce::String& text)
{
    const int fd = s.getRawSocketHandle(), flags = sendFlags (fd) | MSG_DONTWAIT;
    const auto* data = text.toRawUTF8();
    size_t left = text.getNumBytesAsUTF8();
    const double deadline = now() + 3.0;
    while (left > 0 && now() < deadline)
    {
        const auto n = send (fd, data, left, flags);
        if (n > 0)
        {
            data += n;
            left -= (size_t) n;
        }
        else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            juce::Thread::sleep (5);
        else
            return false;
    }
    return left == 0;
}

const juce::XmlElement* findTag (const juce::XmlElement& e, const juce::String& tag)
{
    if (e.getTagNameWithoutNamespace() == tag)
        return &e;
    for (auto* c : e.getChildIterator())
        if (auto* found = findTag (*c, tag))
            return found;
    return nullptr;
}

juce::String textOf (const juce::XmlElement& e, const juce::String& tag)
{
    const auto* found = findTag (e, tag);
    return found != nullptr ? found->getAllSubText().trim() : juce::String();
}

juce::String escaped (const juce::String& s)
{
    return s.replace ("&", "&amp;").replace ("<", "&lt;").replace (">", "&gt;").replace ("\"", "&quot;");
}

bool describe (const juce::String& location, Device& d, juce::String* localIp)
{
    Address a;
    juce::String reply;
    if (! parseUrl (location, a) || httpRequest (a, "GET", {}, {}, 4000, reply, localIp) != 200)
        return false;
    const auto xml = juce::parseXML (reply);
    if (xml == nullptr)
        return false;
    d = {};
    collectServices (*xml, a, d.controls);
    d.name = textOf (*xml, "friendlyName");
    if (d.name.isEmpty())
        d.name = a.host;
    d.maker = textOf (*xml, "manufacturer");
    d.location = location;
    d.host = a.host;
    d.port = a.port;
    return ! d.controls.empty();
}

juce::String Device::find (const juce::String& part) const
{
    for (auto& c : controls)
        if (c.first.contains (part))
            return c.first;
    return {};
}

std::unique_ptr<juce::XmlElement> soap (const Device& d, const juce::String& service, const juce::String& action,
                                        const juce::String& args, int timeoutMs, juce::String& problem)
{
    const auto control = d.controls.find (service);
    if (control == d.controls.end())
    {
        problem = d.name + " doesn't support this.";
        return nullptr;
    }
    juce::String body, headers, reply;
    body << "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
            "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
            "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:"
         << action << " xmlns:u=\"" << service << "\">" << args << "</u:" << action << "></s:Body></s:Envelope>";
    headers << "Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPACTION: \"" << service << "#" << action << "\"\r\n";

    Address a;
    a.host = d.host;
    a.port = d.port;
    a.path = control->second;
    const int status = httpRequest (a, "POST", headers, body, timeoutMs, reply);
    if (status == 0)
    {
        problem = d.name + " didn't answer.";
        return nullptr;
    }
    auto xml = juce::parseXML (reply);
    if (status == 200)
        return xml != nullptr ? std::move (xml) : std::make_unique<juce::XmlElement> ("ok");
    const auto code = xml != nullptr ? textOf (*xml, "errorCode") : juce::String();
    problem = d.name + " refused (" + action + ", error " + (code.isNotEmpty() ? code : juce::String (status)) + ").";
    return nullptr;
}

juce::StringArray search (const juce::String& target, double seconds, const std::atomic<bool>& quitting)
{
    std::vector<std::unique_ptr<juce::DatagramSocket>> sockets;
    for (const auto& address : juce::IPAddress::getAllAddresses (false))
    {
        const auto ip = address.toString();
        if (ip.startsWith ("127.") || ip.startsWith ("169.254.") || address.isNull())
            continue;
        auto s = std::make_unique<juce::DatagramSocket>();
        if (! s->bindToPort (0, ip))
            continue;
        in_addr from {};
        inet_pton (AF_INET, ip.toRawUTF8(), &from);
        setsockopt (s->getRawSocketHandle(), IPPROTO_IP, IP_MULTICAST_IF, &from, sizeof (from));
        sockets.push_back (std::move (s));
    }

    juce::String message;
    message << "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: "
            << target << "\r\n\r\n";

    juce::StringArray locations;
    const double end = now() + seconds;
    double resend = 0.0;
    while (! quitting && now() < end)
    {
        if (now() >= resend)
        {
            for (auto& s : sockets)
                s->write ("239.255.255.250", 1900, message.toRawUTF8(), (int) message.getNumBytesAsUTF8());
            resend = now() + 1.5;
        }
        for (auto& s : sockets)
            while (s->waitUntilReady (true, 20) == 1)
            {
                char data[4096];
                const int got = s->read (data, sizeof (data), false);
                if (got <= 0)
                    break;
                for (const auto& line : juce::StringArray::fromLines (juce::String::fromUTF8 (data, got)))
                    if (line.startsWithIgnoreCase ("location:"))
                        locations.addIfNotAlreadyThere (line.fromFirstOccurrenceOf (":", false, false).trim());
            }
        juce::Thread::sleep (20);
    }
    return locations;
}

juce::StringArray scan (const juce::String& subnet, int port, const std::atomic<bool>& quitting)
{
    juce::StringArray found;
    juce::CriticalSection foundLock;
    juce::ThreadPool pool { juce::ThreadPoolOptions{}.withNumberOfThreads (48) };
    for (int i = 1; i < 255; ++i)
        pool.addJob ([&, i] {
            juce::StreamingSocket s;
            const auto ip = subnet + juce::String (i);
            if (! quitting && s.connect (ip, port, 900))
            {
                const juce::ScopedLock sl (foundLock);
                found.add (ip);
            }
        });
    while (pool.getNumJobs() > 0)
        juce::Thread::sleep (20);
    return found;
}

juce::String RouterPort::service() const
{
    const auto s = gateway.find (":WANIPConnection:");
    return s.isNotEmpty() ? s : gateway.find (":WANPPPConnection:");
}

bool RouterPort::open (const juce::String& localIp, int port, const std::atomic<bool>& quitting, juce::String& outside, juce::String& problem)
{
    if (service().isEmpty())
        for (auto& location : search ("urn:schemas-upnp-org:device:InternetGatewayDevice:1", 3.0, quitting))
        {
            Device d;
            if (service().isEmpty() && describe (location, d))
                gateway = d;
        }
    if (service().isEmpty())
    {
        problem = "This device is on another network, and your router didn't offer to open a port. Turn on UPnP in the eero app and try again.";
        return false;
    }
    gateway.name = "The router";
    const auto reply = soap (gateway, service(), "GetExternalIPAddress", {}, 5000, problem);
    outside = reply != nullptr ? textOf (*reply, "NewExternalIPAddress") : juce::String();
    if (outside.isEmpty())
        return false;
    if (opened == port)
        return true;
    for (const int lease : { 86400, 0 })
    {
        juce::String args;
        args << "<NewRemoteHost></NewRemoteHost><NewExternalPort>" << port << "</NewExternalPort><NewProtocol>TCP</NewProtocol>"
             << "<NewInternalPort>" << port << "</NewInternalPort><NewInternalClient>" << localIp << "</NewInternalClient>"
             << "<NewEnabled>1</NewEnabled><NewPortMappingDescription>Undertow Rack</NewPortMappingDescription><NewLeaseDuration>"
             << lease << "</NewLeaseDuration>";
        if (soap (gateway, service(), "AddPortMapping", args, 8000, problem) != nullptr)
        {
            opened = port;
            return true;
        }
    }
    return false;
}

void RouterPort::close()
{
    if (opened == 0)
        return;
    juce::String args, ignored;
    args << "<NewRemoteHost></NewRemoteHost><NewExternalPort>" << opened << "</NewExternalPort><NewProtocol>TCP</NewProtocol>";
    opened = 0;
    soap (gateway, service(), "DeletePortMapping", args, 3000, ignored);
}

int Volumes::get (const juce::String& location) const
{
    const juce::ScopedLock sl (lock);
    const auto it = known.find (location);
    return it != known.end() ? it->second : -1;
}

bool Volumes::isRefused (const juce::String& location) const
{
    const juce::ScopedLock sl (lock);
    return refused.count (location) > 0;
}

void Volumes::setOwn (const juce::String& location, int volume)
{
    const juce::ScopedLock sl (lock);
    refused.insert (location);
    known[location] = juce::jlimit (0, 100, volume);
}

void Volumes::request (const juce::String& location)
{
    if (isRefused (location))
        return;
    jobs.addJob ([this, location] {
        Device d;
        juce::String problem;
        if (quit || ! describe (location, d))
            return;
        const auto reply = soap (d, d.find (":RenderingControl:"), "GetVolume",
                                 "<InstanceID>0</InstanceID><Channel>Master</Channel>", 3000, problem);
        const auto text = reply != nullptr ? textOf (*reply, "CurrentVolume") : juce::String();
        const juce::ScopedLock sl (lock);
        devices[location] = d;
        if (text.isNotEmpty() && wanted.count (location) == 0 && refused.count (location) == 0)
            known[location] = juce::jlimit (0, 100, text.getIntValue());
    });
}

void Volumes::set (const juce::String& location, int volume)
{
    const juce::ScopedLock sl (lock);
    if (refused.count (location) > 0)
    {
        known[location] = juce::jlimit (0, 100, volume);
        return;
    }
    const bool queued = wanted.count (location) > 0;
    wanted[location] = known[location] = juce::jlimit (0, 100, volume);
    if (! queued)
        jobs.addJob ([this, location] { send (location); });
}

void Volumes::send (const juce::String& location)
{
    Device d;
    int volume = 0;
    {
        const juce::ScopedLock sl (lock);
        volume = wanted[location];
        wanted.erase (location);
        d = devices[location];
    }
    juce::String problem;
    if (quit || (d.controls.empty() && ! describe (location, d)))
        return;
    const bool ok = soap (d, d.find (":RenderingControl:"), "SetVolume",
                          "<InstanceID>0</InstanceID><Channel>Master</Channel><DesiredVolume>" + juce::String (volume) + "</DesiredVolume>",
                          3000, problem) != nullptr;
    if (! ok && problem.contains ("refused"))
    {
        const juce::ScopedLock sl (lock);
        refused.insert (location);
    }
}
}
