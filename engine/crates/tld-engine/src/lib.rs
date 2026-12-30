//! TikTok LIVE Dock v4 engine library.
//!
//! The binary target (`src/main.rs`) is a thin wrapper around this crate.
//! Modules are public so integration tests can exercise the wire protocol,
//! normalization, statistics, persistence, backoff and updater primitives.

pub mod config;
pub mod connection;
pub mod connector;
pub mod db;
pub mod engine;
pub mod event;
pub mod ipc;
pub mod protocol;
pub mod stats;
pub mod util;
