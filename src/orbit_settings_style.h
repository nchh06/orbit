#pragma once

#include <stddef.h>

/* Keep the palette on this window, including popovers attached to its widgets. */
#define ORBIT_PALETTE(theme, canvas, toolbar, sidebar, panel, input, line, text, muted, accent, wash, on_accent, error, serif) \
    theme " { background: " canvas "; color: " text "; box-shadow: none; text-shadow: none; }" \
    theme ".csd:not(.maximized):not(.fullscreen) { border: 1px solid " line "; }" \
    theme " headerbar, " theme " .orbit-compact-toolbar { background: " toolbar "; color: " text ";" \
    " border-color: " line "; }" \
    theme " .orbit-sheet, " theme " .orbit-page, " theme " scrolledwindow > viewport { background: transparent; }" \
    theme " windowcontrols button, " theme " windowcontrols button:backdrop { background: transparent; color: " text ";" \
    " opacity: 1; border: 1px solid transparent; box-shadow: none; }" \
    theme " windowcontrols button image, " theme " windowcontrols button:backdrop image { color: " text "; opacity: 1; }" \
    theme " .orbit-sidebar { background: " sidebar "; border-color: " line "; }" \
    theme " .orbit-card, " theme " .orbit-choice, " theme " .orbit-extra > title { background: " panel "; border-color: " line "; }" \
    theme " .orbit-card separator, " theme " .orbit-menu separator { background: " line "; }" \
    theme " .dim-label, " theme " .orbit-status, " theme " .orbit-eyebrow { color: " muted "; opacity: 1; }" \
    theme " .orbit-title { font-family: " serif "; }" \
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
    theme " .orbit-nav.orbit-selected { background: " wash "; color: " accent "; box-shadow: inset 2px 0 " accent "; }" \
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
    theme " :focus-visible { outline: 2px solid " accent "; outline-offset: 2px; }" \
    theme " entry:focus-within, " theme " searchentry:focus-within { border-color: " accent "; }" \
    theme " .orbit-banner { background: mix(" panel ", " error ", .10); border-color: " error "; }" \
    theme " label.error, " theme " .orbit-status.error, " theme " .orbit-status.error label { color: " error "; }" \
    theme " entry.error, " theme " .error > button { border-color: " error "; }"

static const char *const css_rules[] = {
    ".orbit-window.csd { border-radius: 12px; }"
    ".orbit-window.maximized, .orbit-window.fullscreen { border: 0; border-radius: 0; }"
    ".orbit-window label { color: inherit; text-shadow: none; }"
    ".orbit-window headerbar { min-height: 44px; border: 0; border-bottom: 1px solid transparent;"
    " box-shadow: none; padding: 0 9px; }"
    ".orbit-window headerbar button, .orbit-window headerbar searchentry { min-height: 30px; }"
    ".orbit-window headerbar button { padding: 2px 9px; border-radius: 7px; }"
    ".orbit-window headerbar windowcontrols button { min-width: 26px; min-height: 26px; padding: 1px; }"
    ".orbit-window.orbit-narrow headerbar { padding: 0 5px; }"
    ".orbit-window .orbit-brand { font-weight: 650; }"
    ".orbit-window .orbit-actions > button { font-size: 1.12em; min-width: 25px; }"
    ".orbit-window .orbit-save { font-weight: 750; border-radius: 8px; }"
    ".orbit-window .orbit-compact-toolbar { border-bottom-width: 1px; border-bottom-style: solid; padding: 8px 12px; }"
    ".orbit-window .orbit-sidebar { border-right-width: 1px; border-right-style: solid; }"
    ".orbit-window .orbit-eyebrow { font-size: .81em; font-weight: 650; letter-spacing: .075em; }"
    ".orbit-window .orbit-nav { min-height: 30px; border: 1px solid transparent; border-radius: 7px; padding: 1px 8px; }"
    ".orbit-window .orbit-nav label { font-size: .96em; font-weight: 500; }"
    ".orbit-window .orbit-nav.orbit-selected label { font-weight: 650; }"
    ".orbit-window .orbit-intro { margin-bottom: 3px; }"
    ".orbit-window .orbit-title { font-size: 2.22em; font-weight: 720; letter-spacing: -.023em; }"
    ".orbit-window.orbit-narrow .orbit-title { font-size: 1.92em; }"
    ".orbit-window .orbit-section-title { font-size: 1.02em; font-weight: 680; }",
    ".orbit-window .orbit-card, .orbit-window .orbit-choice, .orbit-window .orbit-extra > title {"
    " border: 1px solid alpha(currentColor, .17); border-radius: 11px; }"
    ".orbit-window .orbit-compare { padding: 11px; }"
    ".orbit-window .orbit-choice { padding: 5px; }"
    ".orbit-window .orbit-choice checkbutton { padding: 4px; min-height: 31px; font-weight: 700; }"
    ".orbit-window .orbit-choice-legend { font-size: .9em; }"
    ".orbit-window .orbit-row { padding: 8px 12px; }"
    ".orbit-window .orbit-compact-row { padding: 6px 12px; }"
    ".orbit-window .orbit-row-title { font-weight: 640; }"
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
    ORBIT_PALETTE(".orbit-window.orbit-light", "#faf8f2", "#f2eee6", "#eeeae1", "#fffdf8",
                  "#f8f5ed", "#dcd9cf", "#272c27", "#5d655a", "#275845", "#dae8dc",
                  "#fffdf8", "#993d29", "serif"),
    ORBIT_PALETTE(".orbit-window.orbit-dark", "#16161d", "#1c1c24", "#191920", "#1e1e27",
                  "#24242e", "#403d4b", "#f2f0f7", "#b8b4c5", "#c4b8ff", "#342c46",
                  "#211835", "#ffb3a3", "sans-serif"),
    NULL
};

#undef ORBIT_PALETTE
