//! Small shared helpers: time, hashing, token generation, safe file writes,
//! and the per-user IPC pipe name / data directory conventions.

use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

pub const APP_NAME: &str = "TikTokLIVEDock";
pub const ENGINE_VERSION: &str = env!("CARGO_PKG_VERSION");
pub const PIPE_PREFIX: &str = "tiktok-live-dock-v4";

pub fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

/// FNV-1a 32-bit. Used for the per-user pipe name so that the engine and the
/// OBS plugin derive the same name without sharing state.
pub fn fnv1a32(input: &[u8]) -> u32 {
    let mut hash: u32 = 0x811c_9dc5;
    for &b in input {
        hash ^= b as u32;
        hash = hash.wrapping_mul(0x0100_0193);
    }
    hash
}

/// Deterministic pipe name for the current user. Mirrored in the C++ plugin.
pub fn default_pipe_name() -> String {
    if let Ok(name) = std::env::var("TLD_PIPE_NAME") {
        let trimmed = name.trim();
        if !trimmed.is_empty() && trimmed.len() <= 100 {
            return trimmed.to_string();
        }
    }
    let user = std::env::var("USERNAME")
        .or_else(|_| std::env::var("USER"))
        .unwrap_or_else(|_| "user".into())
        .to_lowercase();
    format!("{PIPE_PREFIX}-{:08x}", fnv1a32(user.as_bytes()))
}

pub fn default_data_dir() -> PathBuf {
    if let Ok(dir) = std::env::var("TLD_DATA_DIR") {
        if !dir.trim().is_empty() {
            return PathBuf::from(dir);
        }
    }
    #[cfg(windows)]
    {
        if let Ok(local) = std::env::var("LOCALAPPDATA") {
            if !local.trim().is_empty() {
                return PathBuf::from(local).join(APP_NAME);
            }
        }
    }
    if let Ok(home) = std::env::var("HOME") {
        if !home.trim().is_empty() {
            return PathBuf::from(home).join(".tiktok-live-dock");
        }
    }
    std::env::temp_dir().join(APP_NAME.to_lowercase())
}

pub fn random_hex(bytes: usize) -> String {
    let mut buf = vec![0u8; bytes];
    if getrandom::getrandom(&mut buf).is_err() {
        // Extremely unlikely fallback; still avoids a predictable constant.
        let seed = now_ms() ^ (std::process::id() as u64) << 32;
        for (i, b) in buf.iter_mut().enumerate() {
            *b = ((seed.rotate_left((i % 63) as u32) >> ((i * 7) % 56)) & 0xff) as u8;
        }
    }
    hex::encode(buf)
}

/// Write a file atomically: write a sibling temp file, then rename over the
/// destination. Used for config, IPC descriptor, status files and secrets.
pub fn atomic_write(path: &Path, data: &[u8]) -> std::io::Result<()> {
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            std::fs::create_dir_all(parent)?;
        }
    }
    let tmp = path.with_extension(format!(
        "{}.tmp-{}",
        path.extension().and_then(|e| e.to_str()).unwrap_or("file"),
        std::process::id()
    ));
    std::fs::write(&tmp, data)?;
    match std::fs::rename(&tmp, path) {
        Ok(()) => Ok(()),
        Err(first_err) => {
            // Windows can refuse a rename if the destination is briefly open.
            let _ = std::fs::remove_file(path);
            std::fs::rename(&tmp, path).map_err(|_| {
                let _ = std::fs::remove_file(&tmp);
                first_err
            })
        }
    }
}

/// Constant-time byte comparison for tokens.
pub fn constant_time_eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff = 0u8;
    for (x, y) in a.iter().zip(b.iter()) {
        diff |= x ^ y;
    }
    diff == 0
}

/// Truncate a string to at most `max` characters, appending an ellipsis marker
/// when content was removed.
pub fn truncate_chars(s: &str, max: usize) -> String {
    if s.chars().count() <= max {
        return s.to_string();
    }
    let mut out: String = s.chars().take(max.saturating_sub(1)).collect();
    out.push('…');
    out
}

/// Validate and normalize a TikTok unique id (username). Empty is allowed
/// only when `allow_empty` is true.
pub fn normalize_username(raw: &str, allow_empty: bool) -> Result<String, String> {
    let trimmed = raw.trim().trim_start_matches('@').to_lowercase();
    if trimmed.is_empty() {
        return if allow_empty {
            Ok(String::new())
        } else {
            Err("TikTok username is required".into())
        };
    }
    if trimmed.len() > 24 || trimmed.len() < 2 {
        return Err("TikTok username must be between 2 and 24 characters".into());
    }
    if !trimmed
        .chars()
        .all(|c| c.is_ascii_alphanumeric() || c == '_' || c == '.')
    {
        return Err("TikTok username may only contain letters, digits, '_' and '.'".into());
    }
    Ok(trimmed)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fnv_matches_known_vectors() {
        assert_eq!(fnv1a32(b""), 0x811c9dc5);
        assert_eq!(fnv1a32(b"a"), 0xe40c292c);
        assert_eq!(fnv1a32(b"foobar"), 0xbf9cf968);
    }

    #[test]
    fn username_normalization() {
        assert_eq!(
            normalize_username("  @Some_User.Name ", false).unwrap(),
            "some_user.name"
        );
        assert!(normalize_username("", false).is_err());
        assert_eq!(normalize_username("", true).unwrap(), "");
        assert!(normalize_username("a", false).is_err());
        assert!(normalize_username("bad name", false).is_err());
        assert!(normalize_username("bad/name", false).is_err());
        assert!(normalize_username(&"a".repeat(25), false).is_err());
    }

    #[test]
    fn constant_time_compare() {
        assert!(constant_time_eq(b"abc", b"abc"));
        assert!(!constant_time_eq(b"abc", b"abd"));
        assert!(!constant_time_eq(b"abc", b"ab"));
    }

    #[test]
    fn truncation_is_char_safe() {
        assert_eq!(truncate_chars("héllo", 10), "héllo");
        assert_eq!(truncate_chars("héllo world", 6), "héllo…");
    }

    #[test]
    fn atomic_write_replaces_existing() {
        let dir = std::env::temp_dir().join(format!("tld-util-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let file = dir.join("a.json");
        atomic_write(&file, b"one").unwrap();
        atomic_write(&file, b"two").unwrap();
        assert_eq!(std::fs::read(&file).unwrap(), b"two");
        let _ = std::fs::remove_dir_all(&dir);
    }
}
