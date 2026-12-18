// macOS implementation: Core Audio process taps (macOS 14.2+) plus hardware devices.
//
// While Power is on, one private aggregate device joins:
//   - the monitor output device (the clock), optionally a record output device
//     (e.g. Serato Virtual Audio), and every input device the input channels use
//     (mic, interface, or a loopback such as BlackHole for virtual channels V1, V2...)
//   - one tap per app channel (a mixdown of that app's processes, muted while tapped),
//     plus one "all other apps" tap (everything except this app and the app channels)
// One IOProc reads every source, runs the mixer, and writes the monitor mix and the record
// mix. Turning Power off or quitting destroys the taps and the aggregate, so normal audio
// comes back. Nothing here is installed or written outside this process.

#import <AppKit/AppKit.h>
#import <CoreAudio/AudioHardware.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <Foundation/Foundation.h>

#include <libproc.h>
#include <mach/mach_time.h>
#include <unistd.h>

#include <atomic>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#include "SystemAudio.h"

namespace sysaudio
{
namespace
{
//==============================================================================
// Small property helpers
AudioObjectPropertyAddress addr (AudioObjectPropertySelector sel,
                                 AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal)
{
    return { sel, scope, kAudioObjectPropertyElementMain };
}

template <typename T>
bool getProp (AudioObjectID obj, AudioObjectPropertySelector sel, T& out,
              AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal)
{
    auto a = addr (sel, scope);
    UInt32 size = sizeof (T);
    return AudioObjectGetPropertyData (obj, &a, 0, nullptr, &size, &out) == noErr;
}

std::vector<AudioObjectID> getIDList (AudioObjectID obj, AudioObjectPropertySelector sel,
                                      AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal)
{
    auto a = addr (sel, scope);
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (obj, &a, 0, nullptr, &size) != noErr || size == 0)
        return {};
    std::vector<AudioObjectID> ids (size / sizeof (AudioObjectID));
    if (AudioObjectGetPropertyData (obj, &a, 0, nullptr, &size, ids.data()) != noErr)
        return {};
    ids.resize (size / sizeof (AudioObjectID));
    return ids;
}

NSString* getString (AudioObjectID obj, AudioObjectPropertySelector sel)
{
    CFStringRef s = nullptr;
    if (! getProp (obj, sel, s) || s == nullptr)
        return nil;
    return (__bridge_transfer NSString*) s;
}

std::string str (NSString* s) { return s != nil ? std::string (s.UTF8String) : std::string(); }

// Channels in each stream of a device, in stream order.
std::vector<int> streamChannels (AudioObjectID dev, AudioObjectPropertyScope scope)
{
    std::vector<int> result;
    if (dev == kAudioObjectUnknown)
        return result;
    auto a = addr (kAudioDevicePropertyStreamConfiguration, scope);
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize (dev, &a, 0, nullptr, &size) != noErr || size < sizeof (UInt32))
        return result;
    std::vector<UInt8> storage (size);
    auto* list = reinterpret_cast<AudioBufferList*> (storage.data());
    if (AudioObjectGetPropertyData (dev, &a, 0, nullptr, &size, list) != noErr)
        return result;
    for (UInt32 i = 0; i < list->mNumberBuffers; ++i)
        result.push_back ((int) list->mBuffers[i].mNumberChannels);
    return result;
}

int totalChannels (AudioObjectID dev, AudioObjectPropertyScope scope)
{
    int n = 0;
    for (int c : streamChannels (dev, scope))
        n += c;
    return n;
}

AudioObjectID deviceForUID (const std::string& uidString)
{
    if (uidString.empty())
        return kAudioObjectUnknown;
    NSString* uid = @(uidString.c_str());
    auto a = addr (kAudioHardwarePropertyTranslateUIDToDevice);
    CFStringRef cfUid = (__bridge CFStringRef) uid;
    AudioObjectID dev = kAudioObjectUnknown;
    UInt32 size = sizeof (dev);
    if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &a, sizeof (cfUid), &cfUid, &size, &dev) != noErr)
        return kAudioObjectUnknown;
    return dev;
}

AudioObjectID defaultDevice (AudioObjectPropertySelector sel)
{
    AudioObjectID dev = kAudioObjectUnknown;
    getProp (kAudioObjectSystemObject, sel, dev);
    return dev;
}

NSString* const aggregateUIDPrefix = @"com.undertowaudio.rack.aggregate.";

Device describeDevice (AudioObjectID dev)
{
    Device d;
    if (dev == kAudioObjectUnknown)
        return d;
    d.uid = str (getString (dev, kAudioDevicePropertyDeviceUID));
    d.name = str (getString (dev, kAudioObjectPropertyName));
    d.inputChannels = totalChannels (dev, kAudioObjectPropertyScopeInput);
    d.outputChannels = totalChannels (dev, kAudioObjectPropertyScopeOutput);
    UInt32 transport = 0;
    getProp (dev, kAudioDevicePropertyTransportType, transport);
    d.isVirtual = transport == kAudioDeviceTransportTypeVirtual;
    return d;
}

std::vector<Device> allDevices()
{
    std::vector<Device> list;
    for (auto dev : getIDList (kAudioObjectSystemObject, kAudioHardwarePropertyDevices))
    {
        NSString* uid = getString (dev, kAudioDevicePropertyDeviceUID);
        if (uid == nil || [uid hasPrefix: aggregateUIDPrefix] || [uid hasPrefix: @"com.undertowaudio.rack."])
            continue;
        list.push_back (describeDevice (dev));
    }
    return list;
}

// Property changes that can make us rebuild
const AudioObjectPropertySelector systemSelectors[] = { kAudioHardwarePropertyDefaultOutputDevice,
                                                        kAudioHardwarePropertyDefaultInputDevice,
                                                        kAudioHardwarePropertyDevices,
                                                        kAudioHardwarePropertyProcessObjectList };
const AudioObjectPropertySelector deviceSelectors[] = { kAudioDevicePropertyNominalSampleRate,
                                                        kAudioDevicePropertyDeviceIsAlive };

//==============================================================================
// Audio client processes, grouped into apps (Chrome's helpers count as Chrome, etc.)
struct Proc
{
    AudioObjectID object = kAudioObjectUnknown;
    pid_t pid = 0;
    bool output = false;
    std::string appId, appName;
    bool regularApp = false;
};

std::vector<Proc> listProcesses()
{
    // Visible (Dock) apps, by bundle ID
    std::map<std::string, std::string> regular;
    for (NSRunningApplication* app in NSWorkspace.sharedWorkspace.runningApplications)
        if (app.activationPolicy == NSApplicationActivationPolicyRegular && app.bundleIdentifier.length > 0)
            regular[str (app.bundleIdentifier)] = str (app.localizedName ?: app.bundleIdentifier);

    const pid_t me = getpid();
    std::vector<Proc> result;

    for (auto obj : getIDList (kAudioObjectSystemObject, kAudioHardwarePropertyProcessObjectList))
    {
        Proc p;
        p.object = obj;
        getProp (obj, kAudioProcessPropertyPID, p.pid);
        if (p.pid == me)
            continue;

        UInt32 running = 0;
        getProp (obj, kAudioProcessPropertyIsRunningOutput, running);
        p.output = running != 0;

        const std::string bundle = str (getString (obj, kAudioProcessPropertyBundleID));

        if (! bundle.empty())
        {
            if (auto it = regular.find (bundle); it != regular.end())
            {
                p.appId = it->first;
                p.appName = it->second;
                p.regularApp = true;
            }
            else
            {
                // Helper processes: com.google.Chrome.helper -> com.google.Chrome
                size_t best = 0;
                for (const auto& [rid, rname] : regular)
                    if (rid.size() > best && bundle.size() > rid.size()
                        && bundle.compare (0, rid.size(), rid) == 0 && bundle[rid.size()] == '.')
                    {
                        best = rid.size();
                        p.appId = rid;
                        p.appName = rname;
                        p.regularApp = true;
                    }

                if (p.appId.empty() && bundle.rfind ("com.apple.WebKit", 0) == 0)
                {
                    p.appId = "com.apple.WebKit";
                    p.appName = "Safari & web content";
                }
            }

            if (p.appId.empty())
            {
                NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier: p.pid];
                p.appId = bundle;
                const std::string name = str (app.localizedName);
                p.appName = name.empty() ? bundle : name;
            }
        }
        else
        {
            char name[PROC_PIDPATHINFO_MAXSIZE] = {};
            if (proc_name (p.pid, name, sizeof (name)) <= 0)
                std::snprintf (name, sizeof (name), "pid %d", (int) p.pid);
            p.appId = std::string ("process:") + name;
            p.appName = name;
        }

        result.push_back (std::move (p));
    }
    return result;
}

AudioObjectID ownProcessObject()
{
    auto a = addr (kAudioHardwarePropertyTranslatePIDToProcessObject);
    pid_t pid = getpid();
    AudioObjectID obj = kAudioObjectUnknown;
    UInt32 size = sizeof (obj);
    if (AudioObjectGetPropertyData (kAudioObjectSystemObject, &a, sizeof (pid), &pid, &size, &obj) == noErr
        && obj != kAudioObjectUnknown)
        return obj;

    for (auto o : getIDList (kAudioObjectSystemObject, kAudioHardwarePropertyProcessObjectList))
    {
        pid_t p = 0;
        if (getProp (o, kAudioProcessPropertyPID, p) && p == pid)
            return o;
    }
    return kAudioObjectUnknown;
}

std::string displayNameForBundle (const std::string& bundleId)
{
    if (bundleId == "com.apple.WebKit")
        return "Safari & web content";
    NSURL* url = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier: @(bundleId.c_str())];
    if (url != nil)
        return str ([NSFileManager.defaultManager displayNameAtPath: url.path].stringByDeletingPathExtension);
    if (bundleId.rfind ("process:", 0) == 0)
        return bundleId.substr (8);
    return bundleId;
}

std::string formatRate (double sr)
{
    char buf[32];
    if (std::fmod (sr, 1000.0) == 0.0)
        std::snprintf (buf, sizeof (buf), "%d kHz", (int) (sr / 1000.0));
    else
        std::snprintf (buf, sizeof (buf), "%.1f kHz", sr / 1000.0);
    return buf;
}

// Where one channel lives in an IOProc buffer list
struct ChanRef
{
    int buffer = -1;
    int channel = 0;
};

// Maps a device channel (0-based) to a buffer/channel, given where the device's streams start.
ChanRef locate (const std::vector<int>& streams, int firstBuffer, int channel)
{
    int c = channel;
    for (size_t s = 0; s < streams.size(); ++s)
    {
        if (c < streams[s])
            return { firstBuffer + (int) s, c };
        c -= streams[s];
    }
    return {};
}

//==============================================================================
class MacEngine final : public Engine
{
public:
    explicit MacEngine (RenderCallback& cb) : callback (cb)
    {
        scratch.assign ((size_t) (2 * maxSources + 4) * (size_t) maxBlock, 0.0f);
        for (int i = 0; i < maxSources; ++i)
        {
            srcL[i] = scratch.data() + (size_t) (2 * i) * maxBlock;
            srcR[i] = scratch.data() + (size_t) (2 * i + 1) * maxBlock;
        }
        float* tail = scratch.data() + (size_t) (2 * maxSources) * maxBlock;
        outMainL = tail;
        outMainR = tail + maxBlock;
        outRecL = tail + 2 * maxBlock;
        outRecR = tail + 3 * maxBlock;

        // Blocks hold a weak handle, so they never touch a deleted engine
        std::weak_ptr<MacEngine*> weak = alive;
        systemListener = ^(UInt32, const AudioObjectPropertyAddress*) {
            if (auto engine = weak.lock(); engine && *engine)
                (*engine)->scheduleCheck (false);
        };

        for (auto sel : systemSelectors)
        {
            auto a = addr (sel);
            AudioObjectAddPropertyListenerBlock (kAudioObjectSystemObject, &a, dispatch_get_main_queue(), systemListener);
        }

        deviceListener = ^(UInt32, const AudioObjectPropertyAddress*) {
            if (auto engine = weak.lock(); engine && *engine)
                (*engine)->scheduleCheck (true);
        };

        overloadListener = ^(UInt32, const AudioObjectPropertyAddress*) {
            if (auto engine = weak.lock(); engine && *engine)
                ++(*engine)->overloadCount;
        };

        mach_timebase_info_data_t tb {};
        mach_timebase_info (&tb);
        ticksToSeconds = tb.denom != 0 ? (double) tb.numer / (double) tb.denom * 1.0e-9 : 1.0e-9;
    }

    ~MacEngine() override
    {
        *alive = nullptr;
        alive.reset();

        for (auto sel : systemSelectors)
        {
            auto a = addr (sel);
            AudioObjectRemovePropertyListenerBlock (kAudioObjectSystemObject, &a, dispatch_get_main_queue(), systemListener);
        }

        teardown();
    }

    //==========================================================================
    void setConfig (const Config& c) override
    {
        const bool same = c.power == config.power && c.sources == config.sources && c.outputUid == config.outputUid
                       && c.recordUid == config.recordUid && c.inputUid == config.inputUid;
        config = c;
        if (! same)
            apply();
    }

    Config getConfig() const override { return config; }

    std::vector<Device> outputDevices() override
    {
        std::vector<Device> list;
        for (auto& d : allDevices())
            if (d.outputChannels > 0)
                list.push_back (d);
        return list;
    }

    std::vector<Device> inputDevices() override
    {
        std::vector<Device> list;
        for (auto& d : allDevices())
            if (d.inputChannels > 0)
                list.push_back (d);
        return list;
    }

    std::string defaultOutputName() override
    {
        return str (getString (defaultDevice (kAudioHardwarePropertyDefaultOutputDevice), kAudioObjectPropertyName));
    }

    Device defaultInput() override { return describeDevice (defaultDevice (kAudioHardwarePropertyDefaultInputDevice)); }

    Device currentInput() override { return describeDevice (resolveInput()); }

    Device deviceInfo (const std::string& uid) override
    {
        return uid.empty() ? currentInput() : describeDevice (deviceForUID (uid));
    }

    std::vector<AudioApp> audioApps() override
    {
        std::map<std::string, AudioApp> apps;
        for (auto& p : listProcesses())
        {
            if (! (p.regularApp || p.output))
                continue;
            auto& app = apps[p.appId];
            app.id = p.appId;
            app.name = p.appName;
            app.playing = app.playing || p.output;
        }

        std::vector<AudioApp> list;
        for (auto& [id, app] : apps)
            list.push_back (app);
        std::sort (list.begin(), list.end(), [] (const AudioApp& a, const AudioApp& b) {
            return [@(a.name.c_str()) localizedCaseInsensitiveCompare: @(b.name.c_str())] == NSOrderedAscending;
        });
        return list;
    }

    std::string appName (const std::string& appId) override
    {
        for (auto& p : listProcesses())
            if (p.appId == appId)
                return p.appName;
        return displayNameForBundle (appId);
    }

    std::string status() const override { return statusText; }
    bool isRunning() const override { return running; }
    bool isRecording() const override { return running && recordActive; }
    float takeDspLoad() override { return dspLoad.exchange (0.0f); }
    int dropouts() const override { return overloadCount; }

    SourceState sourceState (int index) const override
    {
        if (! config.power)
            return SourceState::off;
        if (index < 0 || index >= (int) states.size())
            return SourceState::unavailable;
        return states[(size_t) index];
    }

private:
    //==========================================================================
    AudioObjectID resolveOutput (bool& usedFallback) const
    {
        usedFallback = false;
        if (! config.outputUid.empty())
        {
            if (auto dev = deviceForUID (config.outputUid); dev != kAudioObjectUnknown)
                return dev;
            usedFallback = true;
        }
        return defaultDevice (kAudioHardwarePropertyDefaultOutputDevice);
    }

    AudioObjectID resolveRecord() const { return deviceForUID (config.recordUid); }

    AudioObjectID resolveInput() const
    {
        if (! config.inputUid.empty())
            if (auto dev = deviceForUID (config.inputUid); dev != kAudioObjectUnknown)
                return dev;
        return defaultDevice (kAudioHardwarePropertyDefaultInputDevice);
    }

    // The device an input channel reads (unknown if it isn't connected)
    AudioObjectID resolveInputFor (const SourceSpec& s) const
    {
        return s.deviceUid.empty() ? resolveInput() : deviceForUID (s.deviceUid);
    }

    // Every input device the channels need, in first-use order
    std::vector<AudioObjectID> inputDevicesNeeded() const
    {
        std::vector<AudioObjectID> list;
        for (auto& s : config.sources)
            if (s.kind == SourceKind::input)
                if (auto dev = resolveInputFor (s); dev != kAudioObjectUnknown
                                                    && std::find (list.begin(), list.end(), dev) == list.end())
                    list.push_back (dev);
        return list;
    }

    std::set<std::string> appChannelIds() const
    {
        std::set<std::string> ids;
        for (auto& s : config.sources)
            if (s.kind == SourceKind::app)
                ids.insert (s.appId);
        return ids;
    }

    std::set<AudioObjectID> appChannelProcesses() const
    {
        const auto ids = appChannelIds();
        std::set<AudioObjectID> objs;
        for (auto& p : listProcesses())
            if (ids.count (p.appId) > 0)
                objs.insert (p.object);
        return objs;
    }

    // Something changed in the system: rebuild only if it affects us.
    void scheduleCheck (bool deviceEvent)
    {
        pendingDeviceEvent = pendingDeviceEvent || deviceEvent;
        if (checkPending)
            return;
        checkPending = true;

        std::weak_ptr<MacEngine*> weak = alive;
        dispatch_after (dispatch_time (DISPATCH_TIME_NOW, (int64_t) (0.25 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
            if (auto engine = weak.lock(); engine && *engine)
                (*engine)->check();
        });
    }

    void check()
    {
        checkPending = false;
        const bool deviceEvent = pendingDeviceEvent;
        pendingDeviceEvent = false;

        if (config.power)
        {
            bool fallback = false;
            bool rebuild = resolveOutput (fallback) != builtOutput
                        || resolveRecord() != builtRecord
                        || inputDevicesNeeded() != builtInputs;

            // A device's sample rate changed, or it went away
            if (! rebuild && deviceEvent && running)
            {
                for (auto dev : listenedDevices)
                {
                    UInt32 isAlive = 1;
                    getProp (dev, kAudioDevicePropertyDeviceIsAlive, isAlive);
                    if (isAlive == 0)
                        rebuild = true;
                }
                Float64 rate = 0;
                if (getProp (builtOutput, kAudioDevicePropertyNominalSampleRate, rate) && rate != builtRate)
                    rebuild = true;
            }

            // An app channel's app started, quit, or gained/lost a helper process
            if (! rebuild && ! appChannelIds().empty())
                rebuild = appChannelProcesses() != builtAppProcesses;

            if (rebuild)
                apply();
        }

        if (onChange)
            onChange();
    }

    //==========================================================================
    void apply()
    {
        teardown();
        states.assign (config.sources.size(), SourceState::unavailable);
        if (config.power)
            build();
        else
            statusText = "Off";
        if (onChange)
            onChange();
    }

    void fail (const std::string& message)
    {
        teardown();
        statusText = message;
        for (auto& s : states)
            s = SourceState::unavailable;
    }

    AudioObjectID makeTap (CATapDescription* desc, OSStatus& err)
    {
        desc.name = @"Undertow Rack";
        desc.UUID = [NSUUID UUID];
        desc.muteBehavior = CATapMutedWhenTapped; // the original is silent only while we read it
        if ([desc respondsToSelector: NSSelectorFromString (@"setPrivateTap:")])
            [desc setValue: @YES forKey: @"privateTap"];

        AudioObjectID tap = kAudioObjectUnknown;
        err = AudioHardwareCreateProcessTap (desc, &tap);
        return err == noErr ? tap : kAudioObjectUnknown;
    }

    void build()
    {
        const int numSources = std::min ((int) config.sources.size(), maxSources);

        // 1. Devices
        bool fallback = false;
        const AudioObjectID output = resolveOutput (fallback);
        builtOutput = output;
        if (output == kAudioObjectUnknown)
            return fail ("No output device found.");

        AudioObjectID record = resolveRecord();
        builtRecord = record;
        std::string recordNote;
        if (! config.recordUid.empty() && record == kAudioObjectUnknown)
            recordNote = " \xc2\xb7 record device not found";
        if (record == output)
        {
            record = kAudioObjectUnknown;
            recordNote = " \xc2\xb7 record device is the monitor output, so it's skipped";
        }

        const auto inputs = inputDevicesNeeded();
        builtInputs = inputs;

        // A loopback used for both an input channel and the record bus would feed back into itself
        if (record != kAudioObjectUnknown && std::find (inputs.begin(), inputs.end(), record) != inputs.end())
        {
            record = kAudioObjectUnknown;
            recordNote = " \xc2\xb7 record device is also used for input channels (it would feed back), so it's skipped";
        }

        std::vector<AudioObjectID> subs { output };
        if (record != kAudioObjectUnknown)
            subs.push_back (record);
        for (auto dev : inputs)
            if (std::find (subs.begin(), subs.end(), dev) == subs.end())
                subs.push_back (dev);

        // 2. Taps, in source order
        const auto procs = listProcesses();
        const auto appIds = appChannelIds();
        builtAppProcesses.clear();
        for (auto& p : procs)
            if (appIds.count (p.appId) > 0)
                builtAppProcesses.insert (p.object);

        tapForSource.assign ((size_t) maxSources, -1);
        NSMutableArray* tapList = [NSMutableArray array];

        for (int i = 0; i < numSources; ++i)
        {
            const auto& src = config.sources[(size_t) i];
            CATapDescription* desc = nil;

            if (src.kind == SourceKind::app)
            {
                NSMutableArray<NSNumber*>* objs = [NSMutableArray array];
                for (auto& p : procs)
                    if (p.appId == src.appId)
                        [objs addObject: @(p.object)];
                if (objs.count == 0)
                {
                    states[(size_t) i] = SourceState::notRunning;
                    continue;
                }
                desc = [[CATapDescription alloc] initStereoMixdownOfProcesses: objs];
            }
            else if (src.kind == SourceKind::otherApps)
            {
                const AudioObjectID me = ownProcessObject();
                if (me == kAudioObjectUnknown)
                    return fail ("Couldn't identify this app to Core Audio (needed to avoid feedback). Try again.");
                NSMutableArray<NSNumber*>* exclude = [NSMutableArray arrayWithObject: @(me)];
                for (auto obj : builtAppProcesses)
                    [exclude addObject: @(obj)];
                desc = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses: exclude];
            }
            else
            {
                continue; // inputs are mapped below
            }

            OSStatus err = noErr;
            const AudioObjectID tap = makeTap (desc, err);
            if (tap == kAudioObjectUnknown)
                return fail ("Couldn't start an audio tap (error " + std::to_string ((int) err)
                             + "). Allow Undertow Rack in System Settings > Privacy & Security > "
                               "Screen & System Audio Recording.");

            tapForSource[(size_t) i] = (int) taps.size();
            taps.push_back (tap);
            states[(size_t) i] = SourceState::live;

            NSString* tapUID = getString (tap, kAudioTapPropertyUID) ?: desc.UUID.UUIDString;
            [tapList addObject: @{ @(kAudioSubTapUIDKey): tapUID, @(kAudioSubTapDriftCompensationKey): @YES }];
        }

        // 3. The aggregate device
        NSMutableArray* subList = [NSMutableArray array];
        for (size_t i = 0; i < subs.size(); ++i)
        {
            NSString* uid = getString (subs[i], kAudioDevicePropertyDeviceUID);
            if (uid == nil)
                return fail ("Couldn't read an audio device's ID.");
            [subList addObject: @{ @(kAudioSubDeviceUIDKey): uid,
                                   @(kAudioSubDeviceDriftCompensationKey): i == 0 ? @NO : @YES }];
        }

        NSString* outputUID = getString (output, kAudioDevicePropertyDeviceUID);
        NSString* outputName = getString (output, kAudioObjectPropertyName) ?: @"output";

        NSDictionary* aggDesc = @{
            @(kAudioAggregateDeviceNameKey): @"Undertow Rack",
            @(kAudioAggregateDeviceUIDKey): [aggregateUIDPrefix stringByAppendingString: NSUUID.UUID.UUIDString],
            @(kAudioAggregateDeviceMainSubDeviceKey): outputUID,
            @(kAudioAggregateDeviceIsPrivateKey): @YES,
            @(kAudioAggregateDeviceIsStackedKey): @NO,
            @(kAudioAggregateDeviceTapAutoStartKey): @YES,
            @(kAudioAggregateDeviceSubDeviceListKey): subList,
            @(kAudioAggregateDeviceTapListKey): tapList,
        };

        OSStatus err = AudioHardwareCreateAggregateDevice ((__bridge CFDictionaryRef) aggDesc, &aggregate);
        if (err != noErr || aggregate == kAudioObjectUnknown)
        {
            aggregate = kAudioObjectUnknown;
            return fail ("Couldn't create the audio route (error " + std::to_string ((int) err) + ").");
        }

        for (int i = 0; i < 100; ++i) // up to ~1 s
        {
            UInt32 isAlive = 0;
            if (getProp (aggregate, kAudioDevicePropertyDeviceIsAlive, isAlive) && isAlive != 0)
                break;
            usleep (10000);
        }

        // 4. Where everything lives in the IOProc's buffer lists: each sub-device's streams in
        //    order, and the taps' streams after all of them (one interleaved stereo stream each).
        Float64 rate = 0;
        if (! getProp (aggregate, kAudioDevicePropertyNominalSampleRate, rate) || rate <= 0)
            getProp (output, kAudioDevicePropertyNominalSampleRate, rate);
        if (rate <= 0)
            rate = 48000.0;

        UInt32 frames = 512;
        getProp (aggregate, kAudioDevicePropertyBufferFrameSize, frames);
        chunk = std::clamp ((int) frames, 32, maxBlock);

        int inBase = 0, outBase = 0;
        int recordBase = -1;
        std::map<AudioObjectID, std::pair<int, std::vector<int>>> inputLayout; // device -> first buffer, streams
        std::vector<int> mainStreams, recordStreams;
        for (auto dev : subs)
        {
            const auto ins = streamChannels (dev, kAudioObjectPropertyScopeInput);
            const auto outs = streamChannels (dev, kAudioObjectPropertyScopeOutput);
            inputLayout[dev] = { inBase, ins };
            if (dev == output)
                mainStreams = outs;
            if (dev == record)
            {
                recordBase = outBase;
                recordStreams = outs;
            }
            inBase += (int) ins.size();
            outBase += (int) outs.size();
        }
        deviceInBuffers = inBase;
        expectedOutBuffers = outBase;
        numTaps = (int) taps.size();

        mainRefL = locate (mainStreams, 0, 0);
        mainRefR = locate (mainStreams, 0, 1);
        recordActive = record != kAudioObjectUnknown;
        recRefL = recordActive ? locate (recordStreams, recordBase, 0) : ChanRef {};
        recRefR = recordActive ? locate (recordStreams, recordBase, 1) : ChanRef {};

        for (int i = 0; i < maxSources; ++i)
            inRefL[i] = inRefR[i] = {};

        for (int i = 0; i < numSources; ++i)
        {
            const auto& src = config.sources[(size_t) i];
            if (src.kind != SourceKind::input)
                continue;
            const auto dev = resolveInputFor (src);
            const auto layout = inputLayout.find (dev);
            if (dev == kAudioObjectUnknown || layout == inputLayout.end())
                continue; // stays unavailable
            const auto& [base, streams] = layout->second;
            const ChanRef l = locate (streams, base, src.inputChannel);
            const ChanRef r = src.stereo ? locate (streams, base, src.inputChannel + 1) : l;
            if (l.buffer < 0 || r.buffer < 0)
                continue;
            inRefL[i] = l;
            inRefR[i] = r;
            states[(size_t) i] = SourceState::live;
        }

        activeSources = numSources;
        builtRate = 0; // the output's own rate, to spot changes later
        getProp (output, kAudioDevicePropertyNominalSampleRate, builtRate);
        callback.prepare (rate, chunk);
        prepared = true;

        // 5. Run
        err = AudioDeviceCreateIOProcID (aggregate, &MacEngine::ioProc, this, &procID);
        if (err != noErr || procID == nullptr)
        {
            procID = nullptr;
            return fail ("Couldn't start audio (error " + std::to_string ((int) err) + ").");
        }

        err = AudioDeviceStart (aggregate, procID);
        if (err != noErr)
            return fail ("Couldn't start audio (error " + std::to_string ((int) err) + ").");

        // Count dropouts: macOS reports when our callback ran late
        overloadCount = 0;
        {
            auto a = addr (kAudioDeviceProcessorOverload);
            AudioObjectAddPropertyListenerBlock (aggregate, &a, dispatch_get_main_queue(), overloadListener);
        }
        bufferSeconds = (double) chunk / rate;

        // Rebuild if a device's sample rate changes or it goes away
        listenedDevices = subs;
        for (auto dev : listenedDevices)
            for (auto sel : deviceSelectors)
            {
                auto a = addr (sel);
                AudioObjectAddPropertyListenerBlock (dev, &a, dispatch_get_main_queue(), deviceListener);
            }

        running = true;
        const int live = (int) std::count (states.begin(), states.end(), SourceState::live);
        statusText = std::to_string (live) + (live == 1 ? " channel" : " channels") + " \xe2\x86\x92 "
                   + str (outputName) + " \xc2\xb7 " + formatRate (rate)
                   + (fallback ? " (chosen output not found; using default)" : "")
                   + (recordActive ? " \xc2\xb7 recording to " + str (getString (record, kAudioObjectPropertyName)) : "")
                   + recordNote;
    }

    void teardown()
    {
        running = false;
        recordActive = false;

        for (auto dev : listenedDevices)
            for (auto sel : deviceSelectors)
            {
                auto a = addr (sel);
                AudioObjectRemovePropertyListenerBlock (dev, &a, dispatch_get_main_queue(), deviceListener);
            }
        listenedDevices.clear();

        if (aggregate != kAudioObjectUnknown)
        {
            auto a = addr (kAudioDeviceProcessorOverload);
            AudioObjectRemovePropertyListenerBlock (aggregate, &a, dispatch_get_main_queue(), overloadListener);
        }

        if (aggregate != kAudioObjectUnknown && procID != nullptr)
        {
            AudioDeviceStop (aggregate, procID);
            AudioDeviceDestroyIOProcID (aggregate, procID);
        }
        procID = nullptr;

        if (aggregate != kAudioObjectUnknown)
            AudioHardwareDestroyAggregateDevice (aggregate);
        aggregate = kAudioObjectUnknown;

        for (auto tap : taps)
            AudioHardwareDestroyProcessTap (tap);
        taps.clear();
        numTaps = 0;
        activeSources = 0;

        if (prepared)
            callback.released();
        prepared = false;
    }

    //==========================================================================
    // Real-time thread
    static OSStatus ioProc (AudioObjectID, const AudioTimeStamp*, const AudioBufferList* input,
                            const AudioTimeStamp*, AudioBufferList* output, const AudioTimeStamp*, void* ctx)
    {
        static_cast<MacEngine*> (ctx)->process (input, output);
        return noErr;
    }

    static int framesIn (const AudioBuffer& b) noexcept
    {
        return (int) (b.mDataByteSize / (sizeof (float) * std::max<UInt32> (1, b.mNumberChannels)));
    }

    static void read (const AudioBufferList* list, ChanRef ref, int offset, int n, float* dest) noexcept
    {
        if (list == nullptr || ref.buffer < 0 || ref.buffer >= (int) list->mNumberBuffers)
        {
            std::fill (dest, dest + n, 0.0f);
            return;
        }
        const auto& b = list->mBuffers[ref.buffer];
        const auto* data = static_cast<const float*> (b.mData);
        const int ch = (int) std::max<UInt32> (1, b.mNumberChannels);
        const int avail = framesIn (b);
        if (data == nullptr || ref.channel >= ch)
        {
            std::fill (dest, dest + n, 0.0f);
            return;
        }
        for (int i = 0; i < n; ++i)
            dest[i] = offset + i < avail ? data[(offset + i) * ch + ref.channel] : 0.0f;
    }

    static void write (AudioBufferList* list, ChanRef ref, int offset, int n, const float* src) noexcept
    {
        if (list == nullptr || ref.buffer < 0 || ref.buffer >= (int) list->mNumberBuffers)
            return;
        auto& b = list->mBuffers[ref.buffer];
        auto* data = static_cast<float*> (b.mData);
        const int ch = (int) std::max<UInt32> (1, b.mNumberChannels);
        const int avail = framesIn (b);
        if (data == nullptr || ref.channel >= ch)
            return;
        for (int i = 0; i < n && offset + i < avail; ++i)
            data[(offset + i) * ch + ref.channel] = src[i];
    }

    void process (const AudioBufferList* in, AudioBufferList* out) noexcept
    {
        if (out == nullptr || out->mNumberBuffers == 0)
            return;
        const uint64_t startTicks = mach_absolute_time();

        for (UInt32 b = 0; b < out->mNumberBuffers; ++b)
            if (out->mBuffers[b].mData != nullptr)
                std::memset (out->mBuffers[b].mData, 0, out->mBuffers[b].mDataByteSize);

        int frames = 0;
        for (UInt32 b = 0; b < out->mNumberBuffers; ++b)
            frames = std::max (frames, framesIn (out->mBuffers[b]));

        // If the layout isn't what we worked out, only trust the taps (always last) and the
        // first output buffer.
        const int inBuffers = in != nullptr ? (int) in->mNumberBuffers : 0;
        const bool inLayoutOk = inBuffers == deviceInBuffers + numTaps;
        const bool outLayoutOk = (int) out->mNumberBuffers == expectedOutBuffers;
        const int tapBase = inBuffers - numTaps;

        Block block;
        block.numSources = activeSources;
        block.sourceL = srcL;
        block.sourceR = srcR;
        block.mainL = outMainL;
        block.mainR = outMainR;
        block.recordL = recordActive && outLayoutOk ? outRecL : nullptr;
        block.recordR = recordActive && outLayoutOk ? outRecR : nullptr;

        for (int offset = 0; offset < frames; offset += chunk)
        {
            const int n = std::min (chunk, frames - offset);
            block.numFrames = n;

            for (int i = 0; i < activeSources; ++i)
            {
                const int t = tapForSource[(size_t) i];
                if (t >= 0 && tapBase >= 0)
                {
                    const int buffer = tapBase + t;
                    const bool stereoBuffer = buffer < inBuffers && in->mBuffers[buffer].mNumberChannels >= 2;
                    read (in, { buffer, 0 }, offset, n, srcL[i]);
                    read (in, { buffer, stereoBuffer ? 1 : 0 }, offset, n, srcR[i]);
                }
                else if (inLayoutOk && inRefL[i].buffer >= 0)
                {
                    read (in, inRefL[i], offset, n, srcL[i]);
                    read (in, inRefR[i], offset, n, srcR[i]);
                }
                else
                {
                    std::fill (srcL[i], srcL[i] + n, 0.0f);
                    std::fill (srcR[i], srcR[i] + n, 0.0f);
                }
            }

            std::fill (outMainL, outMainL + n, 0.0f);
            std::fill (outMainR, outMainR + n, 0.0f);
            std::fill (outRecL, outRecL + n, 0.0f);
            std::fill (outRecR, outRecR + n, 0.0f);

            callback.render (block);

            if (outLayoutOk && mainRefR.buffer >= 0)
            {
                write (out, mainRefL, offset, n, outMainL);
                write (out, mainRefR, offset, n, outMainR);
            }
            else
            {
                // Mono or unexpected output: a mono fold-down on the first channel
                for (int i = 0; i < n; ++i)
                    outMainL[i] = 0.5f * (outMainL[i] + outMainR[i]);
                write (out, outLayoutOk ? mainRefL : ChanRef { 0, 0 }, offset, n, outMainL);
            }

            if (block.recordL != nullptr)
            {
                write (out, recRefL, offset, n, outRecL);
                write (out, recRefR.buffer >= 0 ? recRefR : recRefL, offset, n, outRecR);
            }
        }

        // Share of this buffer's duration we used
        if (frames > 0 && bufferSeconds > 0.0)
        {
            const double used = (double) (mach_absolute_time() - startTicks) * ticksToSeconds;
            const float load = (float) (used / (bufferSeconds * (double) frames / (double) chunk));
            float cur = dspLoad.load (std::memory_order_relaxed);
            while (load > cur && ! dspLoad.compare_exchange_weak (cur, load, std::memory_order_relaxed)) {}
        }
    }

    //==========================================================================
    RenderCallback& callback;
    Config config;
    std::string statusText = "Off";
    std::vector<SourceState> states;
    bool running = false, prepared = false, recordActive = false;
    bool checkPending = false, pendingDeviceEvent = false;

    std::vector<AudioObjectID> taps;
    AudioObjectID aggregate = kAudioObjectUnknown;
    AudioObjectID builtOutput = kAudioObjectUnknown, builtRecord = kAudioObjectUnknown;
    std::vector<AudioObjectID> builtInputs;
    std::vector<AudioObjectID> listenedDevices;
    Float64 builtRate = 0;
    std::set<AudioObjectID> builtAppProcesses;
    AudioDeviceIOProcID procID = nullptr;

    // Read on the audio thread; only changed while audio is stopped
    int chunk = 512;
    int activeSources = 0, numTaps = 0, deviceInBuffers = 0, expectedOutBuffers = 0;
    std::vector<int> tapForSource;
    ChanRef inRefL[maxSources], inRefR[maxSources];
    ChanRef mainRefL, mainRefR, recRefL, recRefR;
    std::vector<float> scratch;
    float* srcL[maxSources] = {};
    float* srcR[maxSources] = {};
    float *outMainL = nullptr, *outMainR = nullptr, *outRecL = nullptr, *outRecR = nullptr;

    std::atomic<float> dspLoad { 0.0f };
    int overloadCount = 0;
    double bufferSeconds = 0.0, ticksToSeconds = 1.0e-9;

    std::shared_ptr<MacEngine*> alive = std::make_shared<MacEngine*> (this);
    AudioObjectPropertyListenerBlock systemListener = nil, deviceListener = nil, overloadListener = nil;
};

} // namespace

std::unique_ptr<Engine> Engine::create (RenderCallback& cb)
{
    return std::make_unique<MacEngine> (cb);
}

} // namespace sysaudio
