PKGS := $(strip $(file <native/packages.txt))
AUDIO_TEST_PKGS := glib-2.0 libpulse libpulse-mainloop-glib fftw3f
WARNINGS := -std=c17 -Wall -Wextra -Wpedantic
SOURCES := $(strip $(file <native/sources.txt))
HEADERS := src/island_font.h src/island_tools.h src/island_controls.h src/island_camera.h src/island_quick.h src/island_privacy.h \
	src/island_events.h src/island_fcitx.h src/island_pointer.h \
	src/island_visibility.h src/island_focus.h src/island_playback.h \
	src/island_history.h src/island_view.h src/orbit_display.h src/island_media.h src/island_audio.h src/island_spectrum.h \
	src/island_theme.h src/island_artwork.h src/island_session.h src/orbit_control.h src/island_motion.h \
	src/island_power.h src/island_panel.h src/island_sensors.h src/island_radio.h src/island_lyrics.h \
	src/island_sources.h src/island_timer.h src/island_agenda.h src/island_holidays.h \
	src/island_inbox.h src/island_notifications.h src/island_native.h src/island_shelf_store.h src/orbit_pin_store.h

PREFIX ?= $(HOME)/.local
SETTINGS_DESKTOP_ID := org.nchh06.Orbit.Settings
SETTINGS_SCENES := $(addsuffix .jpg,midnight obsidian graphite aurora nord)
SETTINGS_ICON_SIZES := 16 24 32 48 64 96 128 256 512
SETTINGS_HICOLOR_DIR := $(DESTDIR)$(PREFIX)/share/icons/hicolor

.PHONY: all clean test-binaries rust install-settings-desktop
all: build/orbit build/orbit-tabs build/orbit-agenda

rust: build/orbit-tabs build/orbit-agenda
	cargo build --release --locked --target-dir target
	install -Dm755 target/release/orbit build/rust/orbit
	install -m755 build/orbit-tabs build/rust/orbit-tabs
	install -m644 build/orbit-agenda build/rust/orbit-agenda
	install -m644 assets/fonts/Geist.ttf assets/fonts/OFL.txt build/rust/
	install -m644 assets/icons/orbit.svg build/rust/orbit.svg
	install -Dm644 -t build/rust/settings $(addprefix assets/settings/,$(SETTINGS_SCENES))

install-settings-desktop:
	install -Dm644 -- "assets/$(SETTINGS_DESKTOP_ID).desktop" \
		"$(DESTDIR)$(PREFIX)/share/applications/$(SETTINGS_DESKTOP_ID).desktop"
	install -Dm644 -- assets/icons/orbit.svg \
		"$(SETTINGS_HICOLOR_DIR)/scalable/apps/$(SETTINGS_DESKTOP_ID).svg"
	install -Dm644 -- assets/icons/orbit-symbolic.svg \
		"$(SETTINGS_HICOLOR_DIR)/symbolic/apps/$(SETTINGS_DESKTOP_ID)-symbolic.svg"
	for size in $(SETTINGS_ICON_SIZES); do \
		install -Dm644 -- "assets/icons/orbit-$$size.png" \
			"$(SETTINGS_HICOLOR_DIR)/$${size}x$$size/apps/$(SETTINGS_DESKTOP_ID).png" || exit $$?; \
	done

test-binaries: $(subst _,-,$(patsubst tests/%.c,build/%,$(wildcard tests/test_*.c)))

build/orbit-agenda: src/orbit_agenda.py
	install -Dm644 -- "$<" "$@"

build/test-controls: tests/test_controls.c src/island_controls.c src/island_controls.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_controls.c src/island_controls.c $$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-camera: tests/test_camera.c src/island_camera.c src/island_camera.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0 cairo) \
		$(LDFLAGS) -o "$@" tests/test_camera.c src/island_camera.c $$(pkg-config --libs gio-2.0 cairo) $(LDLIBS)

build/test-history: tests/test_history.c src/island_history.c src/island_history.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gtk4) \
		$(LDFLAGS) -o "$@" tests/test_history.c src/island_history.c $$(pkg-config --libs gtk4) $(LDLIBS)

build/test-privacy: tests/test_privacy.c src/island_privacy.c src/island_privacy.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0 libpipewire-0.3) \
		$(LDFLAGS) -o "$@" tests/test_privacy.c src/island_privacy.c $$(pkg-config --libs glib-2.0 libpipewire-0.3) $(LDLIBS)

build/test-native: tests/test_native.c src/island_native.c src/island_native.h src/island_inbox.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_native.c src/island_native.c $$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-notifications build/test-activation: build/test-%: tests/test_%.c src/island_notifications.c src/island_notifications.h src/island_inbox.c src/island_inbox.h src/island_native.c src/island_native.h src/island_focus.c src/island_focus.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-unix-2.0 json-glib-1.0) \
		$(LDFLAGS) -o "$@" "$<" src/island_notifications.c src/island_inbox.c src/island_native.c src/island_focus.c \
		$$(pkg-config --libs gio-unix-2.0 json-glib-1.0) $(LDLIBS)

build/test-shelf-store: tests/test_shelf_store.c src/island_shelf_store.c src/island_shelf_store.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_shelf_store.c src/island_shelf_store.c \
		$$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-pin-store: tests/test_pin_store.c src/orbit_pin_store.c src/orbit_pin_store.h src/orbit_display.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_pin_store.c src/orbit_pin_store.c $$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-inbox: tests/test_inbox.c src/island_inbox.c src/island_inbox.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_inbox.c src/island_inbox.c $$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-timer: tests/test_timer.c src/island_timer.c src/island_timer.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_timer.c src/island_timer.c $$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-holidays: tests/test_holidays.c src/island_holidays.c src/island_holidays.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_holidays.c src/island_holidays.c $$(pkg-config --libs glib-2.0) -lm $(LDLIBS)

build/test-agenda: tests/test_agenda.c src/island_agenda.c src/island_holidays.c $(HEADERS) Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags pangocairo gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_agenda.c src/island_holidays.c $$(pkg-config --libs pangocairo gio-2.0) -lm $(LDLIBS)

build/orbit-tabs: src/orbit_tabs.c Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $$(pkg-config --cflags atspi-2 gio-2.0) \
		$(LDFLAGS) -o "$@" src/orbit_tabs.c $$(pkg-config --libs atspi-2 gio-2.0) $(LDLIBS)

build/orbit: $(SOURCES) $(HEADERS) Makefile native/packages.txt native/sources.txt
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) $$(pkg-config --cflags $(PKGS)) \
		$(LDFLAGS) -o "$@" $(SOURCES) \
		$$(pkg-config --libs $(PKGS)) -lm $(LDLIBS)

build/test-lyrics: tests/test_lyrics.c src/island_lyrics.c src/island_lyrics.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_lyrics.c src/island_lyrics.c \
		$$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-media: tests/test_media.c src/island_media.c src/island_media.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_media.c src/island_media.c \
		$$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-artwork: tests/test_artwork.c src/island_artwork.c src/island_artwork.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0 gdk-pixbuf-2.0 cairo) \
		$(LDFLAGS) -o "$@" tests/test_artwork.c src/island_artwork.c \
		$$(pkg-config --libs gio-2.0 gdk-pixbuf-2.0 cairo) $(LDLIBS)

build/test-audio: tests/test_audio.c src/island_audio.c src/island_audio.h \
		src/island_spectrum.c src/island_spectrum.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags $(AUDIO_TEST_PKGS)) \
		$(LDFLAGS) -o "$@" tests/test_audio.c src/island_audio.c src/island_spectrum.c \
		$$(pkg-config --libs $(AUDIO_TEST_PKGS)) -lm $(LDLIBS)

build/test-spectrum: tests/test_spectrum.c src/island_spectrum.c src/island_spectrum.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags fftw3f) \
		$(LDFLAGS) -o "$@" tests/test_spectrum.c src/island_spectrum.c \
		$$(pkg-config --libs fftw3f) -lm $(LDLIBS)

build/test-theme: tests/test_theme.c src/island_theme.c src/island_theme.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_theme.c src/island_theme.c \
		$$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-session: tests/test_session.c src/island_session.c src/island_session.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_session.c src/island_session.c \
		$$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-motion: tests/test_motion.c src/island_motion.c src/island_motion.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc \
		$(LDFLAGS) -o "$@" tests/test_motion.c src/island_motion.c -lm $(LDLIBS)

build/test-power: tests/test_power.c src/island_power.c src/island_power.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_power.c src/island_power.c $$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-sensors: tests/test_sensors.c src/island_sensors.c src/island_sensors.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_sensors.c src/island_sensors.c $$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-fcitx: tests/test_fcitx.c src/island_fcitx.c src/island_fcitx.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_fcitx.c src/island_fcitx.c $$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-playback: tests/test_playback.c src/island_playback.c src/island_playback.h src/island_media.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" $< src/island_playback.c $$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-focus: tests/test_focus.c src/island_focus.c src/island_focus.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags json-glib-1.0) \
		$(LDFLAGS) -o "$@" $< src/island_focus.c $$(pkg-config --libs json-glib-1.0) $(LDLIBS)

build/test-visibility: tests/test_visibility.c src/island_visibility.c src/island_visibility.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-unix-2.0) \
		$(LDFLAGS) -o "$@" $< src/island_visibility.c $$(pkg-config --libs gio-unix-2.0) $(LDLIBS)

build/test-pointer: tests/test_pointer.c src/island_pointer.c src/island_pointer.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-unix-2.0) \
		$(LDFLAGS) -o "$@" $< src/island_pointer.c $$(pkg-config --libs gio-unix-2.0) $(LDLIBS)

build/test-events: tests/test_events.c src/island_events.c src/island_events.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags glib-2.0) \
		$(LDFLAGS) -o "$@" tests/test_events.c src/island_events.c $$(pkg-config --libs glib-2.0) $(LDLIBS)

build/test-radio: tests/test_radio.c src/island_radio.c src/island_radio.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_radio.c src/island_radio.c $$(pkg-config --libs gio-2.0) $(LDLIBS)

build/test-panel: tests/test_panel.c src/island_panel.c src/island_panel.h src/island_font.h src/island_holidays.c src/island_holidays.h Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags pangocairo gio-2.0) \
		$(LDFLAGS) -o "$@" tests/test_panel.c src/island_panel.c src/island_holidays.c \
		$$(pkg-config --libs pangocairo gio-2.0) -lm $(LDLIBS)

build/test-shape build/test-font: build/test-%: tests/test_%.c src/island_view.c src/island_panel.c src/island_holidays.c $(HEADERS) Makefile
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags pangocairo gio-2.0) \
		$(LDFLAGS) -o "$@" $< src/island_view.c src/island_panel.c src/island_holidays.c \
		$$(pkg-config --libs pangocairo gio-2.0) -lm $(LDLIBS)

build/test-interaction: tests/test_interaction.c $(SOURCES) $(HEADERS) Makefile native/packages.txt native/sources.txt
	mkdir -p -- build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -Isrc $$(pkg-config --cflags $(PKGS)) \
		$(LDFLAGS) -o "$@" tests/test_interaction.c $(filter-out src/main.c,$(SOURCES)) \
		$$(pkg-config --libs $(PKGS)) -lm $(LDLIBS)

# Link the production Rust controller to the GTK interaction harness without
# requiring Cargo or Rust for the C-only build and its existing test suite.
build/liborbit-display-test.a: src/display.rs Makefile
	mkdir -p -- build
	rustc --edition=2024 --crate-type=staticlib -O "$<" -o "$@"

build/test-smart-display: tests/test_interaction.c $(SOURCES) $(HEADERS) Makefile native/packages.txt native/sources.txt build/liborbit-display-test.a
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARNINGS) -DORBIT_RUST_ENTRY -Isrc $$(pkg-config --cflags $(PKGS)) \
		$(LDFLAGS) -o "$@" tests/test_interaction.c $(filter-out src/main.c,$(SOURCES)) \
		build/liborbit-display-test.a $$(pkg-config --libs $(PKGS)) -lm $(LDLIBS)

clean:
	rm -f -- $(addprefix build/rust/settings/,$(SETTINGS_SCENES))
	rm -f -- build/rust/orbit build/rust/orbit-tabs build/rust/orbit-agenda \
		build/rust/Geist.ttf build/rust/OFL.txt build/rust/orbit.svg
	rm -f -- build/test-history build/test-camera build/test-controls
	rm -f -- build/test-inbox build/test-notifications build/test-native build/test-shelf-store build/test-pin-store build/test-privacy
	rm -f -- build/test-timer build/test-agenda build/test-holidays build/orbit-agenda
	rm -f -- build/orbit build/test-media build/test-artwork build/test-lyrics \
		build/test-audio build/test-spectrum build/test-theme build/test-session \
		build/test-motion build/test-shape build/test-font build/test-interaction build/test-panel build/test-power \
		build/test-sensors build/test-radio build/test-events build/test-fcitx build/test-pointer \
		build/test-focus build/test-visibility build/test-playback
	rm -f -- build/orbit-tabs
