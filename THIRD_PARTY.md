# Third-party software and notices

SynthyBoy is licensed under AGPL-3.0-or-later (see [LICENSE](LICENSE) and [NOTICE](NOTICE)). The third-party material in this repository is the display font and the pictures of the device screen, both below. The MPC plugin is built against the headers of the official MPC plugin SDK, which are not part of this repository.

## Font

`shell-mpc/overlay/fonts/TitilliumWeb-Regular.ttf` and `TitilliumWeb-Bold.ttf` are Titillium Web Regular and Bold, licensed under the SIL Open Font License 1.1 (`OFL.txt` sits next to them). The distance-field font atlas in `shell-mpc/overlay/sdf_font_data.h` is generated from them; the font keeps its own licence. `app/assets/fonts` holds copies of both files and `OFL.txt`, bundled with the editor for the scene renderer and canvas text.

## Pictures of the device screen

The screen photos in `docs/screens/`, the numbered pictures of the manual in `docs/usermanual/controls/images/` and the reference pictures in `.agents/skills/mpc-open-screen/` are taken from the screen of an MPC. They show the user interface of the MPC host software around the SynthyBoy page (the reference pictures show host screens only); that interface is the work of its maker and is not covered by this project's licence.

## Code written for this project

The packages below are written for SynthyBoy under AGPL-3.0-or-later and contain no third-party source. Where an algorithm is a published method, the implementation is our own. Manuals of other products were used only to understand what a feature does, never copied.

| Path | Content |
| :--- | :--- |
| `core/tuning/` | `.scl`, `.kbm` and `.tun` parsers, the 128-key tuning table and an interface for an external tuning source |
| `core/formula/` | formula compiler and frame renderer, with a grammar written for this project |
| `core/shapes/` | custom LFO shapes, velocity and note curves |
| `core/wavetable-edit/` | wavetable data model and tools |
| `core/sample-osc/` | sample oscillator and WAV reader |
| `core/filters-extra/`, `core/fx-extra-a/`, `core/fx-extra-b/` | additional filters and effects, including an own FFT and partitioned convolution |
| `core/src/sha256.cpp` | SHA-256 (RFC 6234) |

## File formats read without a library

The wavetable and sample readers decode FLAC (RFC 9639) and RIFF/WAVE with decoders written from those specifications. No FLAC library is linked and no third-party source is included. No preset, wavetable or sample file from any other product is bundled with SynthyBoy.

## MTS-ESP

No MTS-ESP code or header is part of this repository, and SynthyBoy does not link the MTS-ESP client library. The `master.tuning.mts_esp` parameter is served through an interface only (`synthyboy::IEngine::setTuningSource`, declared in `core/include/synthyboy/engine.h` and `core/include/synthyboy/tuning.h`); until a host integration provides a tuning source, the engine behaves as if no master is connected. "MTS-ESP" is a trademark of ODDSound Ltd. If the client library is ever linked, its licence text and the pinned revision will be recorded in this file first.

---

VST is a registered trademark of Steinberg Media Technologies GmbH.
