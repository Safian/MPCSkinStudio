# MPC Skin Studio

The editor lives in `util/skine_editor`. The desktop build and release entry points are in `README.md` and `RELEASING.md`.

`reference.lock` pins the public SynthyBoy compatibility reference. Regenerate its build and skin files with `python3 bootstrap_reference.py` in a clean checkout when changing that pin. Keep those generated paths out of editor commits.

Run the affected Flutter and Python tests before publishing a release. Desktop packaging, platform launch and MPC activation are distinct checks.
