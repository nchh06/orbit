use std::ffi::c_int;

// Keep these values in sync with orbit_display.h.
const AUTO: c_int = 0;
const CLOCK: c_int = 1;
const PERFORMANCE: c_int = 5;
const CHOICES: c_int = PERFORMANCE + 1;

const MODE_AUTO: c_int = 0;
const MODE_MANUAL: c_int = 1;
const MODE_PINNED: c_int = 2;
const MANUAL_US: i64 = 15_000_000;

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

    // Keep the last choice as the anchor even if its source is temporarily gone.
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
pub unsafe extern "C" fn orbit_display_cycle(
    state: *mut OrbitDisplay,
    available: u32,
    direction: c_int,
    now_us: i64,
) {
    let Some(state) = (unsafe { state.as_mut() }) else {
        return;
    };
    let step = direction.signum();
    if step == 0 {
        return;
    }
    let mut selected = state.intent(now_us);
    loop {
        selected = (selected + step).rem_euclid(CHOICES);
        if is_available(selected, available) {
            break;
        }
    }
    *state = if selected == AUTO {
        OrbitDisplay::AUTO_STATE
    } else {
        OrbitDisplay {
            selected,
            mode: MODE_MANUAL,
            deadline_us: now_us.saturating_add(MANUAL_US),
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

    #[test]
    fn cycle_wraps_and_skips_unavailable_choices_in_both_directions() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            for (step, expected) in [
                (1, CLOCK),
                (1, MEDIA),
                (1, AUTO),
                (-1, MEDIA),
                (-1, CLOCK),
                (-1, AUTO),
            ] {
                orbit_display_cycle(&mut state, CLOCK_MEDIA, step, 0);
                assert_eq!(orbit_display_effective(&state, CLOCK_MEDIA, 0), expected);
                assert_eq!(
                    state.mode,
                    if expected == AUTO {
                        MODE_AUTO
                    } else {
                        MODE_MANUAL
                    }
                );
            }
            orbit_display_cycle(&mut state, 0, -1, 0);
            assert_eq!(state.mode, MODE_AUTO);
        }
    }

    #[test]
    fn manual_renews_and_expires_at_the_deadline() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            orbit_display_cycle(&mut state, CLOCK_MEDIA, 1, 0);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, MANUAL_US - 1),
                CLOCK
            );
            orbit_display_cycle(&mut state, CLOCK_MEDIA, 1, MANUAL_US - 1);
            let deadline = 2 * MANUAL_US - 1;
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, deadline - 1),
                MEDIA
            );
            assert_eq!(orbit_display_effective(&state, CLOCK_MEDIA, deadline), AUTO);
            orbit_display_cycle(&mut state, CLOCK_MEDIA, 1, deadline);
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
            orbit_display_cycle(&mut state, CLOCK_MEDIA, -1, 0);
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
    fn pin_uses_an_available_automatic_choice_then_cycle_becomes_manual() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            orbit_display_pin(&mut state, CLOCK_MEDIA, TIMER, 0);
            assert_eq!(state.mode, MODE_AUTO);
            orbit_display_pin(&mut state, CLOCK_MEDIA, MEDIA, 0);
            assert_eq!(state.mode, MODE_PINNED);
            orbit_display_cycle(&mut state, 1 << CLOCK, -1, MANUAL_US);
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
    fn extreme_directions_times_and_invalid_inputs_are_safe() {
        let mut state = OrbitDisplay::AUTO_STATE;
        unsafe {
            orbit_display_cycle(&mut state, CLOCK_MEDIA, c_int::MIN, i64::MIN);
            assert_eq!(
                orbit_display_effective(&state, CLOCK_MEDIA, i64::MIN),
                MEDIA
            );
            orbit_display_cycle(&mut state, CLOCK_MEDIA, 0, i64::MIN + 1);
            assert_eq!(state.deadline_us, i64::MIN + MANUAL_US);
            orbit_display_cycle(&mut state, CLOCK_MEDIA, c_int::MAX, i64::MAX - 1);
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
