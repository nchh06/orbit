# Orbit Standalone

Orbit is a GTK4 overlay for Wayland desktops with layer-shell support. It has two layouts, `island` and `notch`, with media controls, a calendar, timers and a file shelf.

**Development snapshot, not a standalone release.** The C17 application builds without a shell plugin. Settings, Control Center, theme and notification handling still contain Noctalia integrations. Native mode can request notification ownership from Noctalia. Do not enable it on a live desktop for testing. This snapshot also retains the existing session lock and optional Shelf storage path.

## Build

Use a C17 compiler, GNU Make and `pkg-config`. Install development files for GTK4, gtk4-layer-shell, Wayland client, GLib/GIO, Cairo, Pango, GdkPixbuf, libpulse and its GLib main loop, FFTW3 (single precision), PipeWire, JSON-GLib and AT-SPI. The optional calendar helper uses Python 3, PyGObject and Evolution Data Server.

```sh
make -j4 CFLAGS='-O2 -Werror' all test-binaries
./build/orbit --help
```

`build/orbit` is the overlay. `build/orbit-tabs` and `build/orbit-agenda` are helpers. Building does not install anything, start a service or change desktop settings.

## Isolated checks

Run from the repository root. `test-binaries` only compiles the tests. Use the wrappers for tests that interact with a display, clipboard, audio server or notification service.

```sh
./build/test-events
python3 -B tests/test_agenda.py
bash tests/audio-isolated.sh
bash tests/isolated-wayland.sh regression
ORBIT_SOAK_ROUNDS=1 bash tests/isolated-wayland.sh native
```

The wrappers target a merged `/usr` Linux layout. They need Bubblewrap and `dbus-run-session`. Audio tests use PipeWire, PipeWire Pulse, WirePlumber and `pactl` with a silent virtual sink. Wayland tests require virtual KWin and an accessible DRM render node. The Native test uses Python with PyGObject, `pw-cli`, a private PipeWire server and simulated Do Not Disturb state. No running Noctalia session is required.

For longer runs, use `bash tests/isolated-wayland.sh ui` to exercise both layouts or omit `ORBIT_SOAK_ROUNDS` to run all 30 Native rounds. These tests use synthetic inputs and do not establish compatibility with physical devices.

## Privacy

Use `--no-tab-sources` to disable media-tab lookup through accessibility APIs. Notification delivery can expose message text to the receiver. Calendar integration and persistent Shelf storage are optional. Persisted file references are not encrypted. Do not use personal data in test fixtures.

## License

Copyright (C) 2026 nchh06 and Orbit Standalone contributors.

Orbit Standalone is free software: you can redistribute it and/or modify it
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
