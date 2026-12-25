/*
    TIME-12 as module.wasm: the original's processor, wrapped by the kit's plugin.cpp. TIME12_HEADLESS leaves out the editor,
    which is ui.wasm (editor.cpp). sync.h lists what the two exchange beside parameters and state.
*/

#include <wclap_juce/plugin.h>

#include <clap/plugin-features.h>

#include <atomic>

#include "sync.h"

namespace
{
using namespace time12_webclap;

struct Page final : wclap_juce::PageExtension
{
    static TIME12AudioProcessor& get (juce::AudioProcessor& p) { return static_cast<TIME12AudioProcessor&> (p); }

    void receive (juce::AudioProcessor& processor, std::uint8_t type, const void* payload, std::size_t size) override
    {
        auto& p = get (processor);
        const auto* data = static_cast<const std::uint8_t*> (payload);
        const Bytes bytes (data, data + size);

        if (type == session)
        {
            setSession (p, bytes);
            pageEditedState = true;
        }
        else if (type == view)
        {
            setView (p, bytes, true);
        }
        else if (type == shared)
        {
            setShared (p, bytes);
        }
        else if (type == queue && size == sizeof (int32_t))
        {
            int32_t pattern;
            std::memcpy (&pattern, payload, sizeof (pattern));

            if (pattern >= 1 && pattern <= numPatterns && pattern == p.queuedPattern)
            {
                runMainThread (processor); // the page got no answer
            }
            else if (pattern >= 1 && pattern <= numPatterns)
            {
                p.queuePattern (pattern);
                pageEditedState = true;
            }
        }
    }

    void opened() override
    {
        sendAll = true;
        sentWaves.clear();
    }

    void update (juce::AudioProcessor& processor, const Sender& send) override
    {
        auto& p = get (processor);
        const Status now { p.pattern->index, p.queuedPattern, p.drawSeek, p.showLatencyWarning, p.xenv, p.yenv };
        send (status, &now, sizeof (now));

        if (std::exchange (sendAll, false))
        {
            for (const auto& [type, bytes] : { std::pair { shared, getShared (p) }, std::pair { session, getSession (p) }, std::pair { view, getView (p) } })
                send (type, bytes.data(), bytes.size());
        }

        const auto numWaves = (size_t) p.viewW;
        levels.assign (p.preSamples.begin(), p.preSamples.begin() + (std::ptrdiff_t) numWaves);
        levels.insert (levels.end(), p.postSamples.begin(), p.postSamples.begin() + (std::ptrdiff_t) numWaves);

        if (levels != sentWaves) // silence is one frame, not 30 a second
        {
            send (waves, levels.data(), levels.size() * sizeof (float));
            sentWaves = levels;
        }

        if (p.showAudioKnobs)
        {
            const double position = p.monpos;
            levels.assign (p.monSamples.begin(), p.monSamples.begin() + p.monW);
            Bytes bytes (sizeof (position) + levels.size() * sizeof (float));
            std::memcpy (bytes.data(), &position, sizeof (position));
            std::memcpy (bytes.data() + sizeof (position), levels.data(), levels.size() * sizeof (float));
            send (monitor, bytes.data(), bytes.size());
        }
    }

    bool needsMainThread (juce::AudioProcessor&) const noexcept override
    {
        ++numBlocks;
        return false;
    }

    /** The audio thread switches to a queued pattern, at once or in time. While the host doesn't process, nobody would. */
    void runMainThread (juce::AudioProcessor& processor) override
    {
        auto& p = get (processor);
        const auto now = juce::Time::getMillisecondCounter();

        if (const auto blocks = numBlocks.load(); blocks != lastBlocks || p.queuedPattern == 0)
        {
            lastBlocks = blocks;
            lastBlockTime = now;
        }

        if (p.queuedPattern == 0 || now - lastBlockTime < 300)
            return;

        // A block that starts now is silent instead of waiting. One that has just ended may have switched
        const juce::ScopedLock lock (p.getCallbackLock());

        if (p.queuedPattern == 0 || numBlocks.load() != lastBlocks)
            return;

        switchPattern (p, p.queuedPattern - 1);

        if (std::exchange (p.queuedMidiTrigger, false))
            p.startMidiTrigger();
    }

    bool sendAll = false;
    std::vector<float> levels, sentWaves;
    mutable std::atomic<uint32_t> numBlocks { 0 }; // counted by the audio thread
    uint32_t lastBlocks = 0;
    juce::uint32 lastBlockTime = 0;
};
} // namespace

std::unique_ptr<wclap_juce::PageExtension> wclap_juce::createPageExtension() { return std::make_unique<Page>(); }

const wclap_juce::PluginInfo& wclap_juce::getPluginInfo()
{
    static const char* const features[] = { CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_DELAY,
                                            CLAP_PLUGIN_FEATURE_GLITCH, nullptr };

    static const PluginInfo info {
        "com.tilr.time12", // the original's bundle id, it has no CLAP
        "TIME-12",
        "Tilr",
        "https://github.com/tiagolr/time12",
        JucePlugin_VersionString,
        "Delay modulator with drawn patterns for stutter, tape stop, scratch and pitch effects",
        features,
        "/ui/index.html",
        globals::PLUG_WIDTH,
        globals::PLUG_HEIGHT
    };

    return info;
}
