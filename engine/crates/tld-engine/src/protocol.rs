//! Versioned IPC wire protocol shared by the engine and the OBS plugin.
//!
//! Transport: newline-delimited UTF-8 JSON frames over a per-user Windows
//! named pipe (Unix domain socket on Unix builds). Every frame is one JSON
//! object with a `type` tag and a maximum size of [`MAX_FRAME_BYTES`]. Unknown
//! message types must be ignored by receivers so additive changes stay
//! compatible within the same `protocol` major version.

use crate::config::Config;
use crate::connection::ConnectionStatus;
use crate::event::LiveEvent;
use crate::stats::StatsSnapshot;
use serde::{Deserialize, Serialize};
use serde_json::Value;

pub const PROTOCOL_VERSION: u32 = 1;
/// Maximum accepted frame size (bytes), including the trailing newline.
pub const MAX_FRAME_BYTES: usize = 256 * 1024;
pub const MAX_CLIENT_ID_LEN: usize = 64;

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum ClientMessage {
    Hello {
        protocol: u32,
        token: String,
        #[serde(default)]
        client: String,
        #[serde(default, rename = "clientVersion", alias = "client_version")]
        client_version: String,
        #[serde(default, rename = "obsVersion", alias = "obs_version")]
        obs_version: Option<String>,
    },
    Command {
        id: String,
        name: String,
        #[serde(default)]
        args: Value,
    },
    Ping {
        #[serde(default)]
        t: u64,
    },
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SessionSummary {
    pub id: i64,
    pub started_ms: u64,
    pub ended_ms: Option<u64>,
    pub username: String,
    pub mode: String,
    pub end_reason: Option<String>,
    pub peak_viewers: u64,
    pub viewers: u64,
    pub likes: u64,
    pub total_followers: Option<u64>,
    pub new_followers: u64,
    pub gifts: u64,
    pub coins: u64,
    pub events_processed: u64,
    pub real_events: u64,
    pub simulated_events: u64,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct EngineInfo {
    pub pid: u32,
    pub started_ms: u64,
    pub data_dir: String,
    pub pipe_name: String,
    pub obs_version: Option<String>,
    pub plugin_version: Option<String>,
    pub updater_available: bool,
    pub bridge_available: bool,
    pub node_path: Option<String>,
}

/// Update lifecycle as visible to the UI.
///
/// States: `idle`, `checking`, `up_to_date`, `available`, `downloading`,
/// `waiting_for_exit`, `ready_to_restart`, `installing`, `done`, `failed`.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct UpdateStatus {
    pub state: String,
    pub current_version: String,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub available_version: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub notes: Option<String>,
    #[serde(default)]
    pub mandatory: bool,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub published_at: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub size_bytes: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub progress: Option<f64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub error: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub mode: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub checked_at_ms: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub manifest_url: Option<String>,
}

impl UpdateStatus {
    pub fn idle(current_version: &str) -> Self {
        Self {
            state: "idle".into(),
            current_version: current_version.into(),
            available_version: None,
            notes: None,
            mandatory: false,
            published_at: None,
            size_bytes: None,
            progress: None,
            error: None,
            mode: None,
            checked_at_ms: None,
            manifest_url: None,
        }
    }
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Snapshot {
    pub engine_version: String,
    pub protocol: u32,
    pub session_id: String,
    pub config: Config,
    pub api_key_set: bool,
    pub stats: StatsSnapshot,
    pub connection: ConnectionStatus,
    pub recent_events: Vec<LiveEvent>,
    pub update: UpdateStatus,
    pub engine: EngineInfo,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(
    tag = "type",
    rename_all = "snake_case",
    rename_all_fields = "camelCase"
)]
pub enum ServerMessage {
    Welcome {
        protocol: u32,
        engine_version: String,
        session_id: String,
        server_time_ms: u64,
    },
    Snapshot {
        snapshot: Box<Snapshot>,
    },
    Stats {
        stats: StatsSnapshot,
        server_time_ms: u64,
    },
    Event {
        event: LiveEvent,
    },
    Connection {
        connection: ConnectionStatus,
    },
    Config {
        config: Config,
        api_key_set: bool,
    },
    Update {
        update: UpdateStatus,
    },
    Sessions {
        sessions: Vec<SessionSummary>,
    },
    CommandResult {
        id: String,
        ok: bool,
        #[serde(default, skip_serializing_if = "Option::is_none")]
        error: Option<String>,
    },
    Notice {
        level: String,
        message: String,
    },
    Resync {
        reason: String,
    },
    Pong {
        t: u64,
        server_time_ms: u64,
    },
    Error {
        code: String,
        message: String,
    },
}

/// Decode one client frame (without the trailing newline is fine too).
pub fn parse_client_frame(line: &[u8]) -> Result<ClientMessage, String> {
    let trimmed = line.strip_suffix(b"\n").unwrap_or(line);
    let trimmed = trimmed.strip_suffix(b"\r").unwrap_or(trimmed);
    if trimmed.len() > MAX_FRAME_BYTES {
        return Err("frame exceeds maximum size".into());
    }
    if trimmed.is_empty() {
        return Err("empty frame".into());
    }
    serde_json::from_slice::<ClientMessage>(trimmed).map_err(|e| format!("invalid frame: {e}"))
}

/// Serialize a message as one newline-terminated JSON frame.
pub fn encode_frame<T: Serialize>(message: &T) -> Result<Vec<u8>, String> {
    let mut bytes = serde_json::to_vec(message).map_err(|e| format!("encode failed: {e}"))?;
    if bytes.len() + 1 > MAX_FRAME_BYTES {
        return Err("outgoing frame exceeds maximum size".into());
    }
    bytes.push(b'\n');
    Ok(bytes)
}

/// Read one newline-terminated frame from an async source without ever
/// buffering more than `max` bytes. Returns `Ok(None)` on clean EOF.
pub async fn read_frame<R: tokio::io::AsyncBufRead + Unpin>(
    reader: &mut R,
    max: usize,
) -> std::io::Result<Option<Vec<u8>>> {
    use tokio::io::AsyncBufReadExt;
    let mut frame = Vec::with_capacity(512);
    loop {
        let available = reader.fill_buf().await?;
        if available.is_empty() {
            if frame.is_empty() {
                return Ok(None);
            }
            return Ok(Some(frame));
        }
        if let Some(pos) = available.iter().position(|&b| b == b'\n') {
            if frame.len() + pos + 1 > max {
                return Err(std::io::Error::new(
                    std::io::ErrorKind::InvalidData,
                    "frame exceeds maximum size",
                ));
            }
            frame.extend_from_slice(&available[..=pos]);
            reader.consume(pos + 1);
            return Ok(Some(frame));
        }
        let len = available.len();
        if frame.len() + len > max {
            return Err(std::io::Error::new(
                std::io::ErrorKind::InvalidData,
                "frame exceeds maximum size",
            ));
        }
        frame.extend_from_slice(available);
        reader.consume(len);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::connection::ConnectionStatus;

    #[test]
    fn hello_roundtrip() {
        let msg = ClientMessage::Hello {
            protocol: PROTOCOL_VERSION,
            token: "abc".into(),
            client: "obs-plugin".into(),
            client_version: "4.0.0".into(),
            obs_version: Some("32.2.2".into()),
        };
        let frame = encode_frame(&msg).unwrap();
        assert!(frame.ends_with(b"\n"));
        assert_eq!(parse_client_frame(&frame).unwrap(), msg);

        // Wire format: camelCase fields as spoken by the OBS plugin and docs.
        let value: Value = serde_json::from_slice(&frame).unwrap();
        assert_eq!(value["type"], "hello");
        assert_eq!(value["clientVersion"], "4.0.0");
        assert_eq!(value["obsVersion"], "32.2.2");
        // Legacy snake_case spelling stays accepted as an alias.
        let legacy = parse_client_frame(
            br#"{"type":"hello","protocol":1,"token":"abc","client":"obs-plugin","client_version":"4.0.0","obs_version":"32.2.2"}"#,
        )
        .unwrap();
        assert_eq!(legacy, msg);
    }

    #[test]
    fn command_without_args_parses() {
        let msg =
            parse_client_frame(br#"{"type":"command","id":"1","name":"disconnect"}"#).unwrap();
        assert_eq!(
            msg,
            ClientMessage::Command {
                id: "1".into(),
                name: "disconnect".into(),
                args: Value::Null
            }
        );
    }

    #[test]
    fn invalid_frames_are_rejected() {
        assert!(parse_client_frame(b"").is_err());
        assert!(parse_client_frame(b"not json").is_err());
        assert!(parse_client_frame(br#"{"type":"unknown"}"#).is_err());
        assert!(parse_client_frame(br#"{"type":"ping","t":"not-a-number"}"#).is_err());
    }

    #[test]
    fn oversized_frames_are_rejected() {
        let mut big = Vec::new();
        big.extend_from_slice(br#"{"type":"command","id":"1","name":"x","args":""#);
        big.extend(std::iter::repeat(b'a').take(MAX_FRAME_BYTES + 10));
        big.extend_from_slice(br#""}"#);
        assert!(parse_client_frame(&big).is_err());
    }

    #[test]
    fn server_messages_tag_correctly() {
        let msg = ServerMessage::Pong {
            t: 5,
            server_time_ms: 10,
        };
        let value = serde_json::to_value(&msg).unwrap();
        assert_eq!(value["type"], "pong");
        let notice = ServerMessage::Notice {
            level: "info".into(),
            message: "hi".into(),
        };
        assert_eq!(serde_json::to_value(&notice).unwrap()["type"], "notice");
        let cfg = ServerMessage::Config {
            config: Config::default(),
            api_key_set: false,
        };
        let cfg_value = serde_json::to_value(&cfg).unwrap();
        assert_eq!(cfg_value["type"], "config");
        assert_eq!(cfg_value["apiKeySet"], false);
        let welcome = ServerMessage::Welcome {
            protocol: 1,
            engine_version: "4.0.0".into(),
            session_id: "s1".into(),
            server_time_ms: 5,
        };
        let welcome_value = serde_json::to_value(&welcome).unwrap();
        assert_eq!(welcome_value["type"], "welcome");
        assert_eq!(welcome_value["engineVersion"], "4.0.0");
        assert_eq!(welcome_value["sessionId"], "s1");
        assert_eq!(welcome_value["serverTimeMs"], 5);
        let pong = serde_json::to_value(ServerMessage::Pong {
            t: 1,
            server_time_ms: 2,
        })
        .unwrap();
        assert_eq!(pong["serverTimeMs"], 2);
        let conn = ServerMessage::Connection {
            connection: ConnectionStatus::idle("live", "a"),
        };
        let v = serde_json::to_value(&conn).unwrap();
        assert_eq!(v["type"], "connection");
        assert_eq!(v["connection"]["state"], "disconnected");
    }

    #[tokio::test]
    async fn read_frame_enforces_limit_and_handles_partial_lines() {
        let data = b"{\"a\":1}\n{\"b\":2}\n".to_vec();
        let mut reader = tokio::io::BufReader::new(&data[..]);
        let first = read_frame(&mut reader, 1024).await.unwrap().unwrap();
        assert_eq!(first, b"{\"a\":1}\n");
        let second = read_frame(&mut reader, 1024).await.unwrap().unwrap();
        assert_eq!(second, b"{\"b\":2}\n");
        assert!(read_frame(&mut reader, 1024).await.unwrap().is_none());

        let long = b"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n".to_vec();
        let mut reader = tokio::io::BufReader::new(&long[..]);
        assert!(read_frame(&mut reader, 16).await.is_err());
    }
}
