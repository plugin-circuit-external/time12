/*
    What TIME-12's editor (ui.wasm) and its sound (module.wasm) exchange beside parameters and state. Each has a
    TIME12AudioProcessor, only the module's processes audio.

        session  both       the patterns, the sequencer and all settings of the plugin's state that aren't parameters. As
                            exact doubles: the state rounds them to six digits. The page sends it when something in it
                            has changed, the module when a page opens.
        view     both       what the original keeps in its processor while the editor is closed: paint or sequencer mode
                            and their tools, visible knobs. And the widths of the displays, which the module draws into.
        shared   both       the original's settings file: UI scale, size and paint patterns
        queue    UI -> DSP  i32 pattern 1..12, chosen in the editor
        status   DSP -> UI  the pattern that plays, the one that waits, the position. About 30 times a second.
        waves    DSP -> UI  f32 levels before and after the effect, for the pattern view
        monitor  DSP -> UI  f64 position, f32 levels: the display of the audio trigger, while it is visible

    Everything here runs on the main thread. The audio thread sees points only through Pattern's own locks.
*/

#pragma once

#include <wclap_juce/protocol.h>

#include "PluginProcessor.h"

#include <optional>

namespace time12_webclap
{
namespace protocol = juce::webclap::protocol;
using Bytes = std::vector<std::uint8_t>;

enum Frame : protocol::uint8
{
    session = protocol::firstPluginType,
    view,
    shared,
    queue,
    status,
    waves,
    monitor
};

struct Status
{
    int32_t pattern, queued, drawSeek, latencyWarning; // pattern from 0, queued from 1 and 0 for none
    double x, y;
};

constexpr int numPatterns = 12;

//==============================================================================
/** A frame's payload, without the header of protocol::Writer. */
struct Writer : private protocol::Writer
{
    Writer() : protocol::Writer (0) { bytes.clear(); }

    void number (int v) { u32 ((protocol::uint32) v); }
    void real (double v) { f64 (v); }

    void points (const std::vector<PPoint>& all)
    {
        number ((int) all.size());

        for (const auto& p : all)
        {
            real (p.x);
            real (p.y);
            real (p.tension);
            number (p.type);
        }
    }

    Bytes take() { return std::move (bytes); }
};

struct Reader : private protocol::Reader
{
    explicit Reader (const Bytes& bytes) : protocol::Reader (bytes.data(), bytes.size()) {}

    using protocol::Reader::ok;

    int number() { return get<int32_t>(); }
    double real() { return get<double>(); }

    int count (size_t itemSize)
    {
        const auto n = number();
        ok = ok && n >= 0 && has ((size_t) n * itemSize);
        return ok ? n : 0;
    }

    std::vector<PPoint> points()
    {
        Pattern numbered (-1); // gives every point the id the editor needs

        for (auto n = count (28); n > 0; --n)
        {
            const auto x = real(), y = real(), tension = real();
            numbered.insertPoint (x, y, tension, number(), false);
        }

        return numbered.points;
    }
};

inline bool samePoints (const std::vector<PPoint>& a, const std::vector<PPoint>& b)
{
    return std::equal (a.begin(), a.end(), b.begin(), b.end(), [] (const PPoint& p, const PPoint& q)
    {
        return p.x == q.x && p.y == q.y && p.tension == q.tension && p.type == q.type;
    });
}

inline void setPoints (Pattern& pattern, std::vector<PPoint> points)
{
    if (samePoints (pattern.points, points))
        return;

    pattern.setPoints (std::move (points));
    pattern.buildSegments();
}

//==============================================================================
inline Bytes getSession (TIME12AudioProcessor& p)
{
    Writer w;

    for (const int v : { p.currentProgram, (int) p.alwaysPlaying, (int) p.dualSmooth, (int) p.dualTension, p.midiTriggerChn,
                         p.triggerChn, (int) p.useMonitor, (int) p.useSidechain, (int) p.audioIgnoreHitsWhilePlaying,
                         p.outputCC, p.outputCCChan, p.outputATMIDI, (int) p.bipolarCC, (int) p.outputCV, p.paintTool,
                         p.paintPage, p.pointMode, p.linkSeqToGrid, (int) p.anoise })
        w.number (v);

    const auto& s = *p.sequencer;
    w.number (s.isOpen);
    w.number (s.isOpen ? s.patternIdx : -1);
    w.points (s.isOpen ? s.backup : std::vector<PPoint>());
    w.number ((int) s.cells.size());

    for (const auto& c : s.cells)
    {
        for (const int v : { (int) c.shape, (int) c.lshape, c.ptool, (int) c.invertx })
            w.number (v);

        for (const auto v : { c.minx, c.maxx, c.miny, c.maxy, c.tenatt, c.tenrel, c.skew })
            w.real (v);
    }

    for (int i = 0; i < numPatterns; ++i)
        w.points (p.getPattern (i)->points);

    return w.take();
}

inline void setSession (TIME12AudioProcessor& p, const Bytes& bytes)
{
    Reader r (bytes);
    int settings[19];

    for (auto& v : settings)
        v = r.number();

    const auto isOpen = r.number() != 0;
    const auto patternIdx = r.number();
    auto backup = r.points();
    std::vector<Cell> cells ((size_t) r.count (72));

    for (auto& c : cells)
    {
        c.shape = (CellShape) r.number();
        c.lshape = (CellShape) r.number();
        c.ptool = juce::jlimit (0, globals::PAINT_PATS - 1, r.number());
        c.invertx = r.number() != 0;

        for (auto* v : { &c.minx, &c.maxx, &c.miny, &c.maxy, &c.tenatt, &c.tenrel, &c.skew })
            *v = r.real();
    }

    std::vector<PPoint> patterns[numPatterns];

    for (auto& points : patterns)
        points = r.points();

    if (! r.ok)
        return;

    const auto* v = settings;
    p.currentProgram = *v++;
    p.alwaysPlaying = *v++ != 0;
    p.dualSmooth = *v++ != 0;
    const auto dualTension = *v++ != 0;
    p.midiTriggerChn = *v++;
    p.triggerChn = *v++;
    p.useMonitor = *v++ != 0;
    p.useSidechain = *v++ != 0;
    p.audioIgnoreHitsWhilePlaying = *v++ != 0;
    p.outputCC = *v++;
    p.outputCCChan = *v++;
    p.outputATMIDI = *v++;
    p.bipolarCC = *v++ != 0;
    p.outputCV = *v++ != 0;
    p.paintTool = juce::jlimit (0, globals::PAINT_PATS - 1, *v++);
    p.paintPage = *v++;
    p.pointMode = *v++;
    p.linkSeqToGrid = *v++;
    const auto antiNoise = (ANoise) juce::jlimit (0, 3, *v++);

    if (antiNoise != p.anoise)
        p.setAntiNoise (antiNoise);

    // The audio thread closes an open sequencer when the pattern changes: what it needs for that comes first
    auto& s = *p.sequencer;
    s.cells = std::move (cells);

    if (isOpen)
    {
        if (! samePoints (s.backup, backup))
            s.backup = std::move (backup);

        s.patternIdx = patternIdx;
    }

    s.isOpen = isOpen;

    for (int i = 0; i < numPatterns; ++i)
        setPoints (*p.getPattern (i), std::move (patterns[i]));

    if (dualTension != p.dualTension)
    {
        p.dualTension = dualTension;
        p.onTensionChange();
    }
}

//==============================================================================
inline Bytes getView (TIME12AudioProcessor& p)
{
    Writer w;

    for (const int v : { (int) p.uimode, (int) p.luimode, (int) p.showKnobs, (int) p.showAudioKnobs, (int) p.sequencer->selectedShape,
                         (int) p.sequencer->editMode, p.viewW, p.monW })
        w.number (v);

    return w.take();
}

/** On the page's side: the widths there come from its own components. */
inline void setView (TIME12AudioProcessor& p, const Bytes& bytes, bool withWidths)
{
    Reader r (bytes);
    int v[8];

    for (auto& number : v)
        number = r.number();

    if (! r.ok)
        return;

    auto& s = *p.sequencer;
    p.uimode = (UIMode) v[0];
    p.luimode = (UIMode) v[1];
    p.showKnobs = v[2] != 0;
    p.showAudioKnobs = v[3] != 0;
    s.selectedShape = (CellShape) v[4];
    s.editMode = (SeqEditMode) v[5];

    // As setUIMode does, which would also rebuild the sequencer's pattern
    p.showSequencer = p.uimode == UIMode::Seq;
    p.showPaintWidget = p.uimode == UIMode::Paint || p.uimode == UIMode::PaintEdit
                     || (p.uimode == UIMode::Seq && s.selectedShape == CellShape::SPTool);
    p.viewPattern = p.uimode == UIMode::PaintEdit ? p.getPaintPatern (p.paintTool) : p.pattern;

    if (withWidths)
    {
        p.viewW = juce::jlimit (1, globals::MAX_PLUG_WIDTH - 1, v[6]);
        p.monW = juce::jlimit (1, globals::MAX_PLUG_WIDTH - 1, v[7]);
    }
}

//==============================================================================
inline Bytes getShared (TIME12AudioProcessor& p)
{
    Writer w;
    w.real (p.scale);
    w.number (p.plugWidth);
    w.number (p.plugHeight);

    for (int i = 0; i < globals::PAINT_PATS; ++i)
        w.points (p.getPaintPatern (i)->points);

    return w.take();
}

inline void setShared (TIME12AudioProcessor& p, const Bytes& bytes)
{
    Reader r (bytes);
    const auto scale = r.real();
    const auto width = r.number(), height = r.number();
    std::vector<PPoint> patterns[globals::PAINT_PATS];

    for (auto& points : patterns)
        points = r.points();

    if (! r.ok)
        return;

    p.scale = (float) juce::jlimit (1.0, 2.0, scale);
    p.plugWidth = juce::jlimit (globals::PLUG_WIDTH, globals::MAX_PLUG_WIDTH, width);
    p.plugHeight = juce::jlimit (globals::PLUG_HEIGHT, globals::MAX_PLUG_HEIGHT, height);

    for (int i = 0; i < globals::PAINT_PATS; ++i)
        setPoints (*p.getPaintPatern (i), std::move (patterns[i]));

    p.saveSettings();
}

//==============================================================================
/** What processBlock does with a queued pattern. */
inline void switchPattern (TIME12AudioProcessor& p, int index)
{
    if (p.sequencer->isOpen)
    {
        p.sequencer->close();
        p.setUIMode (UIMode::Normal);
    }

    p.pattern = p.getPattern (juce::jlimit (0, numPatterns - 1, index));
    p.viewPattern = p.pattern;
    const auto t = p.getTensionParameters();
    p.pattern->setTension (t.tension, t.tensionAtk, t.tensionRel, t.dualTension);
    p.pattern->buildSegments();
    p.queuedPattern = 0;
    p.sendChangeMessage();
}
} // namespace time12_webclap
