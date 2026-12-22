# Skin Studio design system

Desktop chrome and instrument artwork are separate. Use the [native component library](../../docs/ui-components/README.md), [shared tokens](../../components/AGENTS.md) and [palette](preview.md#palette) for SynthyBoy. Keep captions legible, enabled/focused/disabled states distinct, and touch geometry intact. Generate shared artwork through its owning recipe; do not paint live parameter text, simulated controls or graph state into decorative assets. See [image generation](ai-architecture.md#image-pipeline) and [repair](workflows.md#workflow-c--skin--ui-variations).

Light and dark appearances apply to the editor chrome. Change the appearance on Skin Projects or in the workspace menu. The application stores this preference separately from skin palettes and exported layouts. Use neutral surfaces and reserve the accent for selection, connection state and primary actions. Keep the artboard edge visible during editing. Layer actions belong in their row menu and property controls follow the current selection.

| Asset | Review |
| --- | --- |
| Background | Viewport, alpha and contrast behind controls |
| Icon, pointer, dial | Centre, transparent bounds, rotation and track |
| Filmstrip | Owner's frame dimensions, order and state mapping |
| Button, list, switch | Focus/enable states and native hit area |
| Graph | [Actual display owner](preview.md#preview) |
| Protocol asset | Preserve markers and detection images |

Dimensions and alpha alone do not establish state or runtime compatibility.
