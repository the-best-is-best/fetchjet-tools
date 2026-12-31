//! Shared wry-based adapter used by the per-OS crates (windows/, linux/,
//! macos/). Keeps the fail-closed policy wiring in one place; each OS crate
//! only supplies its platform identity and the test-only fixture harness.

pub mod fixture;
pub mod harness;
