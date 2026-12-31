use std::ffi::c_int;

// Keep these values in sync with orbit_display.h.
const AUTO: c_int = 0;
const CLOCK: c_int = 1;
const PERFORMANCE: c_int = 5;

const MODE_AUTO: c_int = 0;
const MODE_MANUAL: c_int = 1;
const MODE_PINNED: c_int = 2;
const DEFAULT_HOLD_SECONDS: c_int = 15;
const SECOND_US: i64 = 1_000_000;

#[repr(C)]
pub struct OrbitDisplay {
    selected: c_int,
    mode: c_int,
    deadline_us: i64,
}

fn explicit(kind: c_int) -> bool {
    (CLOCK..=PERFORMANCE).contains(&kind)
}

fn is_available(kind: c_int, available: u32) -> bool {
    kind == AUTO || (explicit(kind) && (available & (1_u32 << kind)) != 0)
}

impl OrbitDisplay {
    const AUTO_STATE: Self = Self {
        selected: AUTO,
        mode: MODE_AUTO,
        deadline_us: 0,
    };

    // An unavailable source can return without losing the user's choice.
    fn intent(&self, now_us: i64) -> c_int {
        if explicit(self.selected)
            && (self.mode == MODE_PINNED || (self.mode == MODE_MANUAL && now_us < self.deadline_us))
        {
            self.selected
        } else {
            AUTO
        }
    }
}

// The C caller lends an initialized state for this call only, exclusively
// for mutators. Null is accepted as a no-op (or AUTO for the reader).
#[unsafe(no_mangle)]
pub unsafe extern "C" fn orbit_display_select(
    state: *mut OrbitDisplay,
    available: u32,
    kind: c_int,
    now_us: i64,
    hold_seconds: c_int,
) {
    let Some(state) = (unsafe { state.as_mut() }) else {
        return;
    };
    if !is_available(kind, available) {
        return;
    }
    *state = if kind == AUTO {
        OrbitDisplay::AUTO_STATE
    } else {
        OrbitDisplay {
            selected: kind,
            mode: MODE_MANUAL,
            deadline_us: now_us.saturating_add(
                i64::from(if (5..=120).contains(&hold_seconds) {
                    hold_seconds
                } else {
                    DEFAULT_HOLD_SECONDS
                }) * SECOND_US,
            ),
        }
    };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn orbit_display_pin(
    state: *mut OrbitDisplay,
    available: u32,
    automatic: c_int,
    now_us: i64,
) {
    let Some(state) = (unsafe { state.as_mut() }) else {
        return;
    };
    let selected = match (state.mode, state.intent(now_us)) {
        (MODE_PINNED, _) => AUTO,
        (MODE_MANUAL, selected) if selected != AUTO => selected,
        _ if is_available(automatic, available) => automatic,
        _ => AUTO,
    };
    *state = if selected == AUTO {
        OrbitDisplay::AUTO_STATE
    } else {
        OrbitDisplay {
            selected,
            mode: MODE_PINNED,
            deadline_us: 0,
        }
    };
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn orbit_display_restore_pin(state: *mut OrbitDisplay, kind: c_int) {
    if let Some(state) = (unsafe { state.as_mut() })
        && explicit(kind)
    {
        *state = OrbitDisplay {
            selected: kind,
            mode: MODE_PINNED,
            deadline_us: 0,
        };
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn orbit_display_reset(state: *mut OrbitDisplay) {
    if let Some(state) = unsafe { state.as_mut() } {
        *state = OrbitDisplay::AUTO_STATE;
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn orbit_display_effective(
    state: *const OrbitDisplay,
    available: u32,
    now_us: i64,
) -> c_int {
    let Some(state) = (unsafe { state.as_ref() }) else {
        return AUTO;
    };
    let selected = state.intent(now_us);
    if is_available(selected, available) {
        selected
    } else {
        AUTO
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const MEDIA: c_int = 2;
    const TIMER: c_int = 3;
    const CLOCK_MEDIA: u32 = (1 << CLOCK) | (1 << MEDIA);
    const MANUAL_US: i64 = DEFAULT_HOLD_SECONDS as i64 * SECOND_US;

    unsafe fn select(state: *mut OrbitDisplay, available: u32, kind: c_int, now_us: i64) {
        unsafe { orbit_display_select(state, available, kind, now_us, DEFAULT_HOLD_SECONDS) };
    }

    #[test]
    fn custom_manual_duration_and_pin_restore() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            orbit_display_select(&mut state, CLOCK_MEDIA, MEDIA, 7, 5);
            assert_eq!(state.deadline_us, 5 * SECOND_US + 7);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, 5 * SECOND_US + 6),
                MEDIA
            );
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, 5 * SECOND_US + 7),
                AUTO
            );
            orbit_display_select(&mut state, CLOCK_MEDIA, CLOCK, 9, 120);
            assert_eq!(state.deadline_us, 120 * SECOND_US + 9);
            orbit_display_select(&mut state, CLOCK_MEDIA, CLOCK, 9, c_int::MAX);
            assert_eq!(state.deadline_us, MANUAL_US + 9);
            orbit_display_restore_pin(&mut state, MEDIA);
            assert_eq!(orbit_display_effective(&state, 1 << CLOCK, i64::MAX), AUTO);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, i64::MAX),
                MEDIA
            );
            orbit_display_restore_pin(&mut state, c_int::MAX);
            assert_eq!(state.selected, MEDIA);
        }
    }

    #[test]
    fn select_jumps_directly_and_auto_resets_without_a_mask() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            for kind in CLOCK..=PERFORMANCE {
                select(&mut state, 1 << kind, kind, 0);
                assert_eq!(orbit_display_effective(&state, 1 << kind, 0), kind);
                assert_eq!(state.mode, MODE_MANUAL);
            }
            select(&mut state, 0, AUTO, 1);
            assert_eq!(state.mode, MODE_AUTO);
            assert_eq!(state.selected, AUTO);
            assert_eq!(state.deadline_us, 0);
        }
    }

    #[test]
    fn unavailable_or_invalid_selection_leaves_state_unchanged() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            select(&mut state, CLOCK_MEDIA, MEDIA, 0);
            for (mask, kind) in [
                (CLOCK_MEDIA, TIMER),
                (u32::MAX, c_int::MIN),
                (u32::MAX, c_int::MAX),
            ] {
                select(&mut state, mask, kind, 1);
                assert_eq!(state.mode, MODE_MANUAL);
                assert_eq!(state.selected, MEDIA);
                assert_eq!(state.deadline_us, MANUAL_US);
            }
            orbit_display_pin(&mut state, CLOCK_MEDIA, CLOCK, 2);
            select(&mut state, 1 << CLOCK, MEDIA, 3);
            assert_eq!(state.mode, MODE_PINNED);
            assert_eq!(state.selected, MEDIA);
            assert_eq!(state.deadline_us, 0);
        }
    }

    #[test]
    fn manual_renews_and_expires_at_the_deadline() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            select(&mut state, CLOCK_MEDIA, MEDIA, 0);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, MANUAL_US - 1),
                MEDIA
            );
            select(&mut state, CLOCK_MEDIA, MEDIA, MANUAL_US - 1);
            let deadline = 2 * MANUAL_US - 1;
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, deadline - 1),
                MEDIA
            );
            assert_eq!(orbit_display_effective(&state, CLOCK_MEDIA, deadline), AUTO);
            select(&mut state, CLOCK_MEDIA, CLOCK, deadline);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, deadline),
                CLOCK
            );
            orbit_display_pin(&mut state, CLOCK_MEDIA, MEDIA, deadline + MANUAL_US);
            assert_eq!(state.mode, MODE_PINNED);
            assert_eq!(state.selected, MEDIA);
        }
    }

    #[test]
    fn absent_manual_choice_is_restored_and_can_be_pinned() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            select(&mut state, CLOCK_MEDIA, MEDIA, 0);
            assert_eq!(orbit_display_effective(&state, 1 << CLOCK, 1), AUTO);
            assert_eq!(orbit_display_effective(&state, CLOCK_MEDIA, 2), MEDIA);
            orbit_display_pin(&mut state, 1 << CLOCK, CLOCK, 3);
            assert_eq!(state.mode, MODE_PINNED);
            assert_eq!(orbit_display_effective(&state, 1 << CLOCK, i64::MAX), AUTO);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, i64::MAX),
                MEDIA
            );
            orbit_display_pin(&mut state, 1 << CLOCK, CLOCK, i64::MAX);
            assert_eq!(state.mode, MODE_AUTO);
            assert_eq!(state.selected, AUTO);
            assert_eq!(state.deadline_us, 0);
        }
    }

    #[test]
    fn pin_uses_an_available_automatic_choice_then_selection_becomes_manual() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            orbit_display_pin(&mut state, CLOCK_MEDIA, TIMER, 0);
            assert_eq!(state.mode, MODE_AUTO);
            orbit_display_pin(&mut state, CLOCK_MEDIA, MEDIA, 0);
            assert_eq!(state.mode, MODE_PINNED);
            select(&mut state, 1 << CLOCK, CLOCK, MANUAL_US);
            assert_eq!(state.mode, MODE_MANUAL);
            assert_eq!(
                orbit_display_effective(&state, 1 << CLOCK, MANUAL_US),
                CLOCK
            );
            orbit_display_reset(&mut state);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, MANUAL_US),
                AUTO
            );
            assert_eq!(state.deadline_us, 0);
        }
    }

    #[test]
    fn extreme_times_and_invalid_state_are_safe() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            select(&mut state, CLOCK_MEDIA, MEDIA, i64::MIN);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, i64::MIN),
                MEDIA
            );
            assert_eq!(state.deadline_us, i64::MIN + MANUAL_US);
            select(&mut state, CLOCK_MEDIA, CLOCK, i64::MAX - 1);
            assert_eq!(state.deadline_us, i64::MAX);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, i64::MAX - 1),
                CLOCK
            );
            assert_eq!(orbit_display_effective(&state, CLOCK_MEDIA, i64::MAX), AUTO);
            state.selected = c_int::MAX;
            state.mode = MODE_PINNED;
            assert_eq!(orbit_display_effective(&state, u32::MAX, 0), AUTO);
            orbit_display_pin(&mut state, u32::MAX, CLOCK, 0);
            assert_eq!(state.mode, MODE_AUTO);
            state.mode = -1;
            state.selected = MEDIA;
            assert_eq!(orbit_display_effective(&state, CLOCK_MEDIA, 0), AUTO);
            orbit_display_pin(&mut state, u32::MAX, c_int::MIN, 0);
            assert_eq!(state.mode, MODE_AUTO);
            assert_eq!(
                orbit_display_effective(std::ptr::null(), CLOCK_MEDIA, 0),
                AUTO
            );
        }
    }
}
