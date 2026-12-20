//! Shared Phase 3 builder primitives (Rust tooling scaffold).
//!
//! Mirrors the Python MVP pieces that are safe to share across Rust binaries:
//! error taxonomy, truth-only NDJSON events, and SHA-256 fingerprint helpers.

pub mod errors;
pub mod events;
pub mod hash;
