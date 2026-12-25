# TIME-12

A WCLAP port of [TIME-12](https://github.com/tiagolr/time12) by tilr (GPL-3.0, release v1.2.3). It is not an official build.

Build: `scripts/build-port.sh ../time12` in `circuit-forge`. No submodules are needed.

## What works

Tried by script in the kit's test page, in Chromium, WebKit and Firefox:

- drawing in a pattern, undo and redo; what is drawn is heard and is in the state
- choosing a pattern in the editor, by a note on channel 10 and by the parameter
- loading presets, Init, exporting and importing patterns
- the audio trigger's page, options, point mode
- saving and loading the state in an open editor
- UI scale, resizing, and the size after reopening

Only in Chromium: the sequencer (drawing, applying, reopening while it is open), painting, editing a paint pattern.

The sound was compared natively with the original's, bit for bit: all 79 programs with each of the three triggers, and 34 other
settings and states. There is no difference.

## What doesn't

- The sidechain input: the kit gives a plugin only its main input, so "Sidechain" hears nothing.
- MIDI output (the envelope as CC, notes of the audio trigger): the kit has none.
- The kit doesn't tell the plugin the host's loop points.
- Undo steps and the copied pattern are lost when the editor closes: they live in the page.
- Scale, size and paint patterns belong to the original's settings file. Without a folder from the host they last as long as the
  instance.
- Changing patterns or the tempo allocates memory and takes locks on the audio thread, as in the original.

Not tested: the page in a native host, long sessions.

## How the editor is connected

Patterns, the sequencer and most options are not parameters. `sync.h` has the messages that carry them between the module and the
page, with exact numbers: the state rounds points to six digits.

## What was changed

In the original's sources:

- `createEditor()` returns nothing with `TIME12_HEADLESS`: `module.wasm` plays and has no editor, `ui.wasm` holds a second processor
  that is only edited and shown.
- A state saved while a chosen pattern still waits for audio names that pattern, not the one before.
- Skew and release tension of the sequencer's cells were swapped when a state was loaded.
- No MIDI messages are made if the plugin has no MIDI output.
- `Pattern::setPoints()` and a getter for a pattern, `#include <algorithm>` in `Delay.h`.
- Menus follow the UI scale, the point mode's menu follows a loaded state, the button of message boxes is readable.

The page's window has a handle in its lower right corner, as it has no border to drag.

## Licences in the source tree

- The curve between two points is based on SimpleSide (GPL-3.0-or-later), as a comment in `Pattern.cpp` says.
- The font is Ubuntu Medium (Ubuntu font licence).
