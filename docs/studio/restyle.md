# Restyling an existing skin

The agent's restyle mode changes how a skin looks and nothing else. It works on a skin folder: `TUI.json` with its
imports and pictures, and `colors.json` when the plugin reads a theme.

1. **Inventory** (`lib/core/scene/restyle.dart`): every part of every page and popup, with its colours, pictures
   and the selector positions that show it.
2. **Spec**: the model answers with JSON only.
   - `colors`: a skin colour replaced everywhere.
   - `inks`: a colour replaced inside the components matching a name pattern.
   - `theme`: `colors.json` tokens, which colour what the plugin draws.
   - `pictures`: the first matching rule wins: `keep`, `tint`, `material`, `window`, `knob`, `key` or `veil`. Size is
     kept, and so is baked detail; `knob` redraws rotating strips and `key` puts a key body under a label.
     `veil` gives every place of a switched off veil its own picture of the bare ground there (background, plates,
     value windows and graph grounds), so the veil only fades the controls and is never seen as a box or a slab.
     A placed veil definition gets a copy of itself, `<definition>@<hash>`, for its picture.
   - `backdrops`: windows, plates, names and screws painted into a page's background picture, for what the skin
     lacks compared with the example. `surface` copies a rectangle of another page's background, to repair a page
     so that it matches the others; large new plates on a page with its own surface are refused.
   - `fixes`: for each requested fault, whether it was fixed and what was changed for it.
3. **Repaint** (`lib/scene/restyle_renderer.dart`). Pictures the plugin reads to find a page (marker, sentinel,
   instance) are never changed. Package hashes in `manifest.json` are renewed.
4. **Checks**, whose findings go back to the model:
   - only colours, pictures, backdrops, veil copies and hashes differ;
   - nothing visible before is invisible now, and no shape that had edges is flat;
   - no switched off veil shows as a box over bare ground or as a slab over a graph;
   - no opaque text sits on a ground of about its own brightness, no backdrop text runs into a control;
   - the given theme colour pairs keep a contrast of 3;
   - a repainted faceplate is not much coarser than the example;
   - baked button labels keep their distance from the ground under them;
   - the first page has about the balance of dark and light of the example picture;
   - every requested fault is answered, and what it says it changed did change; no rule matches nothing.

A spec that cannot be applied costs no round (up to two). The result with the fewest problems is kept, not the
last one, and its note says when problems remain.

5. **Verification**: when faults were requested, a second call without the agent's claims compares the pages
   before and after, and every fault that still shows is a finding.

Limits: the model's page pictures show the skin alone, in the selector state that reveals the most. What the
plugin draws is missing there, so such faults have to be described in the request, and the result still needs a
look on a device.

`tool/restyle_run.dart` runs it with any model behind a command line tool and writes the skin, the pages and a
log of every step; its head lists the settings.
