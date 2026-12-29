# Orbit

Orbit is a GTK4 overlay for Wayland desktops with layer-shell support. It shows a clock or the current track at the top of your screen. Expand it to control playback, check your calendar, start a timer or set files aside on the shelf.

![Orbit showing the compact clock, music controls and expanded Home with playback and volume controls](docs/images/orbit-preview.png)

*Rendered by Orbit with sample data and the calendar hidden.*

## Choose a build

| If you want to… | Start here |
|---|---|
| Run Orbit without compiling | [Check the Linux x86-64 downloads](#run-the-linux-x86-64-build) for a compatible build. |
| Choose a compact card or reload settings without restarting | [Build with Rust and C17](#build-with-rust-and-c17). This version reads [TOML settings](#save-your-settings). |
| Build without Rust | [Build with C17](#build). Compact content switches automatically. |

Orbit runs without Noctalia. Hyprland is the primary target. Use [Orbit Settings](#open-orbit-settings) for saved preferences and Quick Tools for device controls.

[Control commands](#control-a-running-overlay) · [Compact cards](#choose-what-orbit-shows-when-compact) · [Privacy](#privacy) · [Contributing](CONTRIBUTING.md)

## Run the Linux x86-64 build

Check [GitHub Releases](https://github.com/nchh06/orbit/releases) for the version you want. The instructions below are for **0.2.0**. If only 0.1.2 is available, follow [its original instructions](https://github.com/nchh06/orbit/blob/v0.1.2/README.md) or [build this version from source](#build-with-rust-and-c17). The older download still needs `--style notch` and lacks compact card selection, control commands and TOML settings.

The 0.2.0 Linux x86-64 build uses Rust and C17. It requires glibc 2.43 or newer and compatible [system libraries](#build). Check `getconf GNU_LIBC_VERSION` first. If your distribution uses an older glibc, build from source rather than replacing system libraries.

Download the archive and its matching `.sha256` file to an empty directory. Run the first command separately. Continue only if it prints `OK`. Otherwise, download both files again from the same release.

```sh
sha256sum -c orbit-v0.2.0-linux-x86_64.tar.gz.sha256
```

```sh
tar -xzf orbit-v0.2.0-linux-x86_64.tar.gz
cd orbit-v0.2.0-linux-x86_64
./orbit --check-config
./orbit --motion dynamic
```

For the examples below, use `./orbit` in the extracted directory wherever you see `./build/rust/orbit`. See the [0.2.0 upgrade and rollback notes](docs/releases/v0.2.0.md) before replacing an existing installation.

Keep `orbit`, `orbit-tabs` and `orbit-agenda` together. The archive uses system libraries, not a bundled runtime. It requires a Wayland compositor with layer-shell support. Hyprland is the primary target; pointer tracking, game detection and fullscreen policies use its IPC. See the build section for library names. If the binary is incompatible with your distribution, build from source.

Orbit shares a per-display lock with the Noctalia plugin. If another instance is running, Orbit exits without stopping it. To switch, first finish recordings and save what you need from the RAM shelf and timers, then stop the other instance yourself. Exit Orbit with `Ctrl+C` before switching back. There is no automatic startup or system-wide installation.

### Options

- Use `--accent-color 9addcc` and `--background-color 101010` for custom colors. No shell palette is loaded.
- `--auto-restart` retries exit status 1 at most three times per rolling minute. Omit it if another service manager handles restarts. A busy session lock exits with status 2.
- Notifications are off by default. With `--app-notifications --notification-backend native`, Orbit receives new notifications only if no other service is handling them.
- `--app-notifications --notification-backend mirror` reads active notifications from an existing daemon via its optional `GetNotifications` extension. Standard notification support alone is not enough. Mirroring can duplicate banners.
- `--app-dnd` starts Orbit with app banners and Native sounds muted. Toggle this in Quick Tools. This is **Orbit-only**: it does not read or change the desktop daemon's DND state. Notification history can still be collected in memory. Leave notifications disabled if Orbit should not receive content.
- Shelf is RAM-only by default. `--persist-shelf` stores local references and pins in `$XDG_STATE_HOME/orbit/shelf` (normally `~/.local/state/orbit/shelf`). Running without the option leaves saved references untouched. Orbit does not migrate the plugin's shelf.
- `./orbit --help` lists the remaining options. Shell-specific shortcuts and night-light alerts are not available in this release.

### Playback and notification clicks

When you scroll through videos, Orbit keeps the media view for up to two seconds if the player disappears between clips. It waits 600 ms before treating an external pause as intentional. The controls in Orbit respond as soon as the player confirms your command. Use `--no-media-alerts` to hide playback messages without disabling the media view.

Click a Native notification to send its default action back to the app. In the notification center, use a labeled button for a different action, or **More** to see the rest. When notification content is hidden, Orbit also hides the extra action buttons.

With the notification center enabled, Orbit tells apps it can keep notifications after the banner disappears (the `persistence` capability). If an app lets Orbit choose the timeout, you can still click the notification in the center. Apps can set their own deadlines, withdraw or replace notifications, or mark them as temporary so they skip the center. The center keeps up to 32 entries in memory, not on disk. Restarting Orbit clears them. `--no-notification-center` turns off both history and this capability.

If clicks stop working shortly after a banner disappears, try quitting and reopening the sending app while Orbit is running, then test a **new** notification. Some apps check the notification service's capabilities only when they connect. Reconnecting cannot restore an expired action.

Orbit doesn't switch windows or launch another copy after sending an action. The app decides what to open. For a web notification, the browser and website must handle the click to open or select the intended tab. Closing the last window can leave the app running in the background. If the app quits completely, opening a specific item requires a service that still knows the target and can reactivate the app.

Without a live default action, Orbit can try to focus a uniquely matching window on Hyprland, even on another workspace. For notifications sent without a default action, Orbit can also ask the desktop to start the app if it finds a suitable installed app entry and no matching window. **App launch requested** means the request was sent, not that the app opened a specific message or tab. Orbit never infers links or paths from notification text. Use `--no-app-fallback` to disable both fallbacks. Mirror can send a default action only if the other daemon exposes `InvokeAction`; it doesn't show Native action buttons.

### Receive notifications in Orbit instead of Noctalia

If you use Noctalia and want Orbit to show new app notifications, start Orbit with:

```sh
./orbit --app-notifications --notification-backend native --allow-noctalia-handoff
```

This flag gives permission on every launch that includes it. Orbit checks that the current receiver belongs to your user and runs the same executable as `/usr/bin/noctalia`. If verification fails or the receiver refuses to yield, Orbit still runs without Native notifications. Avoid starting or switching notification services at the same time: D-Bus checks ownership and transfers it in separate steps.

Noctalia keeps running. Old notifications, their actions and your Do Not Disturb setting do not transfer. Add `--app-dnd` to start quietly. To switch back, exit Orbit and remove the handoff flag from your launch command. Noctalia can resume receiving notifications when Orbit exits.

## Build

**Upgrading to 0.2.0?** Orbit now uses one layout. Remove `--style` and its value from launch commands and delete the `style` key from `config.toml`. The border is off by default, so remove `--no-border` and the `border` key too. To show a border, use `--notch-border` or `notch_border = true`.

Use a C17 compiler, GNU Make and `pkg-config`. Install development files for GTK4, gtk4-layer-shell, Wayland client, GLib/GIO, Cairo, Pango, GdkPixbuf, libpulse and its GLib main loop, FFTW3 (single precision), PipeWire, JSON-GLib and AT-SPI. The optional calendar helper uses Python 3, PyGObject and Evolution Data Server.

```sh
make -j4 CFLAGS='-O2 -Werror' all test-binaries
./build/orbit --help
```

`build/orbit` is the overlay. `build/orbit-tabs` and `build/orbit-agenda` are helpers. Building does not install anything, start a service or change desktop settings. Run `./build/orbit --motion dynamic` from a terminal in your Wayland session. Point at the clock or track at the top of the screen to open Home. Press `Ctrl+C` in the terminal to stop Orbit.

### Build with Rust and C17

The default `make` build still uses C17 alone. To try the Rust entry point, install Rust 1.85 or newer and Cargo in addition to the native dependencies above. From the repository root, run:

```sh
make rust
./build/rust/orbit --help
```

`make rust` uses Cargo and `cc` to compile the same C17 overlay. It puts the executable, both helpers, `Geist.ttf` and its [license](assets/fonts/OFL.txt) in `build/rust/`. Keep these files together. Start Orbit with `./build/rust/orbit --motion dynamic`. `cargo build --release --locked` alone builds the executable without staging the helpers or font. Both builds use the same display lock, so stop the other instance before launching either one on your desktop.

Rust reads the settings and applies command-line overrides. C validates the resulting options before starting GTK and still handles the event loop and rendering. Both builds use `native/sources.txt` and `native/packages.txt`. Cargo also compiles `src/orbit_settings.c` for the Settings window. When adding a user setting, update the C option table in `src/main.c` and the matching catalog entry under `src/config/settings/`. Include English and Vietnamese labels and descriptions. Run `cargo test --locked` to check that the catalog matches the native options.

## Control a running overlay

Both 0.2.0 builds support commands. Start Orbit normally, then run a command from another terminal in the same Wayland session. These examples use the Rust build; use `./build/orbit` for the C build.

```sh
./build/rust/orbit toggle    # Switch between compact and expanded
./build/rust/orbit expand    # Open Orbit, or leave it open
./build/rust/orbit collapse  # Return to the compact view
./build/rust/orbit status    # Print expanded or collapsed
./build/rust/orbit reload    # Apply supported TOML changes without restarting
./build/rust/orbit quit      # Stop Orbit, including its optional supervisor
```

`status` reports the target state even while Orbit is animating. If you expand Orbit with the pointer outside it, the overlay stays open until you move the pointer in and out or collapse it yourself. Fullscreen and game policies still apply. Finish any drag, gesture or camera session before changing state or quitting. Quitting clears running timers and unsaved shelf entries.

Commands use the session D-Bus and target only standalone Orbit on the current Wayland display. They do not launch a second overlay. Only `reload` asks the running instance to read its settings file. A successful command returns 0. If Orbit is unavailable or refuses a command, it returns 1. Invalid commands or extra arguments return 2. Run commands separately from startup options.

For a Hyprland shortcut, replace `/absolute/path/to/orbit` with the full path to your executable and choose an unused key combination:

```ini
bind = SUPER SHIFT, O, exec, /absolute/path/to/orbit toggle
```

## Navigate the Time page

In builds from source after 0.2.0, click the clock icon on Home to open **Time**. Use the icons at the top to return Home or switch pages without stopping the timer. Moving the pointer away and back won't reopen Time just because a timer is running. Click the compact timer to open it directly when context opening is enabled.

![Time in 0.2.0 with a close button (left) and the new Time page with navigation shortcuts (right), using sample data](docs/images/time-navigation.png)

For touchpad navigation, `--page-order` accepts `home,shelf,calendar,notifications,quick,time`. Existing five-page lists still work: Orbit adds `time` at the end. To open Time by default, use `--default-page time` or set `default_page = "time"` in the Rust build.

## Choose what Orbit shows when compact

In the **Rust build**, open **Home** and click a card in the bottom row. **Preview** shows what you picked while Home stays open. Move the pointer away to see the compact card. No keyboard shortcut is needed. Scrolling still controls volume where it did before.

- **Auto** lets Orbit choose what to show. This is the default.
- Click **Clock**, **Media**, **Timer**, **Notifications** or **Performance** to show that card for 15 seconds from your last selection. Unavailable choices are dimmed. For example, Media needs a player and Timer needs an active timer.
- Click **Pin** to keep the current card. **Unpin** or **Auto** restores automatic selection. Choosing another card starts a new 15-second selection. Pins are not saved when Orbit exits.

The compact bar changes width to fit the card. **Performance** shows available CPU usage, RAM usage and CPU temperature while the card or its preview is visible. If you enabled `--gpu-probe` and opened Quick Tools, Orbit can also show its last GPU reading for up to one minute. The card never queries the GPU itself.

**Notifications** shows only the unread count. If a pinned source disappears, Orbit uses Auto until it returns. Critical battery warnings and timer alerts can still appear. Ordinary app banners are hidden while a choice is active; notification history and Do Not Disturb keep their usual behavior.

## Open Orbit Settings

In the **Rust build from current source** (GTK 4.12 or later), click the gear on Home or run `./build/rust/orbit settings`. The window works even if the overlay is stopped. Opening it again brings back the same draft. The 0.2.0 release and C-only builds do not include this window.

![Orbit Settings in light mode with illustrations of the bar with and without a border](docs/images/settings.png)

Browse the tabs and **More**, or search all nine categories by name or TOML key. The illustrations use sample data and don’t show the current state of your desktop. Use the language menu to switch between English and Vietnamese without losing edits. [General in dark mode](docs/images/settings-general.png) · [Vietnamese interface](docs/images/settings-vi.png) · [Find the gear on Home](docs/images/settings-shortcut.png)

To change **only the Settings window**, open **⋯ → [Settings appearance](docs/images/settings-theme.png)**. Choose **System** (the default), **Light** or **Dark**, then pick Obsidian, Midnight (the default), Graphite, Aurora or Nord. System follows your desktop’s color preference, falling back to the GTK theme. The window updates immediately. Orbit remembers the mode and palette in `settings-theme` and `settings-palette` under `$XDG_STATE_HOME/orbit/` (usually `~/.local/state/orbit/`). These choices don’t change the bar or your configuration draft.

Settings uses the bundled Geist font on supported Linux builds with Pango 1.56.4 or newer. If it can’t load the font, it uses locally available fonts. Orbit doesn’t install fonts on your desktop.

Changes stay in the draft until you save. Resetting removes overrides so Orbit can use its defaults. Saving an existing file keeps its previous contents in `config.toml.bak` beside it. If another editor changed the file, review those changes before reloading: reloading discards your draft.

If Orbit cannot read the file, the controls show defaults and stay disabled. Correct `config.toml` in a text editor and choose **Reload file**. Settings does not follow symbolic links in the configuration path.

**Save changes** writes the file without changing the running overlay. For example, choose **Appearance → With border**, save, then run `orbit reload` to see the outline on the bar. **Reload file** does the reverse: it reads the file into the Settings window. If any changes require a restart, [reload](#reload-settings-without-restarting) applies none of them. Settings take effect on the next launch unless overridden by command-line options.

## Save your settings

**Requires a Rust build of Orbit 0.2.0 or later.** The C-only build does not read TOML.

Create `~/.config/orbit/config.toml` in a text editor. If `XDG_CONFIG_HOME` is an absolute path, use `$XDG_CONFIG_HOME/orbit/config.toml` instead. The file is optional. For example, to reserve space at the top of the screen and hide playback messages while keeping media controls:

```toml
motion = "dynamic"
reserve_space = true
offset_y = 0
media_alerts = false
```

Check the file before restarting Orbit. Run these commands from the repository root:

```sh
./build/rust/orbit --check-config
./build/rust/orbit --help
```

The first command checks the settings without opening a window or claiming notifications. A missing file uses the defaults. A malformed file, unknown key or invalid setting stops startup with exit code 2. Correct the reported setting and run the check again. `--help` works even if the file is broken.

Use the option names in `--help` without the leading `--`, replacing hyphens with underscores. Keep all keys at the top level. Use integers for numeric options, quoted strings for text and comma-separated lists, and `true` or `false` for switches. For a switch like `--no-media-alerts`, omit `no_` and set `media_alerts = false`. The `--smoke`, `--demo-media` and `--check-config` commands are not settings.

Command-line options override the file for one launch. For example, `./build/rust/orbit --motion smooth --media-alerts` changes the animation and turns playback messages back on without editing the file. Both `--webcam` and `--no-webcam` are supported. If you run Orbit through a service, check its launch arguments when a setting appears to have no effect.

Notifications remain off by default. To enable Native notifications, set `app_notifications = true` and `notification_backend = "native"`. Set `allow_noctalia_handoff = true` only if you want Orbit to take over from Noctalia on every launch. Remove that permission before disabling notifications or switching to Mirror. Notification settings take effect on the next launch.

### Reload settings without restarting

Save `config.toml`, then run `orbit reload` (or `./build/rust/orbit reload` from the repository root). You can reload `background_color`, `accent_color`, `background_opacity`, `notch_border`, and `volume_step`. The running Rust instance reads the same config location it used at startup, and its original command-line overrides still win.

If the file is invalid or a changed setting needs a restart, Orbit reports the error and applies **none** of the changes. To apply only the supported changes, undo the edits that require a restart and rerun `reload`. A successful reload leaves running timers, the in-memory Shelf, and notification history in place. Changing the notification backend, monitor layout, or motion mode still requires a restart. The C-only build can send commands to a running Rust instance but cannot read TOML itself.

## Isolated checks

Run from the repository root. `test-binaries` only compiles the tests. Use the wrappers for tests that interact with a display, clipboard, audio server or notification service.

```sh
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

## Privacy

Use `--no-tab-sources` to disable media-tab lookup through accessibility APIs. Notification delivery can expose message text to the receiver. Calendar integration and persistent Shelf storage are optional. Persisted file references are not encrypted. Do not use personal data in test fixtures.

## License

Copyright (C) 2026 nchh06 and Orbit contributors.

Orbit is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the Free
Software Foundation, either version 3 of the License, or (at your option)
any later version (`GPL-3.0-or-later`).

This program is distributed in the hope that it will be useful, but WITHOUT
ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
FOR A PARTICULAR PURPOSE. See [LICENSE](LICENSE) for the full terms.

External libraries retain their own licenses. The spectrum analyzer links
against [FFTW](https://www.fftw.org/) (`fftw3f`, GPL-2.0-or-later).

## Calendar references

The Vietnamese lunar calendar in [`src/island_holidays.c`](src/island_holidays.c)
uses UTC+7 civil days for 2000–2050. Its numerical approximations refer to:

- Fred Espenak and Jean Meeus, [Polynomial Expressions for Delta T](https://eclipse.gsfc.nasa.gov/SEhelp/deltatpoly2004.html), for the difference between terrestrial and universal time.
- Jean Meeus, *Astronomical Algorithms*, 1st ed., chapter 47 (mean lunar phase), and 2nd ed., chapters 25 and 49 (solar longitude and corrections to new moon times).
- P. Bretagnon and G. Francou, *Planetary theories in rectangular and spherical variables: VSOP87 solutions*, Astronomy and Astrophysics 202 (1988), 309–315, [CDS catalogue VI/81](https://cdsarc.cds.unistra.fr/viz-bin/cat/VI/81). Orbit uses the 34, 12 and 4 largest-amplitude terms of the [IMCCE VSOP87D Earth](https://ftp.imcce.fr/pub/ephem/planets/vsop87/VSOP87D.ear) longitude series L0, L1 and L2 respectively, rounded with amplitudes scaled by 10⁸.
