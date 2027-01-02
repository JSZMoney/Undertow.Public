#pragma once

#include <JuceHeader.h>

namespace upnp
{
constexpr const char* avTransport = "urn:schemas-upnp-org:service:AVTransport:1";

struct Address
{
    juce::String host, path;
    int port = 80;
};

struct Device
{
    juce::String name, location, host;
    int port = 0;
    std::map<juce::String, juce::String> controls;

    bool canPlay() const { return controls.count (avTransport) > 0; }
    juce::String find (const juce::String& servicePart) const;
};

double now();
int sendFlags (int fd);
bool sendAll (const juce::StreamingSocket&, const juce::String&);
juce::String escaped (const juce::String&);
const juce::XmlElement* findTag (const juce::XmlElement&, const juce::String& tag);
juce::String textOf (const juce::XmlElement&, const juce::String& tag);

bool describe (const juce::String& location, Device&, juce::String* localIp = nullptr);
std::unique_ptr<juce::XmlElement> soap (const Device&, const juce::String& service, const juce::String& action,
                                        const juce::String& args, int timeoutMs, juce::String& problem);
juce::StringArray search (const juce::String& target, double seconds, const std::atomic<bool>& quitting);

class Volumes final
{
public:
    Volumes() = default;
    ~Volumes() { quit = true; jobs.removeAllJobs (true, 8000); }

    void request (const juce::String& location);
    void set (const juce::String& location, int volume);
    int get (const juce::String& location) const;

private:
    void send (const juce::String& location);

    mutable juce::CriticalSection lock;
    std::map<juce::String, int> known, wanted;
    std::map<juce::String, Device> devices;
    std::atomic<bool> quit { false };
    juce::ThreadPool jobs { 1 };
};
}
