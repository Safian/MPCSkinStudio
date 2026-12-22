# EnvGraph

## What it is
The picture of a DAHDSR envelope (delay, attack, hold, decay, sustain, release and three curves) with handles that edit it by touch and the running dots of the sounding voices. The ruler shows the timed stages. A shaded **SUSTAIN** band separates Decay from Release. Its right edge marks **NOTE OFF**, the start of the displayed Release curve. The time ruler skips the band because its width is illustrative.

## Header and types
`shell-mpc/ui/env_graph.h`: `EnvGraph`, `EnvGraph::State`, `EnvGraph::Dot`, `EnvGraph::Edit`, `EnvGraph::Geom`; namespace `envgraph`: `Handle { None = -1, Delay, Attack, Hold, Decay, Release, CurveA, CurveD, CurveR, kNumHandles }`, `Shape`, `kMinStageW`, time functions (`stageTime`, `timeFromNorm`, `normFromTime`, `levelAt`, `curveForMiddle`). Uses `time_ruler.h`.

## State fields (EnvGraph::State)
| Field | Meaning | Default |
|---|---|---|
| `shape`, `defaults` | `envgraph::Shape`: `t[5]` normalised times (delay, attack, hold, decay, release), `timeMs[5]`, `maxMs[5]` and `skew[5]` (the range and scale of the time parameter behind each `t`; the defaults are the `env.*` parameters, another envelope gives its own), `sustain`, `curve[3]` (-20 to 20) | see header |
| `ghost`, `ghostShape` | another envelope drawn behind | false |
| `ghostBeats`, `ghostTimeScale` | unit of the reference shape and factor converting its durations to the foreground axis | false, 1 |
| `numDots`, `dots[kMaxDots = 8]` | running dots: `stage` 1 to 6 (0 = none), `fraction` | 0 |
| `decayTime`, `sustainText` | formatted decay time and sustain level supplied by the owner | empty |
| `colour` | `0xRRGGBB` of the curve; 0 = the envelope colours of the look | 0 |
| `selected` | the handle whose value is written on the graph (the owner's: set from a `kSelect` request or from the handle of a drag; the handle the finger holds is lit at once, from the gesture) | `None` |
| `beats` | time unit: ms or beats | false |
| `fill` | true: the envelope fills the plot and the ruler follows it; false: the zoom below (the owner's: cleared by a `kZoom` request, set again by the owner's own fit button) | true |
| `curves` | the envelope has curve parameters: the three curve handles are offered; false draws straight stages (curve 0) without curve handles (the multisample envelope of the Osc page) | true |
| `zoom` | not filled: the time the plot width stands for (the owner's: set from `kZoom` requests) | 0 |

## Size
`minSize()` = 300 x 160. Below 520 x 260 it draws the compact chrome (no zoom band, always filled, no curve handles: the small Play display is not touched). The owner (`EnvUi`) gives the compact graph one running dot, the newest note's. Handles have 56 x 56 px targets (`kHit`). `plot()` is the drawing area. `plotArea` (a `Rect`, default empty): when the owner sets it (the Play page: `playrows::plotRect` of the display, below the header band) `plot()` returns it and everything of the graph (grid, ruler labels, curve, fill, handles, the value bubble, the running dots) lies in it or in the margin under it; empty = the margins inside the rectangle (the Env tab).

## Touch and knob behaviour
| Gesture | Change |
|---|---|
| drag a time handle (delay, attack, hold, decay, release) | `Value`, `id` of the graph, `value` = the new normalised time; `edit()` says `{ handle, t, level, curve, reset }` |
| drag the decay handle | moves its time and the sustain level; `edit().level` has the level |
| vertical drag on a small curve handle in the middle of attack, decay, release | bends the stage, `edit().curve` |
| double tap on the same handle | the default; `edit().reset` true (adjacent handles do not reset one another) |
| drag along the ruler band (full chrome) | `Request`; `edit().handle` is `kZoom` (101), `edit().level` is the new zoom (the same zoom again is not reported). From the filled picture the zoom starts at the scale the picture has, so it does not jump; the owner clears `fill` |
| tap on a handle other than `state.selected` | `Request`; `edit().handle` is `kSelect` (102), `edit().touched` is the handle |

Read `edit()` after each `Change`. The owner writes the parameters and gives the new shape back with the next state. The graph stores NOTHING (rule 2 of `shell-mpc/ui/AGENTS.md`): the three requests above are how it asks the owner to change its VIEW state (selected handle, lock, zoom); the owner keeps them and sets `state.selected / locked / zoom` on every update (a drag or a double tap selects its handle: `edit().handle` of its `Value` change). Private and transient: the handle held, the shape and the geometry at the touch, the finger's start, the zoom last reported. A `Value` step is reported when it differs from `state.shape`.

## Q-Link
Not a Q member (its values are the ADSR, SHAPE and TIME knobs around it).

## Options and variants
Filled / zoomed axis, beats mode, ghost shape, colour. `drawLive (sb)` draws the running dots and is not cached.

## Minimal example
```cpp
EnvGraph g;
g.setId (300);
g.place ({ 20, 120, 760, 300 });
g.state.shape.t[1] = normAttack;  g.state.shape.sustain = sustain;
g.state.colour = 0xff9a3d;
Change c = g.touchDown (x, y, nowMs);
c = g.touchMove (x, y);
if (c.kind == ChangeKind::Value && c.id == 300)
{
    const EnvGraph::Edit& e = g.edit();
    if (e.handle == envgraph::Attack) writeAttack (e.t);   // owner maps handle to parameter
    selected = e.handle;                                   // the owner's view state
}
else if (c.kind == ChangeKind::Request && c.id == 300)     // select / lock / zoom
{
    const EnvGraph::Edit& e = g.edit();
    if (e.handle == EnvGraph::kSelect) selected = e.touched;
    else if (e.handle == EnvGraph::kZoom) { fill = false; zoom = e.level; }
}
// every update: g.state.selected = selected;  g.state.fill = fill;  g.state.zoom = zoom;
// every picture: g.draw (sb); g.drawLive (sb);
```

## Used on
`EnvUi` (`shell-mpc/overlay/env_ui.h`, `compactGraph_` / `fullGraph_`). Pictures: `docs/screens/env.jpg`, `docs/screens/play.jpg`.

## Limits and pitfalls
- `selected`, `fill` and `zoom` are view state that the OWNER keeps (the graph only asks, by the requests above): set them from your own members on every update, or the zoom jumps back and no handle stays selected. `EnvUi` keeps them in `graphView_`, `OscUi` (the multisample envelope) in `envView_`.
- The graph has no button of its own: the page's native fit button (skin `hdrFitButton`, the `fit` icon of the button component, in the header) sets `fill` again.
- Never store the shape in the graph: copy it from the parameters every update.
- The texts under the axis (`decayTime`, `sustainText`) and the time scales are the owner's: format with the unit.
- The graph writes no name or value of the selected handle: the cells of the page show the values.
- On a preset, envelope or time-unit change call `cancelGesture()` before accepting more graph input; it also clears the double-tap history. Convert the FREE window with `axisTimeScale` when switching units.
- The FREE ruler extends past release without stacking its ticks at the endpoint. Off-screen live dots are omitted. Reference durations are converted when calculating geometry, not by normalising to the other unit's parameter limits.
