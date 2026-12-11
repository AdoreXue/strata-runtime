//! Panic firewall and internal Result plumbing for the FFI edge (ADR-0002).
//!
//! Every `extern "C"` / `extern "system"` entry that Rust owns must survive a
//! panic: unwinding across a C ABI boundary is undefined behaviour, and under
//! `panic = "abort"` it killed the process outright. So each entry runs its body
//! through [`catch`], which turns a panic into [`Outcome::Panic`] and lets the
//! caller return E_PANIC instead of dying.
//!
//! This module is deliberately free of any `ffi` reference so it can be compiled
//! and tested on a desktop host with `rustc --test` alone (see the CI step); the
//! real FFI symbols are only reachable on Android.

/// Status codes handed back across the C ABI. Mirrors the C enum in
/// `include/strata/strata.h`; OK is 0, the core's own errors are -1..-12.
pub type Status = i32;

/// Success.
pub const OK: Status = 0;

/// Returned when a Rust panic was caught at the boundary. Deliberately outside
/// the core's -1..-12 range so it cannot be mistaken for a core error.
pub const E_PANIC: Status = -999;

/// Internal result type: core logic returns this and only the FFI edge maps it
/// back to a bare [`Status`].
pub type Result<T> = core::result::Result<T, Status>;

/// Converts a raw C status into [`Result`]. Any non-zero code becomes `Err`.
#[inline]
pub fn check(status: Status) -> Result<()> {
    if status == OK {
        Ok(())
    } else {
        Err(status)
    }
}

/// What a guarded FFI body produced.
pub enum Outcome<T> {
    /// The body finished and returned a value.
    Ok(T),
    /// The body returned a core error status.
    Err(Status),
    /// The body panicked; the panic was contained.
    Panic,
}

/// Maps a caught body onto the status an FFI entry returns: the core status
/// when there is one, and `E_PANIC` when the body panicked.
pub fn to_status(outcome: Outcome<Status>) -> Status {
    match outcome {
        Outcome::Ok(status) | Outcome::Err(status) => status,
        Outcome::Panic => E_PANIC,
    }
}

/// Runs `body` behind the panic firewall.
///
/// A body that returns [`Err`] yields [`Outcome::Err`]; a panic yields
/// [`Outcome::Panic`] and the process keeps running.
pub fn catch<T, F>(body: F) -> Outcome<T>
where
    F: FnOnce() -> Result<T> + std::panic::UnwindSafe,
{
    // Fully qualified on purpose: `Result` above is the crate-local alias.
    match std::panic::catch_unwind(body) {
        core::result::Result::Ok(core::result::Result::Ok(value)) => Outcome::Ok(value),
        core::result::Result::Ok(core::result::Result::Err(status)) => Outcome::Err(status),
        core::result::Result::Err(_) => Outcome::Panic,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ok_passes_the_value_through() {
        match catch(|| -> Result<Status> { Ok(7) }) {
            Outcome::Ok(7) => {}
            _ => panic!("expected Ok(7)"),
        }
    }

    #[test]
    fn core_error_is_preserved_not_replaced() {
        match catch(|| -> Result<Status> { Err(-11) }) {
            Outcome::Err(-11) => {}
            _ => panic!("expected Err(-11)"),
        }
    }

    #[test]
    fn panic_is_contained_as_outcome_panic() {
        let outcome = catch(|| -> Result<Status> { panic!("boom in test") });
        assert!(
            matches!(outcome, Outcome::Panic),
            "a panicking body must be reported as Outcome::Panic"
        );
    }

    #[test]
    fn a_panic_becomes_the_e_panic_status() {
        // The number an FFI entry actually hands back to C, not just the enum.
        let status = to_status(catch(|| -> Result<Status> { panic!("boom") }));
        assert_eq!(status, E_PANIC);
        assert_eq!(status, -999);
    }

    #[test]
    fn to_status_keeps_core_codes_and_success() {
        assert_eq!(to_status(catch(|| -> Result<Status> { Ok(0) })), OK);
        assert_eq!(to_status(catch(|| -> Result<Status> { Err(-11) })), -11);
    }

    #[test]
    fn process_survives_after_a_contained_panic() {
        let _ = catch(|| -> Result<Status> { panic!("first") });
        // Reaching this line is the assertion: the abort never happened.
        let ok = catch(|| -> Result<Status> { Ok(OK) });
        assert!(matches!(ok, Outcome::Ok(0)));
    }

    #[test]
    fn check_maps_zero_to_ok_and_negatives_to_err() {
        assert!(check(OK).is_ok());
        assert_eq!(check(-2).unwrap_err(), -2);
    }
}
