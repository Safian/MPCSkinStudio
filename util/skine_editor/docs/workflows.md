# Skin Studio workflows

## Generic inspection and editing

`inspectGeneric` reports imports, screen/root versions, definitions, assets, Q-Links, parameter references and schema differences. `openGeneric` accepts complete inline layouts matching the reference schema; named-root, partial and unrecognized formats are inspection-only. Absent Q-Link files/rows remain absent. See [formats and edit operations](formats.md).

The function catalogue indexes actual references from controls, remaps, modifiers, shared definitions and Q-Link maps; the selected projection reports resolved control coverage. Supplement it with plugin-owned metadata (`studio-parameters.json`): a `parameters` array with nonnegative unique `index`, `name` and optional `group`. Observed and declared identities do not establish DSP semantics or parameter ranges. No SynthyBoy-specific palette, packaging, GPU routing or parameter identities are inherited. Import [foreign GPU regions](preview.md#foreign-gpu-regions) separately.

## Workflow A — Dashboard for an existing plugin

Pack selected existing instances into a new tab, retaining dimensions and bindings. Appending preserves navigation identities; front insertion shifts tab/Q-Link positions and rejects positional handles or actions. Unknown plugin-side navigation is unverified. See [dashboard tutorial](usermanual/dashboard.md).

## Workflow B — TUI refactor

Use the [snapshot editor](project-contract.md) and [AI proposal modes](ai-architecture.md#tools-and-transactions) to redesign native layouts. See [refactor tutorial](usermanual/refactor.md).

## Workflow C — Skin / UI variations

Use [palette rendering](preview.md#palette) for the product reference skin and [image proposals](ai-architecture.md#image-pipeline) for foreign artwork variants.

Generic import can repair missing referenced PNGs in an otherwise editable layout. The plan derives consistent proposed sizes for static assets from the projection; state-dependent, ambiguous or unreferenced-in-projection assets require supplied artwork. Stage every missing slot, preview the normalized result and approve the repaired source before editing. Existing images and TUI/Q-Link bytes remain untouched. See [variant and repair tutorial](usermanual/variations.md).
