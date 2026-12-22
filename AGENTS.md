# MPC Skin Studio

The editor lives in `app`. The desktop build and release entry points are in `README.md` and `RELEASING.md`.

The compatibility reference (`skin`, `components`, `schemas`, `scripts`, `tools`, `shell-mpc`, `core`, parts of `docs`, `mpc-package/version.xml`, `NOTICE`, `THIRD_PARTY.md`) is vendored in this repository, copied once from a SynthyBoy plugin state (agent recommendation: SynthyBoyVST `26769a1ab`). The editor and its builds need no plugin checkout; update the vendored files only by importing a newer state on purpose, in its own commit.

## Builds, tests and gates

- No tests and no gates run unless the user asks for them in that message. Work produces a build; when a build is ready, it is runnable.
- Existing tests stay in the repository and are kept in step with behaviour changes, but they are not run on the agent's own initiative. Desktop packaging, platform launch and MPC activation remain distinct checks, also only on request.
