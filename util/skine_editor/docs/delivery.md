# Verification and delivery

## Deployment

Schema/semantic validation is distinct from hardware approval; generic findings separate structure from reference-schema differences. See the [MPC validator](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/MPC.md#package-layout).

The editor exports offline drafts and SynthyBoy archives. **Skin packages → Install / activate on mounted MPC** uses the existing Skin Switch transaction on an explicitly selected installed plugin root, after the operator confirms the plugin/MPC is stopped. It can recover an interrupted switch through the same menu. Skin Switch requires the installed functional UI fingerprint, matching list container, matching installed palette contract and protected marker/protocol artwork. See [package format](formats.md#package-and-compatibility) and [theme/device workflow](https://github.com/Safian/SynthyBoy/blob/9dbf0530d2d9871abdc4fbd270e42856149cad8a/docs/ui-components/theme.md#neon-and-studio-skin-packages). Experimental exports may fail activation. The desktop matrix builds unsigned portable archives with bundled Python dependencies, native preview executable and trusted bridge resources. [Release build](../app/README.md#portable-distribution). Signed installers and hardware acceptance require separate target verification.

## Tests and acceptance

From the repository root, run affected Python tests in [tests/](../tests/), for example:

```sh
python3 scripts/tests/run_py_test.py util/skine_editor/tests/test_skin_studio.py
```

For Flutter, bootstrap as described in the [checkout guide](../app/README.md), then from `app/`:

```sh
flutter analyze
flutter test
```

Use the [C++ fixture setup](preview.md#preview) for native scene tests. Fixture coverage includes lossless round trips, snapshots, foreign isolation, artwork repair, GPU adapters, archive gates, provider transport and approval; see the Python suite and [Flutter tests](../app/test/). Review binding and ownership before visual preference. Desktop execution, actual provider endpoints and each target MPC are separate acceptance targets.
