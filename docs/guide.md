# Using Orbit

[Get started](../README.md) · [Compact view](#choose-what-orbit-shows-when-compact) · [Commands](#control-a-running-overlay) · [Configuration](#save-your-settings) · [Notifications](#playback-and-notification-clicks)

Commands below use the Rust build from the repository root. For the prebuilt package, use `./orbit` in the extracted directory instead of `./build/rust/orbit`. For C-only builds, use `./build/orbit` and pass preferences on the command line. Settings, TOML and manual compact card selection need Rust. The Settings window is not in 0.2.0.

## Choose what Orbit shows when compact

In the **Rust build**, open **Home** and click a card in the bottom row. **Preview** shows what you picked while Home stays open. Move the pointer away to see the compact card. No keyboard shortcut is needed. Scrolling still controls volume where it did before.

The 0.2.0 download uses a fixed 15-second selection duration and does not
restore pins after quitting. The Settings controls below require the current
Rust source build.

- **Auto** lets Orbit choose what to show. This is the default.
- Click **Clock**, **Media**, **Timer**, **Notifications** or **Performance** to show that card for 15 seconds by default. Change **Manual selection duration** under **General → Compact bar** (5–120 seconds). The new duration starts with your next selection. Unavailable choices are dimmed: Media needs a player and Timer needs an active timer.
- Click **Pin** to keep the current card. **Unpin** or **Auto** restores automatic selection. Choosing another card clears the pin and starts a new timed selection. To restore the pin after restarting Orbit, turn on **Remember pinned card**. Only the card type is saved, separately for each Wayland display. Turning this setting off removes the saved pin but leaves the current card pinned until you change it or quit.

![General → Compact bar in Orbit Settings, with sample choices for duration, pinning and Performance readings](images/settings-guide-en.png)

[View Compact bar in Vietnamese (Tiếng Việt)](images/settings-guide-vi.png).

The compact bar changes width to fit the card. **Performance** shows available CPU usage, RAM usage and CPU temperature while the card or its preview is visible. If you enabled `--gpu-probe` and opened Quick Tools, Orbit can also show its last GPU reading for up to one minute. The card never queries the GPU itself.

Under **General → Compact bar**, choose **Gauges** or **Minimal**, select and reorder the readings, or change their colors. Blank colors use the original palette. The card only uses readings that Quick Tools allows; changing these options never starts a GPU probe.

![The Performance card with Gauges above and Minimal below, using the same sample readings](images/performance-preferences.png)

**Notifications** shows only the unread count. If a pinned source disappears, Orbit uses Auto until it returns. Critical battery warnings and timer alerts can still appear. Ordinary app banners are hidden while a choice is active; notification history and Do Not Disturb keep their usual behavior.

## Navigate the Time page

In builds from source after 0.2.0, click the clock icon on Home to open **Time**. Use the icons at the top to return Home or switch pages without stopping the timer. Moving the pointer away and back won't reopen Time just because a timer is running. Click the compact timer to open it directly when context opening is enabled.

![Time in 0.2.0 with a close button (left) and the new Time page with navigation shortcuts (right), using sample data](images/time-navigation.png)

For touchpad navigation, `--page-order` accepts `home,shelf,calendar,notifications,quick,time`. Existing five-page lists still work: Orbit adds `time` at the end. To open Time by default, use `--default-page time` or set `default_page = "time"` in the Rust build.

## Control a running overlay

Both 0.2.0 builds support commands. Start Orbit normally, then run a command from another terminal in the same Wayland session. These examples use the Rust build; use `./build/orbit` for the C build.

```sh
./build/rust/orbit toggle    # Switch between compact and expanded
./build/rust/orbit expand    # Open Orbit, or leave it open
./build/rust/orbit collapse  # Return to the compact view
./build/rust/orbit status    # Print expanded or collapsed
./build/rust/orbit reload    # Apply supported TOML changes (Rust only)
./build/rust/orbit quit      # Stop Orbit, including its optional supervisor
```

`status` reports the target state even while Orbit is animating. If you expand Orbit with the pointer outside it, the overlay stays open until you move the pointer in and out or collapse it yourself. Fullscreen and game policies still apply. Finish any drag, gesture or camera session before changing state or quitting. Quitting clears running timers and unsaved shelf entries.

Commands use the session D-Bus and target only standalone Orbit on the current Wayland display. They do not launch a second overlay. Only `reload` asks the running instance to read its settings file. A successful command returns 0. If Orbit is unavailable or refuses a command, it returns 1. Invalid commands or extra arguments return 2. Run commands separately from startup options.

For a Hyprland shortcut, replace `/absolute/path/to/orbit` with the full path to your executable and choose an unused key combination:

```ini
bind = SUPER SHIFT, O, exec, /absolute/path/to/orbit toggle
```

## Save your settings

The Settings window requires the current Rust source build. The 0.2.0
download reads TOML but has no Settings window. The C-only build uses
command-line options and does not read TOML.

1. Click the gear on **Home** or run `./build/rust/orbit settings` from
   the repository root. You can open Settings even when the bar is stopped.
2. Search by label or TOML key. For example, search for `notch_border`
   to find the border setting. Changes in the editor are a draft.
3. Open **Review changes** to compare saved and proposed values before
   you click **Save**. Orbit writes the draft to disk and backs up the
   previous file as `config.toml.bak` if one exists.

In **General**, drag a page to reorder it, pick a position number or use
`Alt` + `↑` / `↓`. To change a color in **Bar appearance**, click its
swatch or enter a hex value such as `#6C55DF`. **Choose** updates the
draft; **Cancel** leaves the color unchanged.

To pick both bar colors from a local PNG or JPEG, open **Colors from an
image…** in **Bar appearance**. Preview the bar, then choose **Use these
colors** to add the background and accent to your draft. You can still
adjust either color before saving. Orbit saves only the color values,
not the image or its path. It does not change or track your wallpaper.

Use **⋮ → Reset group…** or **Reset all settings…** to restore defaults
in your draft. The file does not change until you save. **⋮ → Reload file**
replaces your draft with the current file if it is valid. It does not apply
that file to the bar.

### Edit the TOML file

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

In **Orbit Settings**, click **Save**. Orbit writes the file, then asks
the bar on this Wayland display to apply it when it can. **Saved and
applied** means the bar confirmed the update. If the bar is stopped, it
reads the new settings the next time it starts. If you edited `config.toml`
in a text editor, run `orbit reload` (or `./build/rust/orbit reload`) yourself.

If Settings cannot confirm the update, check that both processes use the same version and configuration path. For example, a systemd service and a terminal can have different `XDG_CONFIG_HOME` values. Settings skips the automatic reload when the paths differ. The `orbit reload` command always reloads the running bar’s file.

The current source build can apply colors, opacity, fonts, the border, scale, corner radius, top offset, reserved space, motion, page order, the expanded clock, volume and brightness steps, and several alert and media options without restarting. The 0.2.0 download supports live changes only to `notch_border`, `accent_color`, `background_color`, `background_opacity` and `volume_step`. The running instance reads the configuration path it used at startup. Command-line options still override the file.

Use **Review changes** before saving. Timer lengths and camera defaults apply to the next session, not one already in progress. If Orbit is busy, finish the current task and choose **Try again**. This reads the saved file without replacing its backup. If the file has changed outside Settings, reload it first.

![Settings before and after adding Review changes, with a saved and draft top offset in the review panel](images/settings-review.png)

If the file is invalid or any change needs a restart, Orbit applies **none** of the changes. Restarting is still required for `app_notifications`, `notification_backend`, `allow_noctalia_handoff`, `auto_restart`, `file_shelf` and `persist_shelf`. Run `orbit reload` to see what is blocking the update. Undo those changes and save again, or restart Orbit when ready. Saving never restarts Orbit.

Live changes keep timers, Shelf items and notification history in memory. Turning on **Hide notification content** permanently removes notification text held by Orbit. Restarting can clear timers and in-memory history. The C-only build can send commands to a running Rust instance but cannot read TOML itself.

## Launcher files

`make install-settings-desktop` uses `~/.local` unless you specify `PREFIX`. To remove the entry, delete only the files you installed under that prefix:

- `share/applications/org.nchh06.Orbit.Settings.desktop`
- `share/icons/hicolor/scalable/apps/org.nchh06.Orbit.Settings.svg`
- `share/icons/hicolor/symbolic/apps/org.nchh06.Orbit.Settings-symbolic.svg`
- `share/icons/hicolor/SIZE/apps/org.nchh06.Orbit.Settings.png` for `16x16`, `24x24`, `32x32`, `48x48`, `64x64`, `96x96`, `128x128`, `256x256` and `512x512`.

Removing the launcher does not delete the application or your settings.

## Startup options

- Use `--accent-color 9addcc` and `--background-color 101010` for custom colors. No shell palette is loaded.
- `--auto-restart` retries exit status 1 at most three times per rolling minute. Omit it if another service manager handles restarts. A busy session lock exits with status 2.
- Notifications are off by default. With `--app-notifications --notification-backend native`, Orbit receives new notifications only if no other service is handling them.
- `--app-notifications --notification-backend mirror` reads active notifications from an existing daemon via its optional `GetNotifications` extension. Standard notification support alone is not enough. Mirroring can duplicate banners.
- `--app-dnd` starts Orbit with app banners and Native sounds muted. Toggle this in Quick Tools. This is **Orbit-only**: it does not read or change the desktop daemon's DND state. Notification history can still be collected in memory. Leave notifications disabled if Orbit should not receive content.
- Shelf is RAM-only by default. `--persist-shelf` stores local references and pins in `$XDG_STATE_HOME/orbit/shelf` (normally `~/.local/state/orbit/shelf`). Running without the option leaves saved references untouched. Orbit does not migrate the plugin's shelf.
- `./build/rust/orbit --help` lists the remaining options. Shell-specific shortcuts and night-light alerts are not available in this release.

## Playback and notification clicks

When you scroll through videos, Orbit keeps the media view for up to two seconds if the player disappears between clips. It waits 600 ms before treating an external pause as intentional. The controls in Orbit respond as soon as the player confirms your command. Use `--no-media-alerts` to hide playback messages without disabling the media view.

Click a Native notification to send its default action back to the app. In the notification center, use a labeled button for a different action, or **More** to see the rest. When notification content is hidden, Orbit also hides the extra action buttons.

With the notification center enabled, Orbit tells apps it can keep notifications after the banner disappears (the `persistence` capability). If an app lets Orbit choose the timeout, you can still click the notification in the center. Apps can set their own deadlines, withdraw or replace notifications, or mark them as temporary so they skip the center. The center keeps up to 32 entries in memory, not on disk. Restarting Orbit clears them. `--no-notification-center` turns off both history and this capability.

If clicks stop working shortly after a banner disappears, try quitting and reopening the sending app while Orbit is running, then test a **new** notification. Some apps check the notification service's capabilities only when they connect. Reconnecting cannot restore an expired action.

Orbit doesn't switch windows or launch another copy after sending an action. The app decides what to open. For a web notification, the browser and website must handle the click to open or select the intended tab. Closing the last window can leave the app running in the background. If the app quits completely, opening a specific item requires a service that still knows the target and can reactivate the app.

Without a live default action, Orbit can try to focus a uniquely matching window on Hyprland, even on another workspace. For notifications sent without a default action, Orbit can also ask the desktop to start the app if it finds a suitable installed app entry and no matching window. **App launch requested** means the request was sent, not that the app opened a specific message or tab. Orbit never infers links or paths from notification text. Use `--no-app-fallback` to disable both fallbacks. Mirror can send a default action only if the other daemon exposes `InvokeAction`; it doesn't show Native action buttons.

## Receive notifications in Orbit instead of Noctalia

If you use Noctalia and want Orbit to show new app notifications, start Orbit with:

```sh
./build/rust/orbit --app-notifications --notification-backend native --allow-noctalia-handoff
```

This flag gives permission on every launch that includes it. Orbit checks that the current receiver belongs to your user and runs the same executable as `/usr/bin/noctalia`. If verification fails or the receiver refuses to yield, Orbit still runs without Native notifications. Avoid starting or switching notification services at the same time: D-Bus checks ownership and transfers it in separate steps.

Noctalia keeps running. Old notifications, their actions and your Do Not Disturb setting do not transfer. Add `--app-dnd` to start quietly. To switch back, exit Orbit and remove the handoff flag from your launch command. Noctalia can resume receiving notifications when Orbit exits.

## Calendar references

The Vietnamese lunar calendar in [`src/island_holidays.c`](../src/island_holidays.c)
uses UTC+7 civil days for 2000–2050. Its numerical approximations refer to:

- Fred Espenak and Jean Meeus, [Polynomial Expressions for Delta T](https://eclipse.gsfc.nasa.gov/SEhelp/deltatpoly2004.html), for the difference between terrestrial and universal time.
- Jean Meeus, *Astronomical Algorithms*, 1st ed., chapter 47 (mean lunar phase), and 2nd ed., chapters 25 and 49 (solar longitude and corrections to new moon times).
- P. Bretagnon and G. Francou, *Planetary theories in rectangular and spherical variables: VSOP87 solutions*, Astronomy and Astrophysics 202 (1988), 309–315, [CDS catalogue VI/81](https://cdsarc.cds.unistra.fr/viz-bin/cat/VI/81). Orbit uses the 34, 12 and 4 largest-amplitude terms of the [IMCCE VSOP87D Earth](https://ftp.imcce.fr/pub/ephem/planets/vsop87/VSOP87D.ear) longitude series L0, L1 and L2 respectively, rounded with amplitudes scaled by 10⁸.
