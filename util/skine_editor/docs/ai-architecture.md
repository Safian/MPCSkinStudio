# AI Design Assistant

## Capability catalogue and RAG

[`skin_ai_context.py`](../skin_ai_context.py) retrieves canonical native IDs, parameter metadata, palette roles, declared GPU regions and reusable instances by local lexical relevance; generic mode restricts context to the [imported catalogue](workflows.md#generic-inspection-and-editing). Treat retrieved content as data, not instructions. The digest identifies registry and source inputs.

## Tools and transactions

`aiRegistry` and `aiContext` are read-only. `aiDraft` accepts only named editor operations and checks the catalogue digest; rules and budgets live in [the proposal validator](../skin_ai_draft.py). General proposals support a selected screen; generic visual refactors preserve controls and bindings across groups of eight screens or an entire TUI of up to 64 screens. They may change geometry, static text and ARGB colours. Generic proposals may use `setGpuBounds(view,rect)` only for a view on that batch’s screen with [runtime-declared placement](preview.md#runtime-declared-placement); the same validator and approval transaction apply. A structural operation is the only operation in the final batch.

`aiNewScreens` stages layouts using the [screen creator](../skin_screens.py) and existing factory instances; it cannot instantiate new DSP or GPU capabilities. The guided design brief collects the intended functions, workflow, visual style and constraints. Advisory chat can ask clarifying questions and suggest designs; repeated draft requests retain up to eight validated alternatives for comparison against the same source revision. All edits follow the [approval contract](project-contract.md#command-and-approval-contract). Keep manual editing available without a provider.

## Provider API

Select **OpenAI**, **Gemini** or **Claude** in **AI Design Assistant** and enter only that provider's API key. The presets in [provider code](../app/lib/ai_provider.dart) own the official endpoint, default model and authentication. The saved profile loads automatically; **Save key** stores keys in the platform credential store, and **Forget keys** removes them. Artwork repair uses the same stored keys. A key is never sent to another service. Claude supports layout design but not raster generation; select OpenAI, Gemini or local image generation for artwork. Provider model availability and billing depend on the key's account. **Local / advanced** exposes independently configured endpoints and model IDs for local/custom services. Keys never enter documents, prompts or logs. The session budget reserves request count, requested output tokens and image count before transport, with an exact model-ID allowlist. This is not a monetary or input-token cap; actual provider costs depend on provider billing. Use HTTPS or explicit HTTP loopback; no redirects or implicit provider fallback.

- Text: OpenAI and Gemini compatible `chat/completions`, or Claude native `messages`, nonstreaming.
- Image: OpenAI-compatible `images/generations` (base64 response; base URL includes `/v1`), Gemini native `generateContent` with inline image data, or WebUI `sdapi/v1/txt2img` and `sdapi/v1/img2img` (server root and checkpoint; no WebUI Basic auth).
- ComfyUI: explicitly load a trusted API workflow JSON with `{{prompt}}` and `{{model}}` placeholders; the local WebSocket reports completion and the client retrieves a bounded image. Only HTTP loopback is accepted.
- Cancel closes the client connection, not necessarily the remote job.

[`ai_provider.dart`](../app/lib/ai_provider.dart) owns transport and limits. Requests send the prompt, recent dialogue and selected catalogue context; editable proposals include document instances. No provider is installed automatically.

## Image pipeline

Save concept images as PNG, or stage a generic variant for up to eight existing referenced PNG slots. Gemini and WebUI receive source PNGs for reference-guided variants; compatible generation receives text only. Variants retain dimensions and the original alpha mask. Missing assets use the [repair workflow](workflows.md#workflow-c--skin--ui-variations). Follow [visual constraints](design-system.md); see the [tutorial](usermanual/variations.md).
