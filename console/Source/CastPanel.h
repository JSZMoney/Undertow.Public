#pragma once

#include <JuceHeader.h>
#include "DelayMeter.h"
#include "SonosStream.h"
#include "TvStream.h"

class CastControl final
{
public:
    CastControl (TvStream&, SonosStream&, juce::PropertiesFile&);

    void tick();
    void stopAll();
    bool anyActive() const { return tv.isActive() || sonos.isActive(); }
    bool anyLive() const { return tv.isPulling() || sonos.isPulling(); }

    void findTvs() { tv.search(); }
    void findSonos();
    void setSonosAddress (const juce::String&);
    juce::String getSonosAddress() const { return settings.getValue ("sonosAddress"); }

    void startTv (const upnp::Device&);
    std::vector<upnp::Device> tvChoices() const;
    void setRoom (const juce::String& uuid, bool on);

    double getOffset() const { return offset; }
    void setOffset (double seconds);
    void measure (bool tvSide);
    juce::String status() const;

    TvStream& tv;
    SonosStream& sonos;
    upnp::Volumes volumes;
    DelayMeter meter;
    std::function<void (const juce::String& title, const juce::String& message)> onError;

private:
    void watch (CastTarget&, CastTarget::State& seen, const juce::String& title);

    juce::PropertiesFile& settings;
    double offset = 0.0, tvDelay = -1.0, sonosDelay = -1.0;
    bool measuringTv = false;
    juce::String note;
    CastTarget::State seenTv = CastTarget::State::idle, seenSonos = CastTarget::State::idle;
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
        juce::String location, uuid;
        juce::ToggleButton on;
        juce::Slider volume;
    };

    void timerCallback() override;
    void rebuild();
    juce::String layoutKey() const;
    void setUpVolume (Row&, const juce::String& location);

    CastControl& cast;
    std::function<bool()> powered, macMuted;
    std::vector<std::unique_ptr<Row>> tvRows, roomRows;
    juce::Label tvTitle { {}, "TV" }, sonosTitle { {}, "SONOS" }, delayTitle { {}, "TIMING" }, delayText, statusText;
    juce::TextButton findTv { "Look for TVs" }, findSonos { "Look for rooms" }, sonosAddress { "Speaker IP..." };
    juce::TextButton measureTv { "Measure at TV" }, measureSonos { "Measure at Sonos" };
    juce::ToggleButton muteMac { "Mute this Mac while casting" };
    juce::Slider offset;
    std::unique_ptr<juce::AlertWindow> dialog;
    juce::String shownKey;
};
