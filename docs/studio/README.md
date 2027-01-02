# TUISkinDeck architecture

Start with the [user manual](usermanual/README.md) or [development checkout](../../app/README.md).

| Subject | Owner |
| --- | --- |
| Layers, snapshot ownership and edit approval | [Document contract](project-contract.md) |
| Native/modular formats, bridge and package format | [Formats](formats.md) |
| Generated skins: scene description and element kit | [Scene format](scene-format.md) |
| Restyle an existing skin | [Restyle mode](restyle.md) |
| Foreign import, parameter catalogue and workflows | [Workflows](workflows.md) |
| Components, palette, native/GPU preview and Q-Links | [Preview](preview.md) |
| Visual and asset constraints | [Design system](design-system.md) |
| AI retrieval, providers and proposals | [AI architecture](ai-architecture.md) |
| Editor architecture & runtime spine | [Architecture review](architecture-review-2026-12.md) |
| Verification and deployment | [Delivery](delivery.md) |

## Workbench interaction study

Open [studio-workbench.html](studio-workbench.html) locally. The [desktop](studio-workbench.png) and [landscape phone](studio-phone.png) views share one example project in memory. This design study uses simulated controls. Closing it discards changes. It never writes to the plugin or the device.

1. Select Cutoff. The canvas, layer list, inspector and Q-Link strip follow the same selection. Drag to exchange positions within or across the two containers. The hardware assignment follows the control.
2. Open **Library** to replace a control without losing its binding. Choose **Phone view** to continue with the same selection and edits.
3. Pull down **Screens & library** to switch screens or replace a control. Pull up **Properties** once for routing, then again for colour and layout. Tap the handles as an alternative to dragging. Only one panel opens at a time.
4. Choose **Play** to turn knobs, then **Edit** to restore the previous values. The demo has no audio engine. **Export** previews the destination and file changes.

For the Flutter editor, keep selection, history, layout and export in the shared Dart model. Use available space and safe areas to switch between docked and sliding panels. Reserve touch targets independently of the skin's exported coordinates. Keep desktop project writing separate from mobile file sharing.

### Design references

- [UX Tools survey](https://www.uxtools.co/survey/interface-design/overview), [Figma navigation](https://help.figma.com/hc/en-us/articles/360039831974-Explore-the-navigation-bar-and-left-sidebar) and [Sketch Inspector](https://www.sketch.com/docs/interface-and-settings/the-mac-app-interface/the-inspector/) informed navigation and contextual properties.
- [Framer stacks](https://www.framer.com/academy/lessons/making-a-site-responsive-using-agents) and [Penpot components](https://help.penpot.app/user-guide/components/) informed placement and reuse.
- [TouchOSC](https://hexler.net/touchosc/manual/editor-interface) and [HISE](https://docs.hise.audio/working-with-hise/hise-interface/interface-designer/index.html) informed the editing and performance modes.
- [Apple sheets](https://developer.apple.com/design/human-interface-guidelines/sheets) and [Flutter snapping](https://api.flutter.dev/flutter/widgets/DraggableScrollableSheet/snapSizes.html) informed panel behaviour.
