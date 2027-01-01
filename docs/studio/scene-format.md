# Scene format (`tuiskindeck-scene` v1)

A scene describes a generated skin: which parts sit where, what they are made of and which parameter each control drives. It is the source the agent writes and the editor changes. The skin files are rendered from it and can be rebuilt at any time.

- Structure and limits: [scene.schema.json](../../app/assets/scene/scene.schema.json)
- Example: [fieldhand7.scene.json](../../app/assets/scene/fieldhand7.scene.json)
- Model, cross reference checks and review findings: [scene.dart](../../app/lib/core/scene/scene.dart)
- MPC files: [scene_skin.dart](../../app/lib/core/scene/scene_skin.dart)
- Element kit and renderer: [app/lib/scene](../../app/lib/scene/scene_renderer.dart)

## Elements

| `kind` | Fields | On the MPC |
| --- | --- | --- |
| `plate` | `rect`, `material`, `radius`, `bevel`, `shadow` | background |
| `screw`, `roller` | `center`, `radius` | background |
| `text` | `center`, `text`, `size`, `color`, `tracking` | background |
| `tape` | `points`, `width` | background |
| `slots`, `section` | `rect`, `count` or `text` | background |
| `knob` | `center`, `style`, `param`, `label`, `qlink` | film strip and value label |
| `key` | `rect`, `style`, `param`, `label`, `radio` | button |
| `vu` | `rect` (234 × 156), `label`, `param` | background and needle film strip |
| `reel` | `center`, `radius`, `tapeRadius`, `param` | film strip |

Materials: `wood.walnut`, `paint.olive-hammer`, `paint.black`, `metal.champagne`, `metal.gunmetal`, `solid.dark`.

## Rules

- All film strips together stay within `maxStripPixels`, textured decoration within `maxDecorationPixels` (scene.dart).
- Array order is paint order. Moving parts (`knob`, `key`, `reel`, `vu`) are MPC widgets above the background, so decoration that overlaps one comes before it. `rect` is `[x, y, width, height]` on a 1280 × 628 canvas.
- Element ids are stable and unique. Comments and direct edits point at them, and they name the MPC widgets and images.
- Shared appearance lives in `styles`. Changing a style changes every element using it; a field on an element changes only that one.
- Material grain is seeded by the element id, so editing one element leaves the others unchanged.
- `preview` and `previewText` only drive the editor preview. Ranges and value texts on the device come from the plugin.
- `param` of a needle or reel moves only when the plugin writes that parameter.
- Reserved palette roles: `ink`, `inkDim`, `accent`.

## Use

```dart
final scene = Scene.parse(sceneText, schemaText); // throws CoreError naming the element
final findings = scene.review();                  // off screen, too small to touch, overlapping controls
final files = await renderScene(scene);           // TUI.json, Q-Links.json, PNGs
final image = await composePreview(scene, files); // one page with preview values
```

## Agent

[`SceneAgent`](../../app/lib/core/scene/scene_agent.dart) runs the prompt-to-skin flow without a UI; `sceneAgent(provider)` in [scene_agent_provider.dart](../../app/lib/scene/scene_agent_provider.dart) connects it to the configured provider, budget and cancel.

1. The app asks `SceneDecisions`: the user decides everything, or leaves unknowns to the agent.
2. `interview(brief)` returns question cards (at most 3, or 10 when the user decides everything). No answer means "You decide". A card marked `warning` states a problem with the request and offers the fix first.
3. `variants(brief.answered(…))` streams three proposals; `first: 3` asks for three more.
4. `refine(brief, scene, instruction, elementId:, other:)` changes a picked scene. The editor keeps earlier texts for undo and versions.

Each reply is parsed, reviewed and sent back for repair, at most twice. One of those rounds shows the model its rendered screen. Parameters always come from the plugin and user fixed Q-Links override the model. A `note` tells the user when a request was advised against.

The kit has one look per control kind so far.

## In the app

Parts are also added by hand: `Add element` and `Library` in the scene editor use [scene_insert.dart](../../app/lib/core/scene/scene_insert.dart). The new element gets the next free `<kind>-<n>` id, a control is bound to the chosen parameter, and the addition is a scene version like any other edit.

A picked proposal becomes a normal project: the rendered files in `<id>/skin/`, and beside it `scene.json` (the source) and `scene-studio.json` (versions, conversation and the revision of the last render). The skin files are rewritten when the scene editor is left or exports. If they were changed elsewhere, such as in the classic editor, opening the project asks which one to keep. The screens are in [app/lib/features/skin_studio](../../app/lib/features/skin_studio); they draw with [scene_layers.dart](../../app/lib/scene/scene_layers.dart), one cached picture per element.
