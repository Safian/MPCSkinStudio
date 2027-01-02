# Restyling an existing skin

The agent's restyle mode changes how a skin looks and nothing else. It works on a skin folder: `TUI.json` with its
imports and pictures, and `colors.json` when the plugin reads a theme.

1. **Inventory** (`lib/core/scene/restyle.dart`): every part of every page and popup, with its colours, pictures
   and the selector positions that show it.
2. **Spec**: the model answers with JSON only.
   - `colors`: a skin colour replaced everywhere.
   - `inks`: a colour replaced inside the components matching a name pattern.
   - `theme`: `colors.json` tokens, which colour what the plugin draws.
   - `pictures`: the first matching rule wins: `keep`, `tint`, `material`, `window` or `knob`. Size,
     transparency and baked detail are kept; `knob` redraws rotating strips.
3. **Repaint** (`lib/scene/restyle_renderer.dart`). Pictures the plugin reads to find a page (marker, sentinel,
   instance) are never changed. Package hashes in `manifest.json` are renewed.
4. **Checks**: only colours, pictures and hashes differ; nothing visible before is invisible now; no opaque text
   sits on a ground of about its own brightness; the given theme colour pairs keep a contrast of 3. Findings go
   back to the model.

Limits: the model's page pictures show the skin alone, in the selector state that reveals the most. What the
plugin draws is missing there, so such faults have to be described in the request, and the result still needs a
look on a device.

`tool/restyle_run.dart` runs it with any model behind a command line tool and writes the skin, the pages and a
log of every step; its head lists the settings.
