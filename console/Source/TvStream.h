#pragma once

#include "CastTarget.h"

class TvFinder final
{
public:
    TvFinder() = default;
    ~TvFinder() { quit = true; jobs.removeAllJobs (true, 15000); }

    void search (const juce::String& otherNetwork);
    bool isSearching() const { return searching.load(); }
    std::vector<upnp::Device> getDevices() const;

private:
    mutable juce::CriticalSection lock;
    std::vector<upnp::Device> devices;
    std::atomic<bool> searching { false }, quit { false };
    juce::ThreadPool jobs { 1 };
};

class TvStream final : public CastTarget
{
public:
    TvStream() = default;
    ~TvStream() override { shutdown(); }

    void start (const juce::String& location, const juce::String& name, int routerPort);

private:
    void connect (const std::function<bool()>& cancelled) override;
    void disconnect() override;

    juce::String wantedLocation;
    std::atomic<int> port { 0 };
    upnp::Device current;
    upnp::RouterPort router;
};
