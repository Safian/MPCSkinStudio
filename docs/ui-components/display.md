# Oscillator display and LFO display (display.h, lfo_display.h)

## What it is
The pictures of an oscillator (a wave, a wavetable stack, unison voices, a sample band with loop range and grain window, noise) and of an LFO (one cycle, the lead-in of rise and delay, the trace of a random LFO). They are FUNCTIONS over a plain data struct, not `Component` classes: no touch, no state of their own, nothing that knows an engine. Use them for the display rectangle of a page. Also `display::drawModule` for the small envelope and LFO panels of the compact view.

## Header and types
`shell-mpc/ui/display.h`, namespace `synthyboy_mpc::ui::display`: `Data`, `Module`, `draw`, `drawLive`, `drawModule`, `drawModuleLive`, helpers `stopsOf`, `cycleCrop`, `smoothCycle`, `framesDiffer`, `noiseShape`.
`shell-mpc/ui/lfo_display.h`, namespace `synthyboy_mpc::ui::lfodisplay`: `Data`, `draw`, `drawLive`, `plotRect`, `stripRect`, `leadWidth`, `hasLeadStrip`, `rowOf`, `colOf`, `restPath`.

## State fields: display::Data
| Field | Meaning | Default |
|---|---|---|
| `kind` | `None, Wave, MinMax, Spectrum, Message, Noise` | `None` |
| `cycle`, `cycleMax`, `n` | wave: `n` samples of one period (-1 to 1); MinMax: lower and upper row; Spectrum: dB values | null, 0 |
| `stack[kMaxStack = 32]`, `numStack`, `pos` | wavetable frames of the STACK view (`stack`, `Detail::stackFrames`) at i / (num - 1), and the current position 0 to 1; the owner fills the frames only while the STACK view is shown (2D: none) | none |
| `voices`, `detune`, `blend` | unison hairlines around the current wave (drawn in 2D and STACK) | 1, 0, 0 |
| `loopOn`, `loopStart`, `loopEnd`, `grain`, `grainPos`, `grainSize`, `playhead` | sample and granular marks (`playhead` < 0 = unknown) | false, 0, 1, false, 0, 0, -1 |
| `heads[kMaxHeads = 8]`, `numGrainsLive`, `liveGrainPos[32]`, `liveGrainLife[32]`, `phases[8]`, `noiseHead` | live read-outs of the engine (all optional, < 0 = none) | none |
| `spectrum`, `numSpectrum` | the faint spectrum under a wave (magnitudes 0 to 1) | null |
| `colour` | the instance colour `0xRRGGBB` | `0x2ee6f0` |
| `message` | text for `Kind::Message` | "" |
| `noiseColour`, `dim` | noise picture 0 (white) to 8; `dim` = source switched off (a veil and an OFF tag) | 0, false |
| `stackWeight` | the blend of the two wave views (`Kind::Wave`), 0 to 1: 0 = **2D** (the current wave only), 1 = **STACK** (the table's frames stacked with a vertical offset and fade). Between 0 and 1 are the frames of a view switch (below). The weight has no effect when the frames are not given or do not differ from the current wave | 0 |
| `area` | the plot area the picture is drawn in, edge to edge (the Play page: `playrows::plotRect (display)`, below the header band that holds the power button and the route choice); empty = the display rectangle with its 8 px margin (the full screens and pages) | empty |

`display::Module`: `rect`, `plot`, `env` (true = envelope), `highlighted`, `title`, `v` (n values 0 to 1), `n`, `dot` (< 0 = none).
`lfodisplay::Data`: `kind { None, Shape, Random }`, `y`, `n` (one cycle, -1 to 1), `delayShare`, `riseShare`, `gridX`, `gridY`, `loopX`, `phase`, `envelope`, `numCursors`, `cx[]`, `cy[]`, `trace`, `traceN`, `traceHasSignal`, `traceMarkerCached`, `style` (0 to 4), `label`, `dim`, `area`, `editing`. A display whose `area` is not empty (`isCompact`: the Play page's third, whose owner sets `area = playrows::plotRect (display)`; empty = the whole rectangle, as the full page and the shape editor draw) is the Play-page form: `plotRect` is `area` (the lead-in strip is the top of it), `stripRect` lies in it; the full page and the shape editor (`editing`) keep their rectangle.

## Size
The Play page's displays have a header band at the top (`playrows::kBandH`, 72 px) with the header controls in it; the picture is drawn below it (`display::Data::area`, `lfodisplay::plotRect` of the Play page, `EnvGraph::plotArea`), so no curve runs under a header control. The functions take the rectangle: `display::draw (sb, rect, data, cached = true)`. No minimum is enforced; the pages give them the display rectangle (`playrows::displayRect (third)`, 292 px high on the Play page).

## Touch and knob behaviour
`display::draw` itself has no touch. On the standalone OSC tab root page (`shell-mpc/overlay/osc_page.h`), when the oscillator is a multi-frame wavetable (`Kind::wavetable`, not `Sub`, and `framesDiffer` is true), the host draws the wave view radio group (skin buttons `oscWaveViewButtons` and `oscWaveViewHit`, 2D and STACK, handle `kOscWaveView`) in the 56 px slot inside the bottom-right corner of `osc_.displayRect()` (`oscmodel::abcpage::waveViewSlot`, `kWaveViewInset` = 12 px from the frame); the plugin publishes `kOscWaveViewShown` (exact 0/1) for it. The plugin's picture stays out of the slot: `OscPageUi::draw` ends the plot area at the slot's top and passes only the two faces (`abcpage::waveViewFaces`, inside the frame) as `Data::nativeHole`, so the frame line and the ground run whole around the group and only the faces are left to the host. The host writes `kOscWaveView` into `IInstanceView::tabView(kTabViewWaveView)` (chunk-saved `mpcTabView.waveView`, default `0`) and the display follows it at the next update; the group stays operable when the oscillator is off (rule 18). The Play page's compact oscillator view (`PlayView`) uses the same `OscDisplay` and draws the shared view, without buttons.

## The two wave views and the switch animation
- **2D** (`waveView` 0): the display shows the current wave, grid, unison traces and live read-outs. On a table or shape change in either view, `OscDisplay` compares five fixed probe curves with one another to determine whether STACK is available. WT POS controls the current curve and highlight. The probe curves are used only for the availability decision.
- **STACK** (`waveView` 1): the old stacked picture: `Detail::stackFrames` frames (7 full / 3 reduced) behind the current wave over the same x range with a vertical offset and a fade, the frames near `pos` lit. `Detail::stackFrames` is used by this view only.
- **Switch animation**: a change of the view moves the weight from where it is to the new view's (`weight = lerp (old, new, smoothstep (t / waveViewSwitchMs))`, token `waveViewSwitchMs`, 220 ms, in all three looks and `components/sizes.json`). The frames are drawn between the 2D place of the current wave (weight 0: collapsed onto it, invisible, alpha 0) and their own place (weight 1): y offset and amplitude interpolate, their alpha is multiplied by the weight. A switch during a switch continues from where the picture is. `OscDisplay` computes the frames the blend needs when the switch starts (they are needed from the first animated picture), drops them when the animation ends in 2D, draws the data hot (not cached) and reports a change on every update while it runs, so the page asks for a picture each frame (the page's scene hash follows the moving geometry); after it the data is cached again once it has settled. A display that was not updated for 500 ms (`kStaleMs`: its page was not on screen) adopts a changed view without animating. Nothing is allocated in `draw`: the frame buffers are resized in `update`.

## Q-Link
Not applicable.

## Options and variants
- `cached` true: the data is a cached cell (drawn again only when the data changes); false: drawn with the picture each time (a display whose data changes every picture, a knob dragged along a wavetable position).
- `drawLive (sb, rect, data)` draws the live readouts over `draw`. When the RND trace settles, `traceMarkerCached` folds its last marker into the cached trace. `traceHasSignal` keeps a real flat trace visible in place of the resting style illustration.
- Level of detail (`theme::D()`): "full" has 7 STACK frames (`stackFrames`), 6 unison hairlines, spectrum and glow; "reduced" has 3 STACK frames, 2 unison hairlines, no spectrum, no glow. The 2D view has no frames at either level.
- Wave view Look token (`theme::Look` in `theme.h` / `components/sizes.json`, loaded at startup by `theme_loader.h`): `waveViewSwitchMs` (220), the duration of the animated switch between the two views.
- A new display kind: add a `Kind` and a case in `draw`.

## Minimal example
```cpp
display::Data d;
d.kind = display::Data::Kind::Wave;
d.cycle = cycleSamples;  d.n = 256;          // owner's array, one period
d.colour = theme::instanceColour (1);
display::draw (sb, displayRect, d);          // the block and the curve
display::drawLive (sb, displayRect, d);      // read heads and grains, if any

lfodisplay::Data l;
l.kind = lfodisplay::Data::Kind::Shape;
l.y = shapeSamples;  l.n = 128;
lfodisplay::draw (sb, lfoRect, l);
```

## Used on
`shell-mpc/overlay/osc_display.h` (builds `display::Data` from the engine's cycle), `osc_ui.h`, `play_view.h` and `lfo_ui.h` (`lfodisplay::Data`). The picture sits in `OscillatorCompact::displayRect()`, `OscillatorFullScreen::displayRect()`, `LfoCompact::displayRect()`, `LfoFullScreen::displayRect()` (the Play thirds and the Osc and LFO tabs). Pictures: `docs/screens/osc.jpg`, `osc_sample_root.jpg`, `lfo.jpg`.

## Limits and pitfalls
- The pointers in `Data` are the owner's: they must stay valid during `draw`.
- A display draws its own block (gradient, keyline, grid) as a cell of its own.
- What the display does not show because the data is not there: the real playing position of a sample, the real positions and times of grains.
- No glow on lines, values or text; the only light is a faint back glow behind a display (`Look::backGlow`).
