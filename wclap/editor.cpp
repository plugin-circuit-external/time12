/*
    TIME-12's editor as ui.wasm.

    The original editor runs on the original's processor, which never processes audio here. The kit's bridge carries the
    parameters, sync.h the rest: once per frame, what the user has changed since the last one goes to the module.

    What processBlock does for the editor happens in wclap_ui_frame: onSlider() after a parameter has changed, and the switch
    to another pattern once the module reports it.

    The editor is created when the module has sent everything, or after a second without an answer. If the answer comes later,
    it is created again.

    The exports at the end are called from webclap-ui.js.
*/

#include <emscripten.h>

#include <wclap_juce/editor.h>
#include <wclap_juce/editor_bridge.h>

#include "PluginEditor.h"
#include "WebFonts.h"
#include "sync.h"

namespace juce::webclap { int dispatchPendingMessages(); } // the kit's native/messaging.cpp

EM_JS (void, wclap_js_send, (const void* data, int size), {
    const host = Module["webclapHost"];
    if (host && host.send) host.send (HEAPU8.slice (data, data + size));
});

namespace
{
using namespace time12_webclap;

/** The plugin's window: the UI scale is a transform on the editor, the window takes the scaled size. */
struct Window final : juce::Component, private juce::ComponentListener
{
    explicit Window (juce::AudioProcessorEditor* e) : editor (e)
    {
        editor->setResizable (true, true); // the page has no window border to drag
        addAndMakeVisible (*editor);
        editor->addComponentListener (this);
        fit();
    }

    ~Window() override { editor->removeComponentListener (this); }

    void fit()
    {
        editor->setTopLeftPosition (0, 0);
        const auto bounds = editor->getBoundsInParent();
        setSize (bounds.getRight(), bounds.getBottom());
    }

    void componentMovedOrResized (juce::Component&, bool, bool) override { fit(); }

    std::unique_ptr<juce::AudioProcessorEditor> editor;
};

struct App
{
    std::unique_ptr<juce::ScopedJuceInitialiser_GUI> juce;
    std::unique_ptr<TIME12AudioProcessor> processor;
    std::unique_ptr<juce::webclap::ProcessorBridge> bridge;
    std::unique_ptr<Window> window;

    Bytes knownSession, knownView, knownShared;                   // what the module has
    std::optional<Bytes> newSession, newView, newShared;          // from the module, for the next frame
    std::vector<float> values;                                    // of the parameters, when onSlider() last ran
    int knownQueue = 0;
    double now = 0.0, queuedSince = 0.0, lastStatus = 0.0; // ms, of the page's frames
    bool stateLoaded = false;
    float shownScale = 1.0f;
    int lastWidth = 0, lastHeight = 0;
    double pixelRatio = 1.0, startTime = -1.0;
};

App* app = nullptr;

void sendToHost (const void* data, size_t size) { wclap_js_send (data, (int) size); }

void createWindow()
{
    if (app->window != nullptr)
    {
        // The original's queued messages hold a plain pointer to the editor
        for (int i = 0; i < 100 && juce::webclap::dispatchPendingMessages() > 0; ++i) {}

        app->processor->editorBeingDeleted (app->window->editor.get()); // as a plugin wrapper does
        app->window.reset();
    }

    app->window = std::make_unique<Window> (app->processor->createEditorIfNeeded());
    app->shownScale = app->processor->scale;
    app->lastWidth = app->window->getWidth();
    app->lastHeight = app->window->getHeight();
    juce::webclap::setDesktop (app->lastWidth, app->lastHeight, app->pixelRatio);

    app->window->addToDesktop (0);
    app->window->setVisible (true);
    app->bridge->sendResize (app->lastWidth, app->lastHeight);
}

void followSize()
{
    // AudioProcessorEditor::setScaleFactor changes the transform without moving or resizing the editor
    if (app->processor->scale != app->shownScale)
    {
        app->shownScale = app->processor->scale;
        app->window->fit();
    }

    const auto width = app->window->getWidth(), height = app->window->getHeight();

    if (width == app->lastWidth && height == app->lastHeight)
        return;

    app->lastWidth = width;
    app->lastHeight = height;
    app->bridge->sendResize (width, height);
}

void rememberAll()
{
    app->knownSession = getSession (*app->processor);
    app->knownView = getView (*app->processor);
    app->knownShared = getShared (*app->processor);
}

void receiveFrame (protocol::uint8 type, const protocol::uint8* payload, size_t size)
{
    auto& p = *app->processor;

    if (type == session)
        app->newSession = Bytes (payload, payload + size);
    else if (type == view)
        app->newView = Bytes (payload, payload + size);
    else if (type == shared)
        app->newShared = Bytes (payload, payload + size);
    else if (type == status && size == sizeof (Status))
    {
        Status now;
        std::memcpy (&now, payload, sizeof (now));
        app->lastStatus = app->now;
        p.xenv = now.x;
        p.yenv = now.y;
        p.drawSeek = now.drawSeek != 0;

        if (now.queued != 0)
            p.queuedPattern = app->knownQueue = now.queued; // the editor greys out its view
        else if (now.pattern != p.pattern->index || p.queuedPattern != 0)
            switchPattern (p, now.pattern);

        if (p.showLatencyWarning != (now.latencyWarning != 0))
        {
            p.showLatencyWarning = now.latencyWarning != 0;
            p.sendChangeMessage();
        }
    }
    else if (type == waves)
    {
        const auto count = juce::jmin (size / (2 * sizeof (float)), p.preSamples.size());
        std::vector<float> levels (2 * count);
        std::memcpy (levels.data(), payload, levels.size() * sizeof (float));
        std::copy_n (levels.begin(), count, p.preSamples.begin());
        std::copy_n (levels.begin() + (std::ptrdiff_t) count, count, p.postSamples.begin());
    }
    else if (type == monitor && size >= sizeof (double))
    {
        double position;
        std::memcpy (&position, payload, sizeof (position));
        std::vector<float> levels (juce::jmin ((size - sizeof (position)) / sizeof (float), p.monSamples.size()));
        std::memcpy (levels.data(), payload + sizeof (position), levels.size() * sizeof (float));
        std::copy (levels.begin(), levels.end(), p.monSamples.begin());
        p.monpos = position;
    }
}

/** processBlock does this in the original: the shape of the lines and which knobs are visible depend on it. */
void applyParameters()
{
    std::vector<float> values;

    for (auto* parameter : app->processor->getParameters())
        values.push_back (parameter->getValue());

    if (values != app->values)
    {
        app->values = std::move (values);
        app->processor->onSlider();
    }
}

/** The page has just opened: everything as the module has it. */
void applyModule()
{
    auto& p = *app->processor;

    if (app->newShared)
        setShared (p, *app->newShared); // also writes the settings file that the editor reads

    if (app->newSession)
        setSession (p, *app->newSession);

    if (app->newView)
        setView (p, *app->newView, false);

    if (p.sequencer->isOpen)
        p.sequencer->build();

    app->newShared.reset();
    app->newSession.reset();
    app->newView.reset();
}

void sendIfChanged (protocol::uint8 type, Bytes& known, Bytes now)
{
    if (now == known)
        return;

    known = std::move (now);
    app->bridge->sendPluginFrame (type, known.data(), known.size());
}

void sendChanges()
{
    auto& p = *app->processor;
    sendIfChanged (session, app->knownSession, getSession (p));
    sendIfChanged (view, app->knownView, getView (p));

    if (! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) // the module writes a file
        sendIfChanged (shared, app->knownShared, getShared (p));

    if (p.queuedPattern != app->knownQueue && p.queuedPattern != 0)
    {
        const auto pattern = (int32_t) p.queuedPattern;
        app->bridge->sendPluginFrame (queue, &pattern, sizeof (pattern));
    }

    if (p.queuedPattern != app->knownQueue)
        app->queuedSince = app->now;

    app->knownQueue = p.queuedPattern;

    // Neither audio nor a timer runs in the host: the module only gets to act when a message arrives
    if (p.queuedPattern != 0 && app->now - juce::jmax (app->queuedSince, app->lastStatus) > 500.0)
    {
        const auto pattern = (int32_t) p.queuedPattern;
        app->bridge->sendPluginFrame (queue, &pattern, sizeof (pattern));
        switchPattern (p, pattern - 1);
        app->knownQueue = 0;
    }
}
} // namespace

extern "C"
{
EMSCRIPTEN_KEEPALIVE void wclap_ui_set_screen (int width, int height)
{
    juce::webclap::setScreenSize (width, height);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_init (double pixelRatio)
{
    if (app != nullptr)
        return 1;

    app = new App();
    app->pixelRatio = pixelRatio;

    juce::webclap::registerFont (WebFonts::DejaVuSans_ttf, (size_t) WebFonts::DejaVuSans_ttfSize, true);
    juce::webclap::registerFont (WebFonts::DejaVuSansBold_ttf, (size_t) WebFonts::DejaVuSansBold_ttfSize);
    juce::webclap::setDesktop (16, 16, pixelRatio);

    app->juce = std::make_unique<juce::ScopedJuceInitialiser_GUI>();
    juce::File::getSpecialLocation (juce::File::commonDocumentsDirectory).createDirectory(); // where the export dialog starts

    app->processor = std::make_unique<TIME12AudioProcessor>();
    app->processor->setRateAndBufferSizeDetails (48000.0, 512);
    app->processor->prepareToPlay (48000.0, 512);

    app->bridge = std::make_unique<juce::webclap::ProcessorBridge> (*app->processor, sendToHost);
    app->bridge->onRemoteState = []
    {
        // Loading queues the state's pattern for processBlock. If the module's waits too, its status says so.
        if (auto& p = *app->processor; p.queuedPattern != 0)
            switchPattern (p, p.queuedPattern - 1);

        app->knownQueue = 0;
        app->stateLoaded = true;
    };
    app->bridge->onPluginFrame = receiveFrame;
    app->bridge->sendHello();
    return 1;
}

/** Returns the number of dirty rectangles to copy to the canvas. */
EMSCRIPTEN_KEEPALIVE int wclap_ui_frame (double timeMs)
{
    if (app == nullptr)
        return 0;

    app->now = timeMs;

    if (app->startTime < 0)
        app->startTime = timeMs;

    const auto changed = juce::webclap::tick (timeMs); // first: loading a state posts messages that change the mode
    applyParameters();

    // Without an answer from the module after a second, it shows the defaults
    if (app->newView || (app->window == nullptr && timeMs - app->startTime > 1000.0))
    {
        applyModule();
        createWindow();
        rememberAll();
        app->stateLoaded = false;
    }
    else if (app->window != nullptr)
    {
        if (std::exchange (app->stateLoaded, false))
            rememberAll();

        followSize();
        sendChanges();
    }

    app->bridge->flush();
    return changed ? (int) juce::webclap::getDirtyRects().size() : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_set_desktop (int width, int height, double pixelRatio)
{
    if (app != nullptr)
        app->pixelRatio = pixelRatio;

    juce::webclap::setDesktop (width, height, pixelRatio);
}

EMSCRIPTEN_KEEPALIVE const uint8_t* wclap_ui_framebuffer() { return juce::webclap::getFramebuffer(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_width()      { return juce::webclap::getFramebufferWidth(); }
EMSCRIPTEN_KEEPALIVE int wclap_ui_framebuffer_height()     { return juce::webclap::getFramebufferHeight(); }

/** x, y, width, height per rectangle, physical pixels. */
EMSCRIPTEN_KEEPALIVE const int* wclap_ui_dirty_rects()
{
    return reinterpret_cast<const int*> (juce::webclap::getDirtyRects().data());
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_mouse (int type, float x, float y, int buttons, int modifiers)
{
    juce::webclap::mouse ((juce::webclap::MouseEventType) type, x, y, buttons, modifiers);
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_wheel (float x, float y, float deltaX, float deltaY, int isSmooth, int modifiers)
{
    return juce::webclap::wheel (x, y, deltaX, deltaY, isSmooth != 0, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE int wclap_ui_key (int isDown, int keyCode, int textCharacter, int modifiers)
{
    return juce::webclap::key (isDown != 0, keyCode, (juce::juce_wchar) textCharacter, modifiers) ? 1 : 0;
}

EMSCRIPTEN_KEEPALIVE void wclap_ui_focus (int hasFocus) { juce::webclap::focus (hasFocus != 0); }

EMSCRIPTEN_KEEPALIVE void wclap_ui_clipboard (const char* utf8)
{
    juce::webclap::setClipboardText (juce::String::fromUTF8 (utf8));
}

/** A protocol frame from the DSP side (relayed by the host). */
EMSCRIPTEN_KEEPALIVE void wclap_ui_receive (const uint8_t* data, int size)
{
    if (app != nullptr)
        app->bridge->receive (data, (size_t) size);
}

/** Parameter list as JSON, for test hosts that have no DSP module to ask. Not part of the protocol. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_describe()
{
    static std::string json;

    if (app == nullptr)
        return "[]";

    juce::Array<juce::var> list;

    for (auto* parameter : app->processor->getParameters())
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("id", (juce::int64) juce::webclap::ProcessorBridge::clapIdFor (*parameter));
        object->setProperty ("name", parameter->getName (64));
        object->setProperty ("value", parameter->getValue());
        object->setProperty ("text", parameter->getCurrentValueAsText());
        list.add (juce::var (object));
    }

    json = juce::JSON::toString (juce::var (list), true).toStdString();
    return json.c_str();
}

/** Display text for a normalised value, for the same test hosts. */
EMSCRIPTEN_KEEPALIVE const char* wclap_ui_value_text (uint32_t clapId, double value)
{
    static std::string text;

    if (app == nullptr)
        return "";

    if (auto* parameter = app->bridge->findParameter (clapId))
        text = parameter->getText ((float) value, 32).toStdString();
    else
        text.clear();

    return text.c_str();
}
}
