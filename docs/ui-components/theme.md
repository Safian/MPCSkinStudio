# Theme (theme.h)

## What it is
The shared table (`struct Look`) supplies graph colours, gradients, line widths, type sizes, radii and spacing. Its values come from the same token files as native components. Three looks are three tables, not branches in the code. Next to it the level of detail (`struct Detail`): how much of a display is drawn.

## Header and types
`shell-mpc/ui/theme.h`, namespace `synthyboy_mpc::ui::theme`. Storage for `kNativeCanvas`, `kPageTitleSize`, `kLook1` (`"neon"`, the reference), `kLook2` (`"aurora"`, calmer), `kLook3` (`"plasma"`, boldest), plus `kDetailFull`, `kDetailReduced`. `shell-mpc/ui/theme_loader.h` + `shell-mpc/ui/theme_json.h` load the values once at plugin start from `Content/colors.json` + `Content/sizes.json`.

## Token source and loading

The tokens live only in `components/colors.json` and `components/sizes.json`. `components/colors.json` owns `surface.canvas` and the `theme.<look>.<field>[.<index>]` RGB values; `components/sizes.json` owns `font.page_title` and the `theme.<look>` metric tables. Both files are shipped in `Content/` of the MPC package and read once when the plugin starts (on the instance-creating thread, before any drawing). A package without them or missing any required token is rejected by `scripts/validate_synthyboy_skin.py`, and missing or incomplete files fail plugin instance creation without fallback defaults. Fixed background PNG assets are not rewritten in the reference skin.

## Neon and Studio skin packages

The editable reference layout lives in `skin/`. The Neon archive renders it
as a graphite digital instrument with bright cyan/violet signal rings,
bevelled encoders, recessed numeric fields, shaded buttons, metallic fader
caps and dark LED meters. Neon Light uses the same mechanical artwork on a
silver aluminium ground, with dark-readable captions and saturated signal colours.
Ebony uses dark walnut/ebony-inspired colours and procedural wood grain on
the rotary faces. Porcelain uses ivory glazed ceramic faces and cobalt accents.
Both reuse the existing hardware control geometry; their palette overrides
inherit from Studio and Neon Light respectively.
Studio is a separate warm metal look, not a second
layout. The colour overrides live in `components/colors.json` under
`variants.neon`, `variants.neon-light` and
`variants.studio`; `components/style.py` resolves them before the native
recipes run. Its stationary metal rotary face is drawn by the shared Level
recipe; the host's rotating pointer and the original control geometry stay
unchanged. The meter recipe uses Studio phosphor colours.

The reference generator prepares five ZIP palettes: Neon, Neon Light, Studio,
Ebony and Porcelain. Skin Studio bundles the prepared Studio reference so the
editor can load it directly.

Generate all archives into a new output directory:

```sh
python3 scripts/build-studio-skin.py --all build/skin-archives
```

For a single archive use `--variant neon` or
`--variant neon-light`, `--variant studio`, `--variant ebony` or
`--variant porcelain` and an output filename.

The script regenerates registered components in a temporary copy, checks the
generator result, retints Studio's remaining artwork, and removes unreferenced
staged pictures. It validates layouts, palette roles, the functional UI contract,
the Q-Link map, hardware detector pictures and archive checksums. An unresolved
functional change fails the build rather than being silently repaired.
All archives must pass before the output directory is published; the checkout
and existing archives are not modified. The Studio palette supplies the default
GPU look through the existing `theme.neon` token slots in the package.

The generated reference archives serve the build and preview workflow. The
editor's native skin export is a plain ZIP. See the [editor format guide](../../docs/studio/formats.md#package-and-compatibility).

## State fields (struct Look)
| Group | Fields |
|---|---|
| name | `name` (`const char*`: `"neon"`, `"aurora"`, `"plasma"`) |
| surfaces | `bg0`, `bg1` (ground top, bottom), `panel0`, `panel1` (block fill), `keyline`, `keylineHi`, `track`, `grid` |
| ink | `text`, `textDim`, `textFaint`, `onBright`, `q` (the Q-Link group colour, yellow `0xffc23d` in all looks) |
| gradients and colours | `flow[4]` (the main signal gradient), `inst[5]` (Sub, A, B, C, Noise), `src[kNumSources = 8]` (env, lfo, velocity, key, wheel, pressure, macro, random), `env[2]`, `lfo[2]`, `filter[2]`, `negative` |
| strokes | `curve`, `curveHi`, `curveBack`, `hair`, `arcTrack`, `arcValue`, `arcMod` (fractions of the dial diameter), `frame` |
| light | `backGlow`, `afterglow` |
| type (pixels per em) | `fTitle` 28, `fValue` 24, `fLabel` 15, `fItem` 22, `fSmall` 12, `fMin` 9 |
| type faces | `faceTitle`, `faceValue`, `faceLabel`, `faceItem`, `faceSmall`: the weight of each size, `regular` or `bold`, the two faces of the UI font atlas (`sdf::Face`; the native labels use the host font in any of its styles). Every look: `bold`, except `faceSmall` `regular`. A text takes size and face from its token, e.g. `pen.textLeft (box, s, T.fSmall, col, T.fMin, T.faceSmall)`; a call without a face draws Bold. |
| shape | `rBlock`, `rControl`, `rChip`, `gap`, `pad` |
| wave view | `waveViewSwitchMs` |
Colours are `0xRRGGBB`; alpha is the drawing's business (`theme::rgba (rgb, a)` makes `0xRRGGBBAA`).

`Detail`: `name`, `stackFrames` (wavetable frames the STACK view shows behind the current one; the 2D view shows none), `unisonHairs`, `spectrum`, `glow`, `afterglow`. "full" = 7, 6, true, true, true; "reduced" = 3, 2, false, false, false.

## Functions
| Function | Meaning |
|---|---|
| `L()` | the active `Look` (read on every draw) |
| `setLook (n)` | 1 to 3, anything else = 1; one pointer assignment |
| `D()`, `detailLevel()`, `setDetail (n)` | the active detail; 1 = full, 2 = reduced |
| `sourceColour (name)` | colour of a modulation source by its short name (ENV, LFO, VEL, KEY, MOD, PRES, MAC, RND; unknown names get a stable colour of the table) |
| `instanceColour (i)` | 0 Sub, 1 A, 2 B, 3 C, 4 Noise |
| `mix (a, b, t)` | mixes two `0xRRGGBB` colours |

**The inactive look.** A component of a switched-off thing (an oscillator that is off) is drawn grey: `Component::setInactive (true)` (a composite hands it to its parts, `QGroup::setInactive` does the frame and the chips). The pen then turns every colour into a grey of its own brightness at `Pen::kInactivePercent` (70) percent (`Pen::inactiveGrey (rgba)`); alpha stays. The component stays operable (it is not `setEnabled (false)`, which dims by alpha). One rule for every component; displays that draw their own colours (the oscillator picture) call `Pen::inactiveGrey` on their instance colour.

Components read the look through `colour::` (core.h) or `theme::L()`; `Pen::look()` returns it.

## Size
Not applicable.

## Touch and knob behaviour
Not applicable.

## Q-Link
`Look::q` is the only yellow. Use it for Q frames and chips only (rule).

## Options and variants
Add a look: add a `Look` table (all fields, in order) and one case in `setLook`. A new type size is a new field, not a literal in a component.

## Minimal example
```cpp
theme::setLook (2);                               // calmer look, takes effect on the next draw
const theme::Look& T = theme::L();
pen.text (x, y, T.fValue, "VALUE", colour::rgba (T.text));
```
The overlay reads the look from the file `/tmp/synthyboy-overlay-look` once a second and the detail from `/tmp/synthyboy-overlay-detail`.

## Used on
Every component. `shell-mpc/overlay/page_view.h` uses `ui::theme::L()` for the ground of a page.

## Limits and pitfalls
- `g_look` and `g_detail` are plain global pointers, not atomics: set them from the thread that draws, or before drawing starts.
- Never write a colour literal in a component; add it to the table (and to all three looks).
