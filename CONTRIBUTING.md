# Contributing to Orbit

For bugs, describe what you did, what you expected and what happened. For
larger changes, discuss the problem in an issue before writing code. Follow
the [security policy](SECURITY.md) for anything sensitive.

## Submit a change

1. Start from the latest `main` on a separate branch in your fork or the
   project repository. Use `feat/`, `fix/`, `refactor/`, `docs/`, `release/`
   or `hotfix/` and a short description. Never push directly to `main`.
2. Keep each pull request focused on one fix or feature. Make small commits
   that work independently, for example `fix(display): show the selected
   card while the pointer stays over Home`.
3. Follow the [build instructions](README.md#build) and run the relevant
   [isolated checks](#isolated-checks). Keep both the standalone C17
   build and the Rust build working. Add a regression test for a bug fix.
4. Push your branch and open a pull request against `main`. Link the issue
   if one exists. Include the commands you ran, results and any untested
   cases. Wait for review and applicable CI checks before a maintainer merges.

## Verify what people see

For an input change, try the gesture in an isolated Wayland session. Check
the result while the pointer is still over Orbit and again after it leaves
and returns. A test that calls a handler directly cannot verify event delivery.
Report physical mouse and touchpad checks separately.

For visual changes, show before and after with synthetic data. Check changed
labels in English and Vietnamese. Keep real notifications, clipboard contents,
account names, file paths and credentials out of examples, logs and images.

## Settings catalog

Rust reads the settings and applies command-line overrides. C validates the resulting options before starting GTK and still handles the event loop and rendering. Both builds use `native/sources.txt` and `native/packages.txt`. Cargo also compiles `src/orbit_settings.c` for the Settings window. When adding a user setting, update the C option table in `src/main.c` and the matching catalog entry under `src/config/settings/`. Include English and Vietnamese labels and descriptions. Run `cargo test --locked` to check that the catalog matches the native options.

## Isolated checks

Run from the repository root. `test-binaries` only compiles the tests. Use the wrappers for tests that interact with a display, clipboard, audio server or notification service.

```sh
make -j4 all test-binaries
./build/test-events
./build/test-native
./build/test-notifications
./build/test-activation
python3 -B tests/test_agenda.py
bash tests/audio-isolated.sh
bash tests/isolated-wayland.sh regression
ORBIT_SOAK_ROUNDS=1 bash tests/isolated-wayland.sh native
```

The three notification tests start private D-Bus sessions. `test-activation` uses a fake app and a simulated portal relay, not a browser or your desktop portal. To check that actions still work after 5 seconds, 30 seconds and 5 minutes, run `ORBIT_TEST_PERSISTENCE_SECONDS=300 ./build/test-notifications -p /notifications/persistence-300s`. The normal run skips that case.

The wrappers target a merged `/usr` Linux layout. They need Bubblewrap and `dbus-run-session`. Audio tests use PipeWire, PipeWire Pulse, WirePlumber and `pactl` with a silent virtual sink. Wayland tests require virtual KWin. The Settings test uses software EGL with `/dev/udmabuf` and Python with PyGObject. Other modes use an accessible DRM render node. The Native test uses Python with PyGObject, `pw-cli` and a private PipeWire server. It checks startup with local DND, duplicate launches, reconnection and shutdown without a shell plugin.

If `/usr/bin/noctalia` is installed, run `bash tests/isolated-wayland.sh handoff` to verify that a private Noctalia instance regains notification ownership after Orbit exits or is killed.

For longer runs, use `bash tests/isolated-wayland.sh ui` to exercise page navigation or omit `ORBIT_SOAK_ROUNDS` to run all 30 Native rounds. These tests use synthetic inputs and do not establish compatibility with physical devices.

To compare the two builds, install the `rustfmt` and `clippy` components and run:

```sh
make -j4 all test-binaries rust
make build/test-smart-display
cargo fmt --check
cargo clippy --locked --all-targets -- -D warnings
cargo test --locked
bash tests/config.sh build/rust/orbit
bash tests/compare-cli.sh build/orbit build/rust/orbit
bash tests/isolated-wayland.sh control
bash tests/isolated-wayland.sh control rust
bash tests/isolated-wayland.sh smart-display
bash tests/isolated-wayland.sh settings rust
bash tests/isolated-wayland.sh regression rust
ORBIT_SOAK_ROUNDS=1 bash tests/isolated-wayland.sh native rust
```

The CLI comparison checks exit codes and shared output, excluding the Rust-only `settings` and `--check-config` help entries. The regression wrapper runs the shared C interaction tests, then launches the Rust executable 16 times to check expansion and collapse with the clock and simulated music across all four motion settings. The Native test uses a temporary configuration file in an isolated home directory. Add `rust` to the `handoff` command above to test notification ownership with that executable.
