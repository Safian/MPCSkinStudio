# Native block panel (PANEL)

A labelled card that groups the controls of one screen block (Master: OUTPUT, PITCH, VOICES, GLIDE, SCALE, TUNING, MPE; Voice: SEQUENCE, RANDOM, SCALING, TARGETS). Source: [`components/native/panel/panel.py`](../../components/native/panel/panel.py).

![Panel](../../components/native/panel/img/catalog-panel.png)

- **Drawing:** drawn by the host from plain fills only: fill `surface.panel`, a 1 px border `panel.border` (four shared `keyline` definitions), the title as a native Text label in the colour `text.caption` (`panel.title`: x 14, y 4, height 28, font 16). No image file, no texture memory.
- **Behaviour:** takes no touch and has no focus (`ignoreMousePresses`, `acceptsHWFocus: No`). On the tab the panels are first in the list, so every control, marker and caption lies above them.
- **API:** `panel_definitions([(kind, (w, h), title, subtitle)], keyline=...)` returns the definitions (each page with its own `keyline` name, because the skin registers a name only once); `panel_entry(name, kind, rect, gates=...)` places one; because of the Key 61 the passive element also gets a valid model (`Parameter 0`).
- **Placement from data:** the rectangles of the panels are in the C++ layout header of the screen (`shell-mpc/ui/master_native_layout.h`, `shell-mpc/ui/voice_native_layout.h`), the same place from which the C++ Q/state adapters take their blocks.
- **Inset panel (Osc page):** on the page itself the panel is TWO shapes and a label (3 nodes): the border colour (`panel.border`) rectangle, on it the `surface.panel` fill 1 px further in, then the title (`osc.font_em.panel_title` = 18 px, `text.caption`): `panel.inset_panel_parts(rect, title, title_handle=...)`. The block that carries its controls IS the panel (`panel.framed_definition(size, children, title)`: the definition's own background is the border colour, its first child the fill, then the title and the controls, 2 nodes). The title can be a static text or the name of a handle (`Title` / `Caption`). The host draws only a plain rectangle: the corners are square (rounded corners would need one picture per panel size, which the thin-graphics rule forbids).
- **State:** not yet approved in the catalogue (`catalog.json`: `approved: false`); it is checked on the device.

The stacked variant of the shared name-value field was made for the same redesign: [name-value.md](name-value.md).
