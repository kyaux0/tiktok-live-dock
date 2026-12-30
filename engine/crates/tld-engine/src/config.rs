//! Persistent, validated configuration and secrets.
//!
//! Configuration lives in `<data-dir>/config.json`. The optional Euler Stream
//! API key lives in a separate `<data-dir>/secrets.json` file so it is never
//! included in snapshots, logs or config broadcasts. TikTok passwords or
//! session cookies are never requested or stored.

use crate::stats::DEFAULT_COIN_USD_VALUE;
use crate::util::{atomic_write, normalize_username};
use serde::{Deserialize, Serialize};
use std::path::Path;

pub const CONFIG_FILE: &str = "config.json";
pub const SECRETS_FILE: &str = "secrets.json";
pub const CONFIG_SCHEMA: u32 = 1;
pub const DEFAULT_MANIFEST_BASE_URL: &str = "https://github.com/kyaux0/tiktok-live-dock";
pub const ALLOWED_SOUNDS: &[&str] = &["chime", "pop", "coin", "custom", "none"];

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct SoundCue {
    pub enabled: bool,
    /// 0.0..=1.0
    pub volume: f32,
    /// One of `chime`, `pop`, `coin`, `custom`, `none`.
    pub sound: String,
    /// Absolute path to a `.wav` file, only used when `sound == "custom"`.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub custom_path: Option<String>,
}

impl Default for SoundCue {
    fn default() -> Self {
        Self {
            enabled: false,
            volume: 0.8,
            sound: "chime".into(),
            custom_path: None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct SoundConfig {
    /// Master switch. Sound alerts are disabled by default (legacy behavior).
    pub global_enabled: bool,
    pub join_alerts_enabled: bool,
    pub follow: SoundCue,
    pub gift: SoundCue,
    pub like_milestone: SoundCue,
    pub like_milestone_value: u64,
}

impl Default for SoundConfig {
    fn default() -> Self {
        Self {
            global_enabled: false,
            join_alerts_enabled: true,
            follow: SoundCue {
                sound: "chime".into(),
                ..SoundCue::default()
            },
            gift: SoundCue {
                sound: "coin".into(),
                ..SoundCue::default()
            },
            like_milestone: SoundCue {
                sound: "pop".into(),
                ..SoundCue::default()
            },
            like_milestone_value: 500,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct AlertConfig {
    pub show_comments: bool,
    pub show_gifts: bool,
    pub show_follows: bool,
    pub show_joins: bool,
    pub show_shares: bool,
    pub show_fan_club: bool,
    pub show_like_milestones: bool,
    /// Join alerts disappear automatically after this many seconds (legacy: 5).
    pub join_alert_seconds: u32,
}

impl Default for AlertConfig {
    fn default() -> Self {
        Self {
            show_comments: true,
            show_gifts: true,
            show_follows: true,
            show_joins: true,
            show_shares: true,
            show_fan_club: true,
            show_like_milestones: true,
            join_alert_seconds: 5,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct RetentionConfig {
    pub event_retention_days: u32,
    pub max_stored_events: u32,
    pub session_retention_days: u32,
}

impl Default for RetentionConfig {
    fn default() -> Self {
        Self {
            event_retention_days: 30,
            max_stored_events: 50_000,
            session_retention_days: 180,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct UpdateConfig {
    pub auto_check: bool,
    pub notify: bool,
    /// `stable` or `beta`.
    pub channel: String,
    /// GitHub repository URL (or localhost base URL for testing). Manifests are
    /// fetched from `<base>/releases/download/update-channel/<channel>.json`.
    pub manifest_base_url: String,
}

impl Default for UpdateConfig {
    fn default() -> Self {
        Self {
            auto_check: true,
            notify: true,
            channel: "stable".into(),
            manifest_base_url: DEFAULT_MANIFEST_BASE_URL.into(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Config {
    pub schema: u32,
    /// TikTok unique id to monitor. Never a password or session cookie.
    pub username: String,
    /// `live` (tiktok-live-connector bridge) or `simulator` (clearly labelled test events).
    pub connector_mode: String,
    pub auto_reconnect: bool,
    pub coin_usd_value: f64,
    pub sound: SoundConfig,
    pub alerts: AlertConfig,
    pub retention: RetentionConfig,
    pub updates: UpdateConfig,
    /// `error`, `warn`, `info`, `debug`, `trace`.
    pub log_level: String,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            schema: CONFIG_SCHEMA,
            username: String::new(),
            connector_mode: "live".into(),
            auto_reconnect: true,
            coin_usd_value: DEFAULT_COIN_USD_VALUE,
            sound: SoundConfig::default(),
            alerts: AlertConfig::default(),
            retention: RetentionConfig::default(),
            updates: UpdateConfig::default(),
            log_level: "info".into(),
        }
    }
}

pub fn sanitize_cue(cue: &mut SoundCue) {
    cue.volume = if cue.volume.is_finite() {
        cue.volume.clamp(0.0, 1.0)
    } else {
        0.8
    };
    if !ALLOWED_SOUNDS.contains(&cue.sound.as_str()) {
        cue.sound = "chime".into();
    }
    cue.custom_path = match cue.custom_path.take() {
        Some(p) => {
            let trimmed = p.trim().to_string();
            let lower = trimmed.to_ascii_lowercase();
            if trimmed.len() <= 260
                && trimmed.len() >= 4
                && lower.ends_with(".wav")
                && !trimmed.contains('\0')
            {
                Some(trimmed)
            } else {
                None
            }
        }
        None => None,
    };
    if cue.sound == "custom" && cue.custom_path.is_none() {
        cue.sound = "chime".into();
    }
}

fn valid_manifest_base(url: &str) -> bool {
    let lower = url.trim().to_ascii_lowercase();
    (lower.starts_with("https://") && url.trim().len() <= 300)
        || (lower.starts_with("http://127.0.0.1") && url.trim().len() <= 300)
        || (lower.starts_with("http://localhost") && url.trim().len() <= 300)
}

impl Config {
    /// Validate and clamp every field. Returns the normalized config; the
    /// caller can compare with the input to detect corrections.
    pub fn normalized(mut self) -> Result<Config, String> {
        self.schema = CONFIG_SCHEMA;
        self.username = normalize_username(&self.username, true)?;
        if self.connector_mode != "live" && self.connector_mode != "simulator" {
            self.connector_mode = "live".into();
        }
        if !self.coin_usd_value.is_finite() {
            self.coin_usd_value = DEFAULT_COIN_USD_VALUE;
        }
        self.coin_usd_value = self.coin_usd_value.clamp(0.0, 1.0);

        let milestone = self.sound.like_milestone_value.clamp(10, 1_000_000);
        self.sound.like_milestone_value = milestone;
        sanitize_cue(&mut self.sound.follow);
        sanitize_cue(&mut self.sound.gift);
        sanitize_cue(&mut self.sound.like_milestone);

        self.alerts.join_alert_seconds = self.alerts.join_alert_seconds.clamp(1, 60);

        self.retention.event_retention_days = self.retention.event_retention_days.clamp(1, 365);
        self.retention.max_stored_events = self.retention.max_stored_events.clamp(100, 1_000_000);
        self.retention.session_retention_days =
            self.retention.session_retention_days.clamp(1, 3650);

        if self.updates.channel != "stable" && self.updates.channel != "beta" {
            self.updates.channel = "stable".into();
        }
        self.updates.manifest_base_url = self
            .updates
            .manifest_base_url
            .trim()
            .trim_end_matches('/')
            .to_string();
        if !valid_manifest_base(&self.updates.manifest_base_url) {
            self.updates.manifest_base_url = DEFAULT_MANIFEST_BASE_URL.into();
        }

        self.log_level = match self.log_level.to_ascii_lowercase().as_str() {
            "error" => "error",
            "warn" => "warn",
            "debug" => "debug",
            "trace" => "trace",
            _ => "info",
        }
        .into();
        Ok(self)
    }

    pub fn manifest_url(&self) -> String {
        format!(
            "{}/releases/download/update-channel/{}.json",
            self.updates.manifest_base_url.trim_end_matches('/'),
            self.updates.channel
        )
    }
}

#[derive(Debug, Clone, Default, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase", default)]
pub struct Secrets {
    /// Optional Euler Stream API key used by tiktok-live-connector for signing.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub euler_api_key: Option<String>,
}

impl Secrets {
    pub fn normalized(mut self) -> Self {
        self.euler_api_key = self
            .euler_api_key
            .take()
            .map(|k| k.trim().to_string())
            .filter(|k| !k.is_empty() && k.len() <= 512 && !k.chars().any(|c| c.is_control()));
        self
    }
}

/// Load configuration from disk. A corrupt file is preserved as
/// `config.broken.json` and defaults are returned, so a bad edit never
/// prevents OBS from starting.
pub fn load_config(dir: &Path) -> (Config, Option<String>) {
    let path = dir.join(CONFIG_FILE);
    match std::fs::read_to_string(&path) {
        Ok(raw) => match serde_json::from_str::<Config>(&raw) {
            Ok(cfg) => match cfg.normalized() {
                Ok(cfg) => (cfg, None),
                Err(e) => (
                    Config::default(),
                    Some(format!("invalid configuration: {e}")),
                ),
            },
            Err(e) => {
                let backup = dir.join("config.broken.json");
                let _ = std::fs::rename(&path, &backup);
                (
                    Config::default(),
                    Some(format!(
                        "configuration was unreadable ({e}); moved to config.broken.json"
                    )),
                )
            }
        },
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => (Config::default(), None),
        Err(e) => (
            Config::default(),
            Some(format!("could not read configuration: {e}")),
        ),
    }
}

pub fn save_config(dir: &Path, config: &Config) -> Result<(), String> {
    let json = serde_json::to_vec_pretty(config).map_err(|e| e.to_string())?;
    atomic_write(&dir.join(CONFIG_FILE), &json)
        .map_err(|e| format!("could not save configuration: {e}"))
}

pub fn load_secrets(dir: &Path) -> Secrets {
    let path = dir.join(SECRETS_FILE);
    std::fs::read_to_string(path)
        .ok()
        .and_then(|raw| serde_json::from_str::<Secrets>(&raw).ok())
        .unwrap_or_default()
        .normalized()
}

pub fn save_secrets(dir: &Path, secrets: &Secrets) -> Result<(), String> {
    let secrets = secrets.clone().normalized();
    let json = serde_json::to_vec_pretty(&secrets).map_err(|e| e.to_string())?;
    atomic_write(&dir.join(SECRETS_FILE), &json).map_err(|e| format!("could not save secrets: {e}"))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_dir(tag: &str) -> std::path::PathBuf {
        let dir = std::env::temp_dir().join(format!("tld-cfg-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn defaults_are_sound_alerts_off_and_payout_estimate_marked() {
        let c = Config::default().normalized().unwrap();
        assert_eq!(c.connector_mode, "live");
        assert!(!c.sound.global_enabled);
        assert_eq!(c.sound.like_milestone_value, 500);
        assert_eq!(c.coin_usd_value, 0.005);
        assert!(c.updates.auto_check);
        assert_eq!(c.updates.channel, "stable");
    }

    #[test]
    fn normalization_clamps_and_sanitizes() {
        let mut c = Config::default();
        c.username = "  @Alice_123 ".into();
        c.connector_mode = "weird".into();
        c.coin_usd_value = 99.0;
        c.sound.global_enabled = true;
        c.sound.gift.volume = 5.0;
        c.sound.gift.sound = "evil".into();
        c.sound.follow.sound = "custom".into();
        c.sound.follow.custom_path = Some("C:\\Windows\\System32\\cmd.exe".into());
        c.alerts.join_alert_seconds = 0;
        c.retention.max_stored_events = 5;
        c.updates.channel = "nightly".into();
        c.updates.manifest_base_url = "http://evil.example".into();
        c.log_level = "verbose".into();
        let n = c.normalized().unwrap();
        assert_eq!(n.username, "alice_123");
        assert_eq!(n.connector_mode, "live");
        assert_eq!(n.coin_usd_value, 1.0);
        assert_eq!(n.sound.gift.volume, 1.0);
        assert_eq!(n.sound.gift.sound, "chime");
        assert_eq!(n.sound.follow.sound, "chime");
        assert!(n.sound.follow.custom_path.is_none());
        assert_eq!(n.alerts.join_alert_seconds, 1);
        assert_eq!(n.retention.max_stored_events, 100);
        assert_eq!(n.updates.channel, "stable");
        assert_eq!(n.updates.manifest_base_url, DEFAULT_MANIFEST_BASE_URL);
        assert_eq!(n.log_level, "info");
    }

    #[test]
    fn custom_wav_path_is_kept_only_for_custom_sound() {
        let mut c = Config::default();
        c.sound.follow.sound = "custom".into();
        c.sound.follow.custom_path = Some("C:\\sounds\\alert.wav".into());
        let n = c.normalized().unwrap();
        assert_eq!(n.sound.follow.sound, "custom");
        assert_eq!(
            n.sound.follow.custom_path.as_deref(),
            Some("C:\\sounds\\alert.wav")
        );
    }

    #[test]
    fn invalid_username_is_rejected() {
        let mut c = Config::default();
        c.username = "bad name!".into();
        assert!(c.normalized().is_err());
    }

    #[test]
    fn manifest_url_uses_rolling_channel_path() {
        let mut c = Config::default();
        c.updates.channel = "beta".into();
        assert_eq!(
            c.manifest_url(),
            "https://github.com/kyaux0/tiktok-live-dock/releases/download/update-channel/beta.json"
        );
        c.updates.manifest_base_url = "http://127.0.0.1:9999/".into();
        assert_eq!(
            c.manifest_url(),
            "http://127.0.0.1:9999/releases/download/update-channel/beta.json"
        );
    }

    #[test]
    fn config_roundtrip_and_corrupt_recovery() {
        let dir = temp_dir("roundtrip");
        let mut c = Config::default();
        c.username = "streamer".into();
        c.connector_mode = "simulator".into();
        save_config(&dir, &c).unwrap();
        let (loaded, warn) = load_config(&dir);
        assert!(warn.is_none());
        assert_eq!(loaded.username, "streamer");
        assert_eq!(loaded.connector_mode, "simulator");

        std::fs::write(dir.join(CONFIG_FILE), b"{ not json").unwrap();
        let (recovered, warn) = load_config(&dir);
        assert!(warn.is_some());
        assert_eq!(recovered, Config::default());
        assert!(dir.join("config.broken.json").exists());
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn missing_fields_use_defaults_for_forward_compatibility() {
        let dir = temp_dir("partial");
        std::fs::write(
            dir.join(CONFIG_FILE),
            br#"{"username":"abc","sound":{"globalEnabled":true}}"#,
        )
        .unwrap();
        let (c, warn) = load_config(&dir);
        assert!(warn.is_none());
        assert_eq!(c.username, "abc");
        assert!(c.sound.global_enabled);
        assert_eq!(c.sound.like_milestone_value, 500);
        assert_eq!(c.retention.event_retention_days, 30);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn secrets_roundtrip_and_sanitize() {
        let dir = temp_dir("secrets");
        let s = Secrets {
            euler_api_key: Some("  key-123  ".into()),
        }
        .normalized();
        assert_eq!(s.euler_api_key.as_deref(), Some("key-123"));
        save_secrets(&dir, &s).unwrap();
        assert_eq!(load_secrets(&dir), s);
        let bad = Secrets {
            euler_api_key: Some("bad\nkey".into()),
        }
        .normalized();
        assert!(bad.euler_api_key.is_none());
        let _ = std::fs::remove_dir_all(&dir);
    }
}
