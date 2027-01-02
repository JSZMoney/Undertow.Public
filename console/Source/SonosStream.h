#pragma once

#include "CastTarget.h"

class SonosStream final : public CastTarget
{
public:
    struct Room
    {
        juce::String uuid, name, location;
    };

    SonosStream() = default;
    ~SonosStream() override { shutdown(); }

    void search (const juce::StringArray& addresses);
    bool isSearching() const { return searching.load(); }
    std::vector<Room> getRooms() const;

    void setRooms (const juce::StringArray& uuids);
    juce::StringArray getWanted() const;

private:
    struct Group
    {
        juce::String lead;
        std::vector<Room> members;
    };

    static std::vector<Group> readGroups (const upnp::Device&);
    static bool command (const Room&, const juce::String& action, const juce::String& args, juce::String& problem);
    static void silence (const Room&);
    static bool isBusy (const Room&);
    bool isStillOurs() const;
    static bool leave (const Room&, juce::String& problem);
    static bool join (const Room&, const juce::String& lead, juce::String& problem);

    void connect (const std::function<bool()>& cancelled) override;
    void disconnect() override;
    bool arrange (const upnp::Device&, const Room& lead, const std::vector<Room>& others, juce::String& problem);
    void restore();
    std::vector<Room> wantedRooms() const;

    static constexpr int routerPort = 53535;

    std::vector<Room> rooms;
    juce::StringArray wanted;
    std::atomic<bool> searching { false };

    upnp::Device current;
    upnp::RouterPort router;
    Room leadRoom;
    std::vector<Group> original;
    juce::StringArray touched;
    juce::String ourUrl;
};
