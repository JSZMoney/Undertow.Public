#pragma once

#include <JuceHeader.h>

class TvStream final
{
public:
    struct Device
    {
        juce::String name, location, host, control;
        int port = 0;
    };

    enum class State { idle, connecting, waiting, live, failed };

    TvStream();
    ~TvStream();

    void search();
    bool isSearching() const { return searching.load(); }
    std::vector<Device> getDevices() const;

    void start (const juce::String& location, const juce::String& name);
    void stop();

    State getState() const { return state.load(); }
    bool isActive() const;
    juce::String getName() const;
    juce::String getError() const;
    void clearError();

    std::atomic<bool> muteLocal { true };
    bool silencesLocal() const noexcept { return wanted.load (std::memory_order_relaxed) && muteLocal.load (std::memory_order_relaxed); }

    void prepare (double newRate) { rate = newRate; }
    void capture (const float* l, const float* r, int n) noexcept;

private:
    class Server;

    void runSearch();
    void runStart (const juce::String& location, int ticket);
    void runStop (int ticket);
    void fail (const juce::String&);

    static constexpr int fifoSize = 1 << 17;
    juce::AbstractFifo fifo { fifoSize };
    std::vector<float> fifoL, fifoR;
    std::atomic<double> rate { 48000.0 };
    std::atomic<bool> wanted { false };

    mutable juce::CriticalSection lock;
    std::vector<Device> devices;
    Device current;
    juce::String currentName, error;

    std::atomic<State> state { State::idle };
    std::atomic<bool> searching { false }, quitting { false };
    std::atomic<int> tickets { 0 };

    std::unique_ptr<Server> server;
    juce::ThreadPool finder { 1 }, control { 1 };

    JUCE_DECLARE_NON_COPYABLE (TvStream)
};
