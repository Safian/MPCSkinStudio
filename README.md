# MPC Skin Studio

MPC Skin Studio is an open-source desktop editor for MPC plugin skins. It opens skin layouts, provides a visual editor and preview, and exports skin packages. The desktop app runs on the computer. Open the exported skins in a compatible MPC plugin.

- [User guide](util/skine_editor/docs/usermanual/README.md)
- [Import and editing support](util/skine_editor/docs/workflows.md)
- [Community release and packaging](RELEASING.md)

## Run from source

Install Flutter and your platform's desktop compiler tools, Python 3, Git and CMake. From the repository root:

```sh
python3 bootstrap_reference.py
python3 -m venv .venv
. .venv/bin/activate
python3 -m pip install -r scripts/tests/requirements.txt
cmake -S . -B build-studio -DCMAKE_BUILD_TYPE=Release
cmake --build build-studio --config Release --target synthyboy_skin_preview
cd util/skine_editor/app
python3 bootstrap.py
flutter run -d macos
```

On Windows, activate `.venv\Scripts\Activate.ps1` in PowerShell, use `python` and select `windows`. On Linux, select `linux`. Keep the Python environment active when launching the editor from source, or set `SYNTHYBOY_PYTHON` to that interpreter.

The preview renderer and bundled SynthyBoy reference use the public revision in [reference.lock](reference.lock). The bootstrap exports only the shared build and skin reference files and adds an envelope-geometry accessor and enables the existing Win32 semaphore declarations for the desktop preview. The editor works with local files. Optional AI providers require user configuration. [Provider setup](util/skine_editor/docs/ai-architecture.md#provider-api)

## License

MPC Skin Studio is licensed under [AGPL-3.0-or-later](LICENSE). The pinned SynthyBoy reference includes its own third-party notices and font license.
