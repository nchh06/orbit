#pragma once

#include <stddef.h>

/* Keep the palette on this window, including popovers attached to its widgets. */
#define ORBIT_PALETTE(theme, canvas, toolbar, panel, input, line, text, muted, accent, wash, on_accent, error) \
    theme " { background: " canvas "; color: " text "; box-shadow: none; text-shadow: none; }" \
    theme ".csd:not(.maximized):not(.fullscreen) { border: 1px solid " line "; }" \
    theme " headerbar, " theme " .orbit-compact-toolbar, " theme " .orbit-tabs { background: " toolbar "; color: " text ";" \
    " border-color: " line "; }" \
    theme " .orbit-tabs { background: " canvas "; }" \
    theme " .orbit-sheet, " theme " .orbit-page, " theme " scrolledwindow > viewport { background: transparent; }" \
    theme " windowcontrols button, " theme " windowcontrols button:backdrop { background: transparent; color: " text ";" \
    " opacity: 1; border: 1px solid transparent; box-shadow: none; }" \
    theme " windowcontrols button image, " theme " windowcontrols button:backdrop image { color: " text "; opacity: 1; }" \
    theme " .orbit-scene-rail { border-color: " line "; }" \
    theme " .orbit-card, " theme " .orbit-choice, " theme " .orbit-extra > title { background: " panel "; border-color: " line "; }" \
    theme " .orbit-flat-card { background: transparent; border-color: " line "; }" \
    theme " .orbit-card separator, " theme " .orbit-menu separator { background: " line "; }" \
    theme " .dim-label, " theme " .orbit-status, " theme " .orbit-eyebrow { color: " muted "; opacity: 1; }" \
    theme " .orbit-brand-icon { color: " accent "; background: " wash "; border-color: " line "; }" \
    theme " .orbit-section-title { color: " accent "; }", \
    theme " entry, " theme " searchentry, " theme " dropdown > button, " theme " menubutton > button," \
    theme " .orbit-banner button { background: " input "; background-image: none; color: " text ";" \
    " border: 1px solid " line "; box-shadow: none; }" \
    theme " entry placeholder, " theme " searchentry placeholder { color: " muted "; }" \
    theme " entry image, " theme " searchentry image { color: " muted "; }" \
    theme " entry text, " theme " searchentry text { color: inherit; }" \
    theme " entry text selection, " theme " searchentry text selection { background: " accent "; color: " on_accent "; }" \
    theme " popover > contents, " theme " popover > arrow { background: " panel "; color: " text "; border-color: " line "; }" \
    theme " popover listview, " theme " popover list { background: " panel "; color: " text "; }" \
    theme " popover row:selected { background: " wash "; color: " accent "; }", \
    theme " .orbit-menu button, " theme " .orbit-menu checkbutton, " theme " .orbit-nav {" \
    " color: " text "; background: transparent; box-shadow: none; }" \
    theme " button:hover:not(:disabled), " theme " .orbit-menu checkbutton:hover, " theme " popover row:hover," \
    theme " .orbit-choice:hover { background: " wash "; }" \
    theme " .orbit-nav.orbit-selected, " theme " .orbit-more.orbit-selected > button { background: " wash "; color: " accent "; }" \
    theme " .orbit-tabs .orbit-nav.orbit-selected, " theme " .orbit-tabs .orbit-more.orbit-selected > button {" \
    " box-shadow: inset 0 -2px " accent "; }" \
    theme " .orbit-more:not(.orbit-selected) > button:not(:hover) { background: transparent; border-color: transparent; }" \
    theme " .orbit-choice.orbit-selected { color: " text "; background: " wash "; border-color: " accent "; }" \
    theme " .orbit-save:not(:disabled), " theme " switch:checked, " theme " checkbutton check:checked," \
    theme " checkbutton radio:checked { background: " accent "; background-image: none; color: " on_accent ";" \
    " border-color: " accent "; text-shadow: none; }" \
    theme " .orbit-save:hover:not(:disabled) { background: mix(" accent ", " on_accent ", .13); }" \
    theme " .orbit-save:disabled { background: " input "; background-image: none; color: " muted ";" \
    " border-color: " line "; box-shadow: none; text-shadow: none; }" \
    theme " switch, " theme " checkbutton check, " theme " checkbutton radio { background: " input ";" \
    " background-image: none; color: " text "; border: 1px solid " muted "; box-shadow: none; }" \
    theme " switch slider { background: " muted "; background-image: none; border: 0; box-shadow: none; }" \
    theme " switch:checked slider { background: " on_accent "; }", \
    theme " scrollbar { background: transparent; }" \
    theme " scrollbar slider { background: alpha(" muted ", .45); border: 0; box-shadow: none; }" \
    theme " scrollbar slider:hover { background: " muted "; }" \
    theme " button:focus-visible, " theme " checkbutton:focus-visible, " theme " switch:focus-visible," \
    theme " row:focus-visible { outline: 2px solid " accent "; outline-offset: 1px; }" \
    theme " entry:focus-within, " theme " searchentry:focus-within { border-color: " accent "; }" \
    theme " .orbit-banner { background: mix(" panel ", " error ", .10); border-color: " error "; }" \
    theme " label.error, " theme " .orbit-status.error, " theme " .orbit-status.error label { color: " error "; }" \
    theme " entry.error, " theme " .error > button { border-color: " error "; }"

static const char *const css_rules[] = {
    ".orbit-window, .orbit-window label, .orbit-window button, .orbit-window entry, .orbit-window text {"
    " font-family: 'Geist', 'Adwaita Sans', sans-serif; }"
    ".orbit-window.csd { border-radius: 12px; }"
    ".orbit-window.maximized, .orbit-window.fullscreen { border: 0; border-radius: 0; }"
    ".orbit-window label, .orbit-window .orbit-nav image, .orbit-window .orbit-more image {"
    " color: inherit; text-shadow: none; }"
    ".orbit-window headerbar { min-height: 48px; border: 0; border-bottom: 1px solid transparent;"
    " box-shadow: none; padding: 0 12px; }"
    ".orbit-window headerbar button, .orbit-window headerbar searchentry { min-height: 30px; }"
    ".orbit-window headerbar button { padding: 2px 9px; border-radius: 7px; }"
    ".orbit-window headerbar windowcontrols button { min-width: 26px; min-height: 26px; padding: 1px; }"
    ".orbit-window.orbit-narrow headerbar { padding: 0 5px; }"
    ".orbit-window .orbit-brand { font-size: 1.16em; font-weight: 650; }"
    ".orbit-window .orbit-brand-icon { border: 1px solid transparent; border-radius: 7px; }"
    ".orbit-window .orbit-actions > button { font-size: 1.12em; min-width: 25px; }"
    ".orbit-window .orbit-save { font-weight: 750; border-radius: 8px; }"
    ".orbit-window .orbit-compact-toolbar { border-bottom-width: 1px; border-bottom-style: solid; padding: 8px 12px; }"
    ".orbit-window .orbit-tabs { padding: 6px 12px; border-bottom: 1px solid transparent; }"
    ".orbit-window .orbit-tabs .orbit-nav, .orbit-window .orbit-more > button {"
    " min-height: 33px; padding: 2px 10px; border-radius: 7px; }"
    ".orbit-window .orbit-more image { -gtk-icon-size: 14px; }"
    ".orbit-window .orbit-scene-rail { padding: 17px 15px 12px 19px; border-right: 1px solid transparent; }"
    ".orbit-window .orbit-scene-inline { padding: 12px 13px 0; }"
    ".orbit-window .orbit-eyebrow { font-size: .81em; font-weight: 650; letter-spacing: .075em; }"
    ".orbit-window .orbit-nav { min-height: 30px; border: 1px solid transparent; border-radius: 7px; padding: 1px 8px; }"
    ".orbit-window .orbit-nav label { font-size: .96em; font-weight: 500; }"
    ".orbit-window .orbit-nav.orbit-selected label { font-weight: 650; }"
    ".orbit-window .orbit-intro { margin-bottom: 3px; }"
    ".orbit-window .orbit-title { font-size: 2em; font-weight: 600; letter-spacing: -.02em; }"
    ".orbit-window.orbit-narrow .orbit-title { font-size: 1.92em; }"
    ".orbit-window .orbit-section-title { font-size: 1.07em; font-weight: 600; }",
    ".orbit-window .orbit-card, .orbit-window .orbit-choice, .orbit-window .orbit-extra > title {"
    " border: 1px solid alpha(currentColor, .17); border-radius: 11px; }"
    ".orbit-window .orbit-flat-card { border-width: 1px 0; border-radius: 0; }"
    ".orbit-window .orbit-flat-card .orbit-row { padding: 8px 1px 8px 2px; }"
    ".orbit-window .orbit-compare { padding: 11px; }"
    ".orbit-window .orbit-choice { padding: 5px; }"
    ".orbit-window .orbit-choice checkbutton { padding: 4px; min-height: 31px; font-weight: 700; }"
    ".orbit-window .orbit-choice-legend { font-size: .9em; }"
    ".orbit-window .orbit-row { padding: 8px 12px; }"
    ".orbit-window .orbit-compact-row { padding: 6px 12px; }"
    ".orbit-window .orbit-row-title { font-weight: 550; }"
    ".orbit-window .orbit-row .dim-label { font-size: .94em; font-weight: 400; }"
    ".orbit-window switch { min-width: 34px; min-height: 18px; border-radius: 12px; padding: 1px; }"
    ".orbit-window switch slider { min-width: 16px; min-height: 16px; border-radius: 10px; }"
    ".orbit-window .orbit-extra > title { padding: 10px 12px; font-weight: 720; }"
    ".orbit-window .orbit-status { padding: 5px 12px; font-size: .92em; }"
    ".orbit-window .orbit-banner { border: 1px solid alpha(currentColor, .2); border-radius: 11px; padding: 11px; }"
    ".orbit-window .orbit-menu { padding: 5px; }"
    ".orbit-window .orbit-menu button, .orbit-window .orbit-menu checkbutton { min-height: 29px; }"
    ".orbit-window .orbit-menu button { padding: 2px 8px; }"
    ".orbit-window .orbit-menu button > label { margin: 0 3px; }"
    ".orbit-window .orbit-menu checkbutton { padding: 1px 7px; border-radius: 7px; }",
    /* Midnight also covers the first frame before an explicit palette is chosen. */
    ORBIT_PALETTE(".orbit-window.orbit-dark", "#10131a", "#1a1c23", "#1e2128", "#1d2027",
                  "#30333a", "#f7f9ff", "#adafb6", "#8ba4ff", "#1d2232", "#0e1016", "#ffb3a3"),
    ORBIT_PALETTE(".orbit-window.orbit-light", "#f4f7ff", "#fcfdff", "#ffffff", "#ffffff",
                  "#d4d7e0", "#111522", "#5a5d69", "#3458cb", "#e0e6fa", "#ffffff", "#993d29"),
    ORBIT_PALETTE(".orbit-window.orbit-dark.orbit-obsidian", "#111113", "#1b1b1c", "#1f1f21", "#1e1e20",
                  "#323234", "#fefefe", "#b2b2b3", "#ededef", "#28282a", "#0e1016", "#ffb3a3"),
    ORBIT_PALETTE(".orbit-window.orbit-light.orbit-obsidian", "#f7f7f8", "#fcfcfd", "#ffffff", "#ffffff",
                  "#d7d7d8", "#111114", "#5b5b5d", "#222228", "#e1e1e2", "#ffffff", "#993d29"),
    ORBIT_PALETTE(".orbit-window.orbit-dark.orbit-graphite", "#18181b", "#212124", "#262629", "#252528",
                  "#38373b", "#f9f7ff", "#b1b0b6", "#a78bfa", "#272432", "#0e1016", "#ffb3a3"),
    ORBIT_PALETTE(".orbit-window.orbit-light.orbit-graphite", "#f8f6fc", "#fdfcff", "#ffffff", "#ffffff",
                  "#d8d6dd", "#171421", "#5f5c67", "#7146b8", "#eae4f5", "#ffffff", "#993d29"),
    ORBIT_PALETTE(".orbit-window.orbit-dark.orbit-aurora", "#101817", "#1a2120", "#1e2625", "#1d2524",
                  "#303837", "#f4fefc", "#abb4b3", "#5eead4", "#182e2b", "#0e1016", "#ffb3a3"),
    ORBIT_PALETTE(".orbit-window.orbit-light.orbit-aurora", "#f2faf7", "#fbfefd", "#ffffff", "#ffffff",
                  "#d2dad8", "#0f181a", "#586061", "#007566", "#d9ece8", "#ffffff", "#993d29"),
    ORBIT_PALETTE(".orbit-window.orbit-dark.orbit-nord", "#242933", "#2d323b", "#31363f", "#30353e",
                  "#42464f", "#f7fbfc", "#b3b8bc", "#88c0d0", "#2e3943", "#0e1016", "#ffb3a3"),
    ORBIT_PALETTE(".orbit-window.orbit-light.orbit-nord", "#ebf1f6", "#f8fbfd", "#ffffff", "#ffffff",
                  "#cdd3d9", "#171e28", "#5b626a", "#2d627c", "#d7e2e9", "#ffffff", "#993d29"),
    NULL
};

#undef ORBIT_PALETTE
