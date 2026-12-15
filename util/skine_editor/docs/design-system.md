# Skin Studio design system

Desktop chrome and instrument artwork are separate. Use the [native component library](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/ui-components/README.md), [shared tokens](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/components/AGENTS.md) and [palette](preview.md#palette) for SynthyBoy. Keep captions legible, enabled/focused/disabled states distinct, and touch geometry intact. Generate shared artwork through its owning recipe; do not paint live parameter text, simulated controls or graph state into decorative assets. See [image generation](ai-architecture.md#image-pipeline) and [repair](workflows.md#workflow-c--skin--ui-variations).

| Asset | Review |
| --- | --- |
| Background | Viewport, alpha and contrast behind controls |
| Icon, pointer, dial | Centre, transparent bounds, rotation and track |
| Filmstrip | Owner's frame dimensions, order and state mapping |
| Button, list, switch | Focus/enable states and native hit area |
| Graph | [Actual display owner](preview.md#preview) |
| Protocol asset | Preserve markers and detection images |

Dimensions and alpha alone do not establish state or runtime compatibility.
