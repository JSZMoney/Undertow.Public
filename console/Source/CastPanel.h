#pragma once

#include <JuceHeader.h>
#include "DelayMeter.h"
#include "SonosStream.h"
#include "TvStream.h"

class CastControl final
{
public:
    using Tvs = std::array<TvStream, 4>;

    struct Active
    {
        CastTarget* target;
        juce::String id;
    };

    CastControl (Tvs&, SonosStream&, juce::PropertiesFile&);

    void tick();
    void stopAll();
    bool anyActive() const;
    bool anyLive() const { return ! playing().empty(); }

    void findTvs();
    bool isFindingTvs() const { return finder.isSearching(); }
    void findSonos();
    void setSonosAddress (const juce::String&);
    juce::String getSonosAddress() const { return settings.getValue ("sonosAddress"); }

    std::vector<upnp::Device> tvChoices() const;
    void setTv (const upnp::Device&, bool on);
    bool isTvOn (const juce::String& name) const;
    void setRoom (const juce::String& uuid, bool on);

    std::vector<Active> playing() const;
    double getDelay (const juce::String& id) const;
    void setDelay (const juce::String& id, double seconds);
    bool areVolumesSynced() const { return settings.getBoolValue ("castSyncVolumes", false); }
    void setVolumesSynced (bool on) { settings.setValue ("castSyncVolumes", on); }
    void measure (const juce::String& id);
    juce::String status() const;

    SonosStream& sonos;
    upnp::Volumes volumes;
    DelayMeter meter;
    std::function<void (const juce::String& title, const juce::String& message)> onError;
    std::function<bool()> isMacMuted;
    std::function<void (double)> onMacHold;
    void prepareToQuit();

    static constexpr const char* macId = "This Mac";

    static constexpr double maxDelay = 12.0;

private:
    void watch (CastTarget&, CastTarget::State& seen);
    juce::XmlElement* entry (const juce::String& id) const;
    void save();

    Tvs& tvs;
    juce::PropertiesFile& settings;
    TvFinder finder;
    std::array<juce::String, 4> tvNames;
    std::unique_ptr<juce::XmlElement> known;
    juce::String measuring, note;
    std::array<CastTarget::State, 4> seenTvs {};
    CastTarget::State seenSonos = CastTarget::State::idle;
};

class CastPanel final : public juce::Component, private juce::Timer
{
public:
    CastPanel (CastControl&, std::function<bool()> isPowered, std::function<bool()> isMacMuted, std::function<void (bool)> muteMac);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    struct Row final : public juce::Component
    {
        Row();
        void resized() override;
        juce::String location, id;
        juce::ToggleButton on;
        juce::Slider volume;
    };

    struct DelayRow final : public juce::Component
    {
        DelayRow();
        void resized() override;
        juce::String id;
        juce::Label name;
        juce::Slider delay;
        juce::TextButton measure { "Measure" };
    };

    void timerCallback() override;
    void rebuild();
    juce::String layoutKey() const;
    void setUpVolume (Row&, const juce::String& location);
    std::vector<Row*> activeRows() const;

    CastControl& cast;
    std::function<bool()> powered, macMuted;
    std::vector<std::unique_ptr<Row>> tvRows, roomRows;
    std::vector<std::unique_ptr<DelayRow>> delayRows;
    juce::Label tvTitle { {}, "TV" }, sonosTitle { {}, "SONOS" }, delayTitle { {}, "DELAY" }, delayText, statusText;
    juce::TextButton findTv { "Look for TVs" }, findSonos { "Look for rooms" }, sonosAddress { "Speaker IP..." };
    juce::ToggleButton muteMac { "Mute this Mac while casting" }, syncVolumes { "Sync volumes" };
    std::map<juce::String, int> volumesAtDrag;
    int ticks = 0;
    std::unique_ptr<juce::AlertWindow> dialog;
    juce::String shownKey;
};
