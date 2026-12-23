# Skin Studio workflows

## Generic inspection and editing

`inspectGeneric` reports imports, screen/root versions, definitions, assets, Q-Links, parameter references and schema differences. `openGeneric` accepts complete inline layouts matching the supported reference or [SDK widget variants](open-mpc-compatibility.md); named-root, partial and unrecognized formats are inspection-only. Absent Q-Link files/rows remain absent. See [formats and edit operations](formats.md).

Children of a shared local definition (for example the parts of `fxHeader`) are editable in the native SynthyBoy layout with `setDefinitionBounds`: the inspector moves or resizes one child in the definition's source file (`defs_*.json`), the change applies to every instance, and the status line names the instance count. Children with protocol marker/sentinel names or proportional bounds stay read-only, and foreign (generic) projects are not offered the operation. The registered SynthyBoy components generate these definitions: a later `sync-skin-from-components.py` run overwrites such an edit, so keep the edited package apart from a component regeneration.

The function catalogue indexes actual references from controls, remaps, modifiers, shared definitions and Q-Link maps; the selected projection reports resolved control coverage. Supplement it with plugin-owned metadata (`studio-parameters.json`): a `parameters` array with nonnegative unique `index`, `name` and optional `group`. Observed and declared identities do not establish DSP semantics or parameter ranges. No SynthyBoy-specific palette, packaging, GPU routing or parameter identities are inherited. Import [foreign GPU regions](preview.md#foreign-gpu-regions) separately.

## Workflow A — Dashboard for an existing plugin

Pack selected existing instances into a new tab, retaining dimensions and bindings. Appending preserves navigation identities; front insertion shifts tab/Q-Link positions and rejects positional handles or actions. Unknown plugin-side navigation is unverified. See [dashboard tutorial](usermanual/dashboard.md).

## Workflow B — TUI refactor

Use the [snapshot editor](project-contract.md) and [AI proposal modes](ai-architecture.md#tools-and-transactions) to redesign native layouts. See [refactor tutorial](usermanual/refactor.md).

## Workflow C — Skin / UI variations

Use [palette rendering](preview.md#palette) for the product reference skin and [image proposals](ai-architecture.md#image-pipeline) for foreign artwork variants.

Generic import can repair missing referenced PNGs in an otherwise editable layout. The plan derives consistent proposed sizes for static assets from the projection; state-dependent, ambiguous or unreferenced-in-projection assets require supplied artwork. Stage every missing slot, preview the normalized result and approve the repaired source before editing. Existing images and TUI/Q-Link bytes remain untouched. See [variant and repair tutorial](usermanual/variations.md).

## Library and shared components

The **Library** tab shows a searchable list of elements with thumbnails drawn by the canvas renderer. Tap an element to place it automatically or drag it to the desired position on the canvas.

The **Add** bar above the Layers list inserts a knob, fader, button, text or image on an editable native screen. The Add bar and a Library tap use free space when available. If no free area fits, the editor places the new element with an offset so overlapping elements remain distinguishable. Drag from the Library to set the position manually.

When editing a screen with Q-Links, selecting a bound control on the canvas highlights its assigned slots and opens the corresponding bank. Select an assigned slot to outline its visible control on the canvas. In **Q-Link assignments**, the target icon next to a slot selects its control and closes the dialog.

- **Base elements** are the MPC's own widgets from the SDK widget catalogue (`ui-reference.md` section 6): texts, knobs, sliders, buttons and radio groups, lamps, shapes, envelope, plotter, XY pad, meter. Their data is `sdk_widgets.json` (the SDK's documented examples); `insertInstance` with `template.sdk` builds a new entry bound to `Parameter 0`, which the inspector's binding row changes. The SDK has no keyboard widget.
- Open **Shared components** to reuse eligible instances from the current skin. A new skin (`skin_kit.new_skin`) is written from scratch as `TUI.json` and `Q-Links.json` with empty screens, no shared definitions, no imports, no pictures and every Q-Link unassigned.
- A widget has no value range of its own: it edits the bound host parameter. The inspector shows that parameter's range, unit, default, steps and choice names under Binding, and warns when a radio group's button count differs from the parameter's steps.
- Native projects can use a plugin catalogue from a package or **Skin Projects → Plugin settings → Import plugin catalogue**. Without a catalogue, the picker offers host indices 0 through 4095. Project settings remain outside the exported plugin skin.
- A catalogue uses explicit host indices. For example, `{"name":"My instrument","parameters":[{"index":12,"name":"Cutoff","symbol":"filter.cutoff"}]}`. Indices must be unique. Optional `metadata` contains numeric `min`, `max`, and `default`, plus optional `unit`, `interval`, and `choices` (an array of strings). A DSP parameter list without host indices cannot establish the mapping.
- Set named colours in **Theme**. **Apply theme colour** copies the chosen colour to a label as ARGB. Subsequent theme changes do not recolour existing labels.

## Standalone core

The Dart core reads native TUI and Q-Link files, imported definitions and pictures. It handles editing, page changes, layout review, structural validation, projects and ZIP export. Files live on disk on desktop and iPhone, and in IndexedDB in the browser.

**Validate** checks native structure and cross-references. **File → Save editable Studio ZIP** writes the layout and resources under `Plugin Skins/` with a SHA-256 file manifest. The importers check these hashes before creating a project. A Studio ZIP is for exchange between editors. It does not certify device compatibility or replace an installable plugin package.

Dart reads approved components, host parameters, colour roles and Studio layouts. Desktop Dart adapters cover generic inspection, AI drafts, artwork repair and previews. The editor works on native layouts and converts between native and modular folders and ZIPs. The build prepares the Studio reference artwork separately.

## Native projects and mobile editing

Import a plugin folder on desktop or an archive on any platform. Choose a specific skin subfolder to avoid importing the first detected layout in a collection. The editor accepts complete inline MPC screens. A skin with only TUI.json keeps its original lack of Q-Link assignments. Use native export for these skins. Modular layouts and Studio packages require Q-Links.json.

For downloaded or native skins without a host-exported catalogue, `ParameterCatalogue.fromSkin()` derives parameter indices, labels and choice lists directly from `TUI.json`, `defs_*.json` and `Q-Links.json` (preserving empty choice entries such as `Parameter 641`). `inferDummyGateDefaults()` activates `min > 0` gated sections without live readings, and `inferSkinGraph()` infers Play/Env/Osc/LFO/Filter GPU curves from `Overlay Marker` and `Host Curve Frame` nodes. Live readings from `PluginFeed` are transient and apply only when a project is linked to an active SSH device and matching page.

On mobile, finish editing the active field before leaving the editor. If a save fails, retry from the save status. For a revision conflict, keep a separate copy before reopening the project.

The canvas and project thumbnails use the same catalogue defaults and saved mock overrides. Live readings are transient. [Using project mocks](usermanual/README.md#q-links--preview-values) covers the controls.
