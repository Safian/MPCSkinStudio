# Skin Studio document contract

## Ownership and dependency direction

Flutter owns interactions, selection, provider configuration and orchestration. The Python bridge owns lossless layout interpretation, compilation, revisioned edits, validation and packaging. Reuse the [native component metadata](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/ui-components/README.md), [host parameter map](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/dsp-knowledge/host-parameters.md), [engine metadata](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/params.json) and [GPU display owners](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/dsp-knowledge/mpc-display.md); do not maintain a parallel registry or execute imported code. Use event-driven updates, not polling.

## Workspace format

A revision digest identifies relative paths and file contents. The controller tracks a source snapshot, selected occurrences and undo/redo history. Edits publish operation-checked copies to new paths without modifying the original. **Project → Save project with autosave** stores the revisioned snapshots and undo/redo cursor in a new directory. The manifest is replaced after successful operations; **Recover / open project** restores the selected revision and screen, validates the snapshot paths and avoids reusing orphan snapshot numbers. Export separately for a deployable skin. Inspections and mutations reject source changes during their request.

The artboard uses integer native coordinates independent of zoom. Pointer motion previews a local draft; a completed gesture submits one atomic edit batch. Escape/cancel discards it.

## Import capability negotiation

Use the [foreign adapter](workflows.md#generic-inspection-and-editing) rather than SynthyBoy parameter identities. Preserve unknown fields, shared definitions and remaps; keep generated/protocol-owned and unsupported instances opaque. [Source formats and edit operations](formats.md) delimit supported changes.

## Command and approval contract

Every edit identifies its source revision and exact occurrence (not merely its name). AI changes use [bounded proposals](ai-architecture.md#tools-and-transactions); review original/candidate projections, operations and diagnostics. Approval rechecks the revision and catalogue digest and commits one undoable snapshot. Rejection leaves the source unchanged. See [deployment gates](delivery.md#deployment) for hardware compatibility.
