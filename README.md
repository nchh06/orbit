![Orbit — Music, timers and tools for your Wayland desktop](docs/images/readme/hero.png)

<p align="center">
  <a href="https://github.com/nchh06/orbit/releases/tag/v0.2.0"><img src="docs/images/readme/Release.svg" alt="Release: v0.2.0"></a>
  <a href="#build"><img src="docs/images/readme/Linux.svg" alt="Linux: Wayland"></a>
  <a href="#build"><img src="docs/images/readme/Built.svg" alt="Built with: GTK 4"></a>
  <a href="#license"><img src="docs/images/readme/License.svg" alt="License: GPL 3.0+"></a>
</p>

<p align="center">
  <a href="#run-the-linux-x86-64-build"><b>Download</b></a>　·　<a href="#build">Build from source</a>　·　<a href="#open-orbit-settings">Settings</a>　·　<a href="docs/guide.md">User guide</a>
</p>

**Orbit** sits at the top of your screen. Hover over the clock or the current track to open Home. Move away and Orbit folds back into a small bar.

| 🎧 Music | ⏱️ Time | 📂 Shelf |
| --- | --- | --- |
| Pause a track, skip ahead or jump to your favorite part. | Start a timer or check your calendar without leaving your app. | Drop files here and drag them out when you need them. |

## Get started

Orbit runs on **Linux with Wayland and layer-shell**. Hyprland is the primary target. You don’t need Noctalia. Display tracking, game detection and fullscreen rules use Hyprland’s IPC.

**Want the Settings window?** [Build with Rust and C17](#build-with-rust-and-c17). The 0.2.0 download uses a TOML file instead.

| Choose a build | Compact view | Preferences |
| --- | --- | --- |
| [Linux x86-64 download](#run-the-linux-x86-64-build) · 0.2.0 | Automatic or pinned | TOML and command line |
| [Rust + C17](#build-with-rust-and-c17) · current source | Automatic or pinned | Settings window, TOML and command line |
| [C17 only](#build-with-c17-only) | Automatic | Command line |

## Run the Linux x86-64 build

The [0.2.0 package](https://github.com/nchh06/orbit/releases/tag/v0.2.0) requires **glibc 2.43 or newer** and compatible [system libraries](#build). Check with `getconf GNU_LIBC_VERSION`. If your version is older, build from source instead of replacing glibc.

Download the Linux archive and its `.sha256` file into an empty directory. Check the download there:

```sh
sha256sum -c orbit-v0.2.0-linux-x86_64.tar.gz.sha256
```

Continue only if the result says `OK`. Otherwise, download both files again from the same release.

```sh
tar -xzf orbit-v0.2.0-linux-x86_64.tar.gz
cd orbit-v0.2.0-linux-x86_64
./orbit --check-config && ./orbit
```

Keep `orbit`, `orbit-tabs` and `orbit-agenda` together. Nothing starts automatically at login. From another terminal in the same directory, run `./orbit status` to check for `collapsed` or `expanded`. Stop Orbit with `./orbit quit` or press `Ctrl+C` in the original terminal.

Upgrading from 0.1.x? Read the [upgrade and rollback notes](docs/releases/v0.2.0.md) before replacing your installation.

## Build

Install a C17 compiler, GNU Make, `pkg-config` and development files for GTK4, gtk4-layer-shell, Wayland client, GLib/GIO, Cairo, Pango, GdkPixbuf, PulseAudio with its GLib main loop, FFTW3 (single precision), PipeWire, JSON-GLib and AT-SPI. See the [native package list](native/packages.txt) for the overlay. Calendar events optionally use Python 3, PyGObject and Evolution Data Server.

```sh
git clone https://github.com/nchh06/orbit.git
cd orbit
```

### Build with Rust and C17

Use Rust 1.85 or newer, Cargo and GTK 4.12 or newer. From the repository root:

```sh
make rust
./build/rust/orbit --check-config && ./build/rust/orbit
```

Run from `build/rust/` or copy that directory as a unit. `make rust` includes the helpers, icon, Geist font and [font license](assets/fonts/OFL.txt). A direct `cargo build` does not stage these files.

### Build with C17 only

```sh
make -j4
./build/orbit
```

Both builds run in place. Neither installs a service or changes your desktop settings. Use `Ctrl+C` to stop a foreground run. See [control commands](docs/guide.md#control-a-running-overlay) for shortcuts and exit codes.

## Open Orbit Settings

Click the [gear on Home](docs/images/settings-shortcut.png) or run the following command from the repository root. The window works even when the overlay is stopped. It requires the **Rust build from this source tree** and is not in the 0.2.0 download.

```sh
./build/rust/orbit settings
```

![Orbit Settings showing screen position and page navigation](docs/images/settings-general.png)

[Bar appearance](docs/images/settings.png) · [Settings themes](docs/images/settings-theme.png) · [Tiếng Việt](docs/images/settings-vi.png)

Search by label or TOML key across nine categories. **Bar appearance** controls the overlay. **Settings appearance** changes only this window. Choose one of five palettes and follow the system color scheme or select light or dark mode.

Use the language menu at the top to choose English, Vietnamese or the system default. The window remembers your language, mode and palette immediately, without **Save**. It keeps them in `settings-language`, `settings-theme` and `settings-palette` under `$XDG_STATE_HOME/orbit/` (usually `~/.local/state/orbit/`), separate from the TOML file. Settings loads Geist privately with Pango 1.56.4 or newer and falls back to local fonts otherwise.

**Save** writes `~/.config/orbit/config.toml` and backs up an existing file as `config.toml.bak`. If you set `XDG_CONFIG_HOME` to an absolute path, look under `$XDG_CONFIG_HOME/orbit/` instead. Saving does not restart Orbit.

Turn on the bar border and click **Save**. Settings asks the running bar to apply your changes and shows **Saved and applied** when Orbit confirms. If any change needs a restart, Orbit keeps the file but applies none of the changes yet. **⋮ → Reload file** reads the file back into the editor and discards your draft. See [TOML examples and reload rules](docs/guide.md#save-your-settings).

### Optional launcher entry

If `orbit` already points to this Rust build on your desktop’s `PATH`, run `make install-settings-desktop` to add **Orbit Settings** and its icons under `~/.local/share`. This does not install the executable. If the entry does not appear, check `command -v orbit` and try `orbit settings` in a terminal. See [launcher files](docs/guide.md#launcher-files) to remove the entry.

## Troubleshooting

| What happened | What to check |
| --- | --- |
| The executable cannot load a library | Check the [build requirements](#build). The archive uses system libraries. |
| Orbit exits immediately | Run it from a terminal in your Wayland session. Another Orbit instance or the Noctalia plugin may already hold the display lock. Finish timers and save shelf items before switching. |
| A setting has no effect | Check `./orbit --check-config` in the release directory. Command-line options override the file. Most changes need a restart. |
| Settings shows disabled controls | Fix the reported configuration error, then choose **Reload file**. The editor does not follow symbolic links in the configuration path. |
| No app notifications appear | They are off by default. Check [notification modes and conflicts](docs/guide.md#startup-options) before changing your notification service. |

## Privacy and development

By default, the shelf keeps file references only in memory. With `--persist-shelf`, Orbit stores unencrypted references and pins, not copies of your files. Notification receivers can read message text. Use `--no-tab-sources` to disable media tab lookup through accessibility APIs.

[Contributing and tests](CONTRIBUTING.md) · [Report a security issue](SECURITY.md) · [Calendar references](docs/guide.md#calendar-references)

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
