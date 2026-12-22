# Skin Studio document contract

## Ownership and dependency direction

Flutter owns interactions, selection, provider configuration and orchestration. Dart handles native unbound layouts, revisioned edits, structural checks, Studio ZIPs, folder export, modular conversions and device reference photos. Dart reads the host list in its declared order, including reserved and UI slots, and resolves engine metadata by symbol. Desktop Dart adapters handle generic inspection, reference-specific edits, AI drafts, artwork repair and previews. Release tooling prepares the bundled reference colours and generated artwork at build time. The [reference revision](../../REFERENCE_SOURCE) identifies the bundled plugin sources. Reuse the [native component metadata](../../docs/ui-components/README.md), [host parameter map](../../shell-mpc/host_param_map.h), [engine metadata](../../docs/params.json) and [GPU display owners](../../shell-mpc/ui/AGENTS.md); do not maintain a parallel registry or execute imported code. Use event-driven updates, not polling.

## Skin Projects

Before the first autosave, the editor preserves and verifies an independent initial snapshot. Autosave replaces the project skin only after an edit or history change. Opening a separate archive, saving as a new workspace or recovering a saved workspace detaches the previous project before autosave. Studio checks the last saved skin revision under a writer lock. If another editor saved first, export a copy before reopening. Browser autosave uses Web Locks on HTTPS or localhost. Switching documents and leaving the editor release unused temporary folders created by this browser session. Other tabs and interrupted sessions are left alone. Dart imports native archives on all platforms. Dart also reads desktop plugin folders and modular layouts. Native inline screens may omit the entire Q-Link file. If supplied, it must have exactly one row per screen. Partial descriptions and named roots require separate desktop inspection. Corrupt archives fail before layout selection. A project folder export must stay outside the source plugin and may only substitute its existing nested skin. Activation requires all named artwork, including for draft exports.

Native projects keep session undo copies in private storage. A saved session
releases them on close. Startup only collects marked saved copies outside active
sessions. Unmarked recovery folders and unsaved data are retained. The project
workspace and its explicit history are independent of this cleanup.

## Workspace format

A revision digest identifies relative paths and file contents. The controller tracks a source snapshot, selected occurrences and undo/redo history. Edits publish operation-checked copies to new paths without modifying the original. **Project → Save project with autosave** stores the revisioned snapshots and undo/redo cursor in a new directory. The manifest is replaced after successful operations; **Recover / open project** restores the selected revision and screen, validates the snapshot paths and avoids reusing orphan snapshot numbers. Export separately for a deployable skin. Inspections and mutations reject source changes during their request.

The artboard uses integer native coordinates independent of zoom. Pointer motion previews a local draft; a completed gesture submits one atomic edit batch. Escape/cancel discards it.

## Import capability negotiation

Use the [foreign adapter](workflows.md#generic-inspection-and-editing) rather than SynthyBoy parameter identities. Preserve unknown fields, shared definitions and remaps; keep generated/protocol-owned and unsupported instances opaque. [Source formats and edit operations](formats.md) delimit supported changes.

## Command and approval contract

Every edit identifies its source revision and exact occurrence (not merely its name). AI changes use [bounded proposals](ai-architecture.md#tools-and-transactions); review original/candidate projections, operations and diagnostics. Approval rechecks the revision and catalogue digest and commits one undoable snapshot. Rejection leaves the source unchanged. See [deployment gates](delivery.md#deployment) for hardware compatibility.

Shared component overrides are keyed by stable child name and warn before dropping nested overrides. **Detach** resolves handle remappings into direct parameter bindings at the instance position; **Group to component** extracts distinct parameters into local handles and preserves mappings across matching definitions.
