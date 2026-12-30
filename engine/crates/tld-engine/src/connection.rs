//! Connection lifecycle primitives: state model, error classification and
//! bounded exponential backoff with jitter. Kept free of I/O so the rules are
//! unit-tested in isolation from the network.

use serde::{Deserialize, Serialize};
use std::time::{SystemTime, UNIX_EPOCH};

pub const BASE_BACKOFF_MS: u64 = 2_000;
pub const MAX_BACKOFF_MS: u64 = 60_000;
pub const RATE_LIMIT_BASE_BACKOFF_MS: u64 = 30_000;
pub const RATE_LIMIT_MAX_BACKOFF_MS: u64 = 300_000;
pub const JITTER_PERCENT: u64 = 20;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ConnectionState {
    Disconnected,
    Connecting,
    Connected,
    Reconnecting,
    Ended,
    Error,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum ErrorClass {
    /// Missing/invalid Euler Stream API key or other configuration problem.
    Auth,
    /// TikTok or the signing provider is rate limiting us.
    RateLimited,
    /// The streamer is not currently LIVE.
    Offline,
    /// The username could not be resolved.
    UserNotFound,
    /// DNS, socket, timeout, HTTP 5xx: transient.
    Network,
    /// Protocol / decode failure, likely needs a software update.
    Protocol,
    /// Unsupported runtime (e.g. connector not installed).
    Configuration,
    Unknown,
}

impl ErrorClass {
    pub fn as_str(&self) -> &'static str {
        match self {
            ErrorClass::Auth => "auth",
            ErrorClass::RateLimited => "rate_limited",
            ErrorClass::Offline => "offline",
            ErrorClass::UserNotFound => "user_not_found",
            ErrorClass::Network => "network",
            ErrorClass::Protocol => "protocol",
            ErrorClass::Configuration => "configuration",
            ErrorClass::Unknown => "unknown",
        }
    }

    /// Whether an automatic reconnect should be attempted.
    pub fn retryable(&self) -> bool {
        matches!(
            self,
            ErrorClass::Network | ErrorClass::RateLimited | ErrorClass::Unknown
        )
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ConnectionStatus {
    pub state: ConnectionState,
    pub mode: String,
    pub username: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub detail: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub error_class: Option<ErrorClass>,
    #[serde(default)]
    pub retryable: bool,
    #[serde(default)]
    pub attempt: u32,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub next_retry_ms: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub connected_since_ms: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub room_id: Option<String>,
}

impl ConnectionStatus {
    pub fn idle(mode: &str, username: &str) -> Self {
        Self {
            state: ConnectionState::Disconnected,
            mode: mode.to_string(),
            username: username.to_string(),
            detail: None,
            error_class: None,
            retryable: false,
            attempt: 0,
            next_retry_ms: None,
            connected_since_ms: None,
            room_id: None,
        }
    }

    pub fn is_active(&self) -> bool {
        matches!(
            self.state,
            ConnectionState::Connecting
                | ConnectionState::Connected
                | ConnectionState::Reconnecting
        )
    }
}

/// Classify an error reported by the connector bridge or the process layer.
/// Conservative: unknown errors are retried with capped backoff, except when
/// the message clearly indicates a configuration or protocol problem.
pub fn classify_error(message: &str, code: Option<&str>) -> ErrorClass {
    let haystack = format!("{} {}", code.unwrap_or(""), message.to_ascii_lowercase());
    let has = |needles: &[&str]| needles.iter().any(|n| haystack.contains(n));

    if has(&[
        "connector_unavailable",
        "node_not_found",
        "bridge_missing",
        "enoent",
        "spawn_failed",
    ]) {
        return ErrorClass::Configuration;
    }
    if has(&[
        "useroffline",
        "user_offline",
        "not live",
        "is not currently live",
        "user is offline",
        "offline",
    ]) {
        return ErrorClass::Offline;
    }
    if has(&[
        "invaliduniqueid",
        "user_not_found",
        "user not found",
        "unknown user",
        "invalid username",
    ]) {
        return ErrorClass::UserNotFound;
    }
    if has(&[
        "rate limit",
        "rate_limit",
        "ratelimited",
        "too many requests",
        "429",
        "retry later",
    ]) {
        return ErrorClass::RateLimited;
    }
    if has(&[
        "api key",
        "api_key",
        "sign_api_key",
        "business plan",
        "premium feature",
        "premium_feature",
        "sign error",
        "sign_not_200",
        "unauthorized",
        "forbidden",
        "401",
        "403",
        "quota",
        "missing token",
    ]) {
        return ErrorClass::Auth;
    }
    if has(&[
        "schemadecode",
        "schema decode",
        "unsupported message",
        "protocol",
        "invalid schema",
        "decodedata",
        "proto",
    ]) {
        return ErrorClass::Protocol;
    }
    if has(&[
        "timeout",
        "timed out",
        "econn",
        "enotfound",
        "eai_again",
        "etimedout",
        "econnreset",
        "socket",
        "network",
        "fetch failed",
        "connect error",
        "connecterror",
        "connecttimeout",
        "dns",
        "502",
        "503",
        "504",
        "temporarily unavailable",
    ]) {
        return ErrorClass::Network;
    }
    ErrorClass::Unknown
}

fn jitter_unit(seed: u64) -> u64 {
    // xorshift64*: deterministic, fast, good enough for 0..100 percent.
    let mut x = seed | 1;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    let v = x.wrapping_mul(0x2545_F491_4F6C_DD1D);
    (v >> 32) % 101
}

/// Exponential backoff: base * 2^(attempt-1), capped, plus 0..20% jitter to
/// avoid synchronized retry storms. `attempt` is 1-based.
pub fn backoff_delay_ms(attempt: u32, class: ErrorClass, seed: u64) -> u64 {
    let (base, max) = match class {
        ErrorClass::RateLimited => (RATE_LIMIT_BASE_BACKOFF_MS, RATE_LIMIT_MAX_BACKOFF_MS),
        _ => (BASE_BACKOFF_MS, MAX_BACKOFF_MS),
    };
    let exp = attempt.saturating_sub(1).min(16);
    let raw = base.saturating_mul(1u64 << exp).min(max);
    let jitter = raw.saturating_mul(JITTER_PERCENT) / 100;
    raw + (jitter * jitter_unit(seed) / 100)
}

pub fn backoff_delay_now(attempt: u32, class: ErrorClass) -> u64 {
    let seed = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_nanos() as u64)
        .unwrap_or(0x9e37_79b9_7f4a_7c15);
    backoff_delay_ms(attempt, class, seed)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn classification_covers_known_failures() {
        assert_eq!(
            classify_error("UserOfflineError: user is not live", None),
            ErrorClass::Offline
        );
        assert_eq!(
            classify_error("InvalidUniqueIdError: bad user", None),
            ErrorClass::UserNotFound
        );
        assert_eq!(
            classify_error(
                "Euler Stream responded with HTTP 401: requires a Business plan (API key)",
                None
            ),
            ErrorClass::Auth
        );
        assert_eq!(
            classify_error("SignatureRateLimitError: rate limited, retry later", None),
            ErrorClass::RateLimited
        );
        assert_eq!(
            classify_error("request timed out", None),
            ErrorClass::Network
        );
        assert_eq!(
            classify_error("SchemaDecodeError while parsing frame", None),
            ErrorClass::Protocol
        );
        assert_eq!(
            classify_error("connector runtime missing", Some("connector_unavailable")),
            ErrorClass::Configuration
        );
        assert_eq!(
            classify_error("something odd happened", None),
            ErrorClass::Unknown
        );
    }

    #[test]
    fn retryable_classes() {
        assert!(ErrorClass::Network.retryable());
        assert!(ErrorClass::RateLimited.retryable());
        assert!(ErrorClass::Unknown.retryable());
        assert!(!ErrorClass::Auth.retryable());
        assert!(!ErrorClass::Offline.retryable());
        assert!(!ErrorClass::UserNotFound.retryable());
        assert!(!ErrorClass::Protocol.retryable());
        assert!(!ErrorClass::Configuration.retryable());
    }

    #[test]
    fn backoff_grows_and_caps() {
        let mut prev = 0;
        for attempt in 1..=8 {
            let d = backoff_delay_ms(attempt, ErrorClass::Network, 12345);
            assert!(d >= BASE_BACKOFF_MS);
            assert!(d <= MAX_BACKOFF_MS + MAX_BACKOFF_MS * JITTER_PERCENT / 100);
            if attempt <= 5 {
                assert!(d >= prev, "attempt {attempt}: {d} < {prev}");
                prev = d;
            }
        }
        assert!(backoff_delay_ms(50, ErrorClass::Network, 1) <= MAX_BACKOFF_MS * 120 / 100);
    }

    #[test]
    fn rate_limited_backoff_is_longer() {
        let normal = backoff_delay_ms(1, ErrorClass::Network, 42);
        let limited = backoff_delay_ms(1, ErrorClass::RateLimited, 42);
        assert!(limited >= RATE_LIMIT_BASE_BACKOFF_MS);
        assert!(limited > normal);
        assert!(
            backoff_delay_ms(20, ErrorClass::RateLimited, 7)
                <= RATE_LIMIT_MAX_BACKOFF_MS * 120 / 100
        );
    }

    #[test]
    fn jitter_stays_in_bounds_and_varies() {
        let vals: Vec<u64> = (1..=20)
            .map(|s| backoff_delay_ms(3, ErrorClass::Network, s * 7919))
            .collect();
        for v in &vals {
            assert!(*v >= 8000 && *v <= 8000 + 1600);
        }
        assert!(vals.iter().min() != vals.iter().max());
    }

    #[test]
    fn connection_status_activity() {
        assert!(!ConnectionStatus::idle("live", "").is_active());
        let mut s = ConnectionStatus::idle("live", "x");
        s.state = ConnectionState::Reconnecting;
        assert!(s.is_active());
    }
}
