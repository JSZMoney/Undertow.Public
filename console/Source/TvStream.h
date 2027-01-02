#pragma once

#include "CastTarget.h"

class TvStream final : public CastTarget
{
public:
    TvStream() = default;
    ~TvStream() override { shutdown(); }

    void search();
    bool isSearching() const { return searching.load(); }
    std::vector<upnp::Device> getDevices() const;
    void start (const juce::String& location, const juce::String& name);

private:
    void connect (const std::function<bool()>& cancelled) override;
    void disconnect() override;

    std::vector<upnp::Device> devices;
    juce::String wantedLocation;
    upnp::Device current;
    std::atomic<bool> searching { false };
};
