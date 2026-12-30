//! Out-of-process connector supervision and the built-in simulator.
//!
//! Real TikTok connectivity runs in a separate Node.js process
//! (`engine/connector-bridge/bridge.mjs`). Keeping it out of process means a
//! connector crash, an npm dependency update or a Node/V8 memory spike can
//! never take down OBS or the engine. The simulator produces events with
//! `source = simulated` and is only used when `connectorMode == "simulator"`,
//! for demos and tests.

use crate::util::now_ms;
use serde::Serialize;
use serde_json::{json, Value};
use std::path::{Path, PathBuf};
use tokio::io::{AsyncBufReadExt, AsyncWriteExt, BufReader};
use tokio::process::{Child, Command};
use tokio::sync::{mpsc, oneshot};

pub const MAX_BRIDGE_LINE_BYTES: usize = 1024 * 1024;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ConnectorTag {
    pub generation: u32,
    pub connector_id: u32,
}

#[derive(Debug, Clone)]
pub enum ConnectorMessage {
    Status {
        state: String,
        room_id: Option<String>,
        detail: Option<String>,
    },
    Event(Value),
    Error {
        message: String,
        code: Option<String>,
        class: Option<String>,
        retryable: Option<bool>,
    },
    Exited {
        code: Option<i32>,
        stderr_tail: String,
    },
}

#[derive(Debug, Clone)]
pub struct ConnectorNotice {
    pub tag: ConnectorTag,
    pub message: ConnectorMessage,
}

#[derive(Debug, Clone, Serialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum BridgeCommand {
    Connect {
        username: String,
        #[serde(rename = "apiKey", skip_serializing_if = "Option::is_none")]
        api_key: Option<String>,
    },
    Disconnect,
    Shutdown,
}

pub struct BridgeHandle {
    cmd_tx: mpsc::Sender<BridgeCommand>,
    kill_tx: Option<oneshot::Sender<()>>,
}

impl BridgeHandle {
    pub fn send(&self, command: BridgeCommand) {
        let _ = self.cmd_tx.try_send(command);
    }

    /// Stop supervising this connector. Pending messages from it become
    /// stale because the caller clears the active tag first.
    pub fn stop(&mut self) {
        if let Some(kill) = self.kill_tx.take() {
            let _ = kill.send(());
        }
    }
}

impl Drop for BridgeHandle {
    fn drop(&mut self) {
        self.stop();
    }
}

pub struct SimulatorHandle {
    kill_tx: Option<oneshot::Sender<()>>,
}

impl SimulatorHandle {
    pub fn stop(&mut self) {
        if let Some(kill) = self.kill_tx.take() {
            let _ = kill.send(());
        }
    }
}

impl Drop for SimulatorHandle {
    fn drop(&mut self) {
        self.stop();
    }
}

pub enum ConnectorHandle {
    Bridge(BridgeHandle),
    Simulator(SimulatorHandle),
}

impl ConnectorHandle {
    pub fn send(&self, command: BridgeCommand) {
        if let ConnectorHandle::Bridge(bridge) = self {
            bridge.send(command);
        }
    }

    pub fn stop(&mut self) {
        match self {
            ConnectorHandle::Bridge(b) => b.stop(),
            ConnectorHandle::Simulator(s) => s.stop(),
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct BridgePaths {
    pub node: PathBuf,
    pub bridge: PathBuf,
    pub bridge_dir: PathBuf,
}

#[cfg(windows)]
const NODE_BINARY: &str = "node.exe";
#[cfg(not(windows))]
const NODE_BINARY: &str = "node";

fn find_in_path(binary: &str) -> Option<PathBuf> {
    let path = std::env::var_os("PATH")?;
    for dir in std::env::split_paths(&path) {
        let candidate = dir.join(binary);
        if candidate.is_file() {
            return Some(candidate);
        }
    }
    None
}

/// Resolve the Node runtime and bridge script. Search order:
///   1. `TLD_NODE_PATH` / `TLD_BRIDGE_DIR` overrides (development and tests)
///   2. `<engine-dir>/node/node.exe` + `<engine-dir>/connector-bridge/bridge.mjs`
///   3. `node` on PATH + `<engine-dir>/connector-bridge/bridge.mjs`
pub fn resolve_bridge_paths() -> Result<BridgePaths, String> {
    let exe_dir = std::env::current_exe()
        .ok()
        .and_then(|p| p.parent().map(Path::to_path_buf))
        .unwrap_or_else(|| PathBuf::from("."));

    let bridge_dir = std::env::var_os("TLD_BRIDGE_DIR")
        .map(PathBuf::from)
        .unwrap_or_else(|| exe_dir.join("connector-bridge"));
    let bridge = bridge_dir.join("bridge.mjs");

    let node = if let Some(override_path) = std::env::var_os("TLD_NODE_PATH") {
        let p = PathBuf::from(override_path);
        if !p.is_file() {
            return Err(format!(
                "connector runtime not found (TLD_NODE_PATH points to a missing file: {})",
                p.display()
            ));
        }
        p
    } else {
        let bundled = exe_dir.join("node").join(NODE_BINARY);
        if bundled.is_file() {
            bundled
        } else {
            find_in_path(NODE_BINARY).ok_or_else(|| {
                "connector runtime not found: Node.js 20+ is required for real TikTok connectivity \
                 (bundled node runtime missing and no node executable on PATH)"
                    .to_string()
            })?
        }
    };

    Ok(BridgePaths {
        node,
        bridge,
        bridge_dir,
    })
}

/// Lightweight probe used for `EngineInfo` without spawning anything.
pub fn bridge_availability() -> (bool, Option<String>) {
    match resolve_bridge_paths() {
        Ok(paths) => (
            paths.bridge.is_file(),
            Some(paths.node.display().to_string()),
        ),
        Err(_) => (false, None),
    }
}

#[cfg(windows)]
fn hide_console(command: &mut Command) {
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    command.creation_flags(CREATE_NO_WINDOW);
}

#[cfg(not(windows))]
fn hide_console(_command: &mut Command) {}

pub fn spawn_bridge(
    paths: &BridgePaths,
    tag: ConnectorTag,
    sink: mpsc::Sender<ConnectorNotice>,
) -> Result<BridgeHandle, String> {
    if !paths.bridge.is_file() {
        return Err(format!(
            "connector bridge script not found at {}",
            paths.bridge.display()
        ));
    }
    let mut command = Command::new(&paths.node);
    command
        .arg(&paths.bridge)
        .current_dir(&paths.bridge_dir)
        .stdin(std::process::Stdio::piped())
        .stdout(std::process::Stdio::piped())
        .stderr(std::process::Stdio::piped())
        .kill_on_drop(true)
        // Do not leak OBS-related environment into the connector process.
        .env("NODE_OPTIONS", "--max-old-space-size=192");
    hide_console(&mut command);

    let mut child: Child = command.spawn().map_err(|e| {
        format!(
            "could not start connector runtime ({}): {e}",
            paths.node.display()
        )
    })?;

    let stdin = child.stdin.take().ok_or("connector stdin unavailable")?;
    let stdout = child.stdout.take().ok_or("connector stdout unavailable")?;
    let stderr = child.stderr.take().ok_or("connector stderr unavailable")?;

    let (cmd_tx, cmd_rx) = mpsc::channel::<BridgeCommand>(8);
    let (kill_tx, kill_rx) = oneshot::channel::<()>();

    // Writer: commands -> stdin, newline-delimited JSON.
    tokio::spawn(async move {
        let mut stdin = stdin;
        let mut rx = cmd_rx;
        while let Some(command) = rx.recv().await {
            let Ok(mut line) = serde_json::to_vec(&command) else {
                continue;
            };
            line.push(b'\n');
            if stdin.write_all(&line).await.is_err() || stdin.flush().await.is_err() {
                break;
            }
        }
        let _ = stdin.shutdown().await;
    });

    // Reader: stdout -> structured notices. Bounded line length.
    let stdout_task = {
        let sink = sink.clone();
        tokio::spawn(async move {
            let mut reader = BufReader::new(stdout);
            let mut line: Vec<u8> = Vec::with_capacity(512);
            loop {
                line.clear();
                match read_bounded_line(&mut reader, &mut line, MAX_BRIDGE_LINE_BYTES).await {
                    Ok(true) => {}
                    Ok(false) => break,
                    Err(reason) => {
                        let _ = sink
                            .send(ConnectorNotice {
                                tag,
                                message: ConnectorMessage::Error {
                                    message: format!("connector protocol error: {reason}"),
                                    code: Some("bridge_protocol".into()),
                                    class: Some("protocol".into()),
                                    retryable: Some(false),
                                },
                            })
                            .await;
                        break;
                    }
                }
                let Ok(value) = serde_json::from_slice::<Value>(&line) else {
                    tracing::debug!("bridge emitted non-JSON stdout line; ignoring");
                    continue;
                };
                if let Some(message) = parse_bridge_line(&value) {
                    if sink.send(ConnectorNotice { tag, message }).await.is_err() {
                        break;
                    }
                }
            }
        })
    };

    // Stderr: keep the last few lines for diagnostics, forward to engine log
    // at debug level (never contains credentials; the bridge redacts).
    let stderr_task = {
        let tail = std::sync::Arc::new(std::sync::Mutex::new(
            std::collections::VecDeque::<String>::new(),
        ));
        let tail_clone = tail.clone();
        let handle = tokio::spawn(async move {
            let mut reader = BufReader::new(stderr);
            let mut line = Vec::new();
            loop {
                line.clear();
                match read_bounded_line(&mut reader, &mut line, 16 * 1024).await {
                    Ok(true) => {
                        let text = String::from_utf8_lossy(&line).trim().to_string();
                        if text.is_empty() {
                            continue;
                        }
                        tracing::debug!(target: "tld_engine::bridge", "{text}");
                        if let Ok(mut guard) = tail.lock() {
                            if guard.len() >= 6 {
                                guard.pop_front();
                            }
                            guard.push_back(text);
                        }
                    }
                    _ => break,
                }
            }
        });
        (handle, tail_clone)
    };

    // Waiter: observe exit or kill, then report once. A short delay lets the
    // stdout reader drain the final frames the bridge wrote before exiting.
    tokio::spawn(async move {
        let mut kill_rx = kill_rx;
        let status = tokio::select! {
            result = child.wait() => result,
            _ = &mut kill_rx => {
                let _ = child.start_kill();
                child.wait().await
            }
        };
        let _ = stdout_task.await;
        let _ = stderr_task.0.await;
        tokio::time::sleep(std::time::Duration::from_millis(5)).await;
        let stderr_tail = stderr_task
            .1
            .lock()
            .map(|mut guard| {
                let items: Vec<String> = guard.drain(..).collect();
                items.join(" | ")
            })
            .unwrap_or_default();
        let code = status.ok().and_then(|s| s.code());
        let _ = sink
            .send(ConnectorNotice {
                tag,
                message: ConnectorMessage::Exited { code, stderr_tail },
            })
            .await;
    });

    Ok(BridgeHandle {
        cmd_tx,
        kill_tx: Some(kill_tx),
    })
}

/// Read one `\n`-terminated line enforcing a hard byte cap. Returns
/// `Ok(false)` at EOF with no buffered data; `Ok(true)` when a line is ready.
pub async fn read_bounded_line<R: tokio::io::AsyncBufRead + Unpin>(
    reader: &mut R,
    out: &mut Vec<u8>,
    max: usize,
) -> Result<bool, String> {
    loop {
        let available = reader
            .fill_buf()
            .await
            .map_err(|e| format!("read error: {e}"))?;
        if available.is_empty() {
            if out.is_empty() {
                return Ok(false);
            }
            return Ok(true);
        }
        if let Some(pos) = available.iter().position(|&b| b == b'\n') {
            if out.len() + pos > max {
                return Err("line exceeds size limit".into());
            }
            out.extend_from_slice(&available[..pos]);
            reader.consume(pos + 1);
            return Ok(true);
        }
        let len = available.len();
        if out.len() + len > max {
            return Err("line exceeds size limit".into());
        }
        out.extend_from_slice(available);
        reader.consume(len);
    }
}

fn parse_bridge_line(value: &Value) -> Option<ConnectorMessage> {
    match value.get("type").and_then(Value::as_str)? {
        "status" => Some(ConnectorMessage::Status {
            state: value.get("state").and_then(Value::as_str)?.to_string(),
            room_id: value.get("roomId").and_then(|v| {
                v.as_str()
                    .map(str::to_string)
                    .or_else(|| v.as_u64().map(|n| n.to_string()))
            }),
            detail: value
                .get("detail")
                .and_then(Value::as_str)
                .map(str::to_string),
        }),
        "event" => value.get("event").cloned().map(ConnectorMessage::Event),
        "error" => Some(ConnectorMessage::Error {
            message: value
                .get("message")
                .and_then(Value::as_str)
                .unwrap_or("connector error")
                .to_string(),
            code: value
                .get("code")
                .and_then(Value::as_str)
                .map(str::to_string),
            class: value
                .get("class")
                .and_then(Value::as_str)
                .map(str::to_string),
            retryable: value.get("retryable").and_then(Value::as_bool),
        }),
        _ => None,
    }
}

// ---------------------------------------------------------------------------
// Simulator
// ---------------------------------------------------------------------------

struct Rng {
    state: u64,
}

impl Rng {
    fn new(seed: u64) -> Self {
        Self { state: seed | 1 }
    }

    fn next(&mut self) -> u64 {
        let mut x = self.state;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        self.state = x;
        x.wrapping_mul(0x2545_F491_4F6C_DD1D)
    }

    fn below(&mut self, n: u64) -> u64 {
        if n == 0 {
            0
        } else {
            self.next() % n
        }
    }
}

const SIM_USERS: &[(&str, &str)] = &[
    ("sim-1001", "PixelFox"),
    ("sim-1002", "LunaStreams"),
    ("sim-1003", "NeonTiger"),
    ("sim-1004", "MikaPlays"),
    ("sim-1005", "RoboRaccoon"),
    ("sim-1006", "KiraCloud"),
    ("sim-1007", "EchoWolf"),
    ("sim-1008", "SunnyByte"),
];

const SIM_COMMENTS: &[&str] = &[
    "this setup is so clean!",
    "hello from Brazil",
    "love the alerts",
    "first time catching you live",
    "what mic is that?",
    "the new docks look great",
    "let's gooo",
    "can you show the settings?",
];

const SIM_GIFTS: &[(&str, &str, u64, u64)] = &[
    ("5655", "Rose", 1, 1),
    ("5827", "TikTok", 1, 1),
    ("5765", "Ice Cream Cone", 1, 1),
    ("6064", "Little Crown", 1, 99),
    ("5529", "Finger Heart", 1, 5),
    ("6104", "GG", 1, 1),
];

/// Spawn the synthetic event source. Its events are normalized exactly like
/// real connector events and then tagged `simulated` by the engine.
pub fn spawn_simulator(tag: ConnectorTag, sink: mpsc::Sender<ConnectorNotice>) -> SimulatorHandle {
    let (kill_tx, mut kill_rx) = oneshot::channel::<()>();
    tokio::spawn(async move {
        let _ = sink
            .send(ConnectorNotice {
                tag,
                message: ConnectorMessage::Status {
                    state: "connected".into(),
                    room_id: Some("simulated-room".into()),
                    detail: None,
                },
            })
            .await;

        let base_ms: u64 = std::env::var("TLD_SIM_INTERVAL_MS")
            .ok()
            .and_then(|v| v.parse::<u64>().ok())
            .map(|v| v.clamp(1, 5000))
            .unwrap_or(180);
        let mut rng = Rng::new(now_ms() ^ ((tag.connector_id as u64) << 32) ^ 0xA5A5_1234);
        let mut msg_seq: u64 = 1;
        let mut viewers: u64 = 120;
        let mut total_likes: u64 = 0;
        let mut step: u64 = 0;

        loop {
            let delay = if base_ms <= 5 {
                base_ms
            } else {
                base_ms / 2 + rng.below(base_ms)
            };
            tokio::select! {
                _ = &mut kill_rx => break,
                _ = tokio::time::sleep(std::time::Duration::from_millis(delay)) => {}
            }
            step += 1;
            msg_seq += 1;
            let (uid, nick) = SIM_USERS[(rng.below(SIM_USERS.len() as u64)) as usize];
            let user = json!({ "id": uid, "uniqueId": nick.to_lowercase(), "nickname": nick });
            let msg_id = format!("sim-{}-{msg_seq}", tag.connector_id);

            // A deterministic cycle guarantees every event family appears
            // even in short test runs; users, messages and delays vary.
            let pick = (step - 1) % 12;
            let payload = match pick {
                0..=3 => json!({
                    "type": "chat", "msgId": msg_id, "createTime": now_ms(),
                    "user": user,
                    "comment": SIM_COMMENTS[(rng.below(SIM_COMMENTS.len() as u64)) as usize],
                }),
                4 => {
                    // Streakable gift: first an intermediate update, then the
                    // repeat end that carries the countable units.
                    let (gid, gname, _, diamonds) =
                        SIM_GIFTS[(rng.below(SIM_GIFTS.len() as u64)) as usize];
                    let intermediate = ((step - 1) / 12) % 2 == 0;
                    json!({
                        "type": "gift", "msgId": msg_id, "createTime": now_ms(), "user": user,
                        "giftId": gid, "giftName": gname, "repeatCount": 1 + (step % 5),
                        "diamondCount": diamonds, "giftType": 1,
                        "repeatEnd": !intermediate,
                    })
                }
                5 => {
                    let (gid, gname, _, diamonds) =
                        SIM_GIFTS[(rng.below(SIM_GIFTS.len() as u64)) as usize];
                    json!({
                        "type": "gift", "msgId": msg_id, "createTime": now_ms(), "user": user,
                        "giftId": gid, "giftName": gname, "repeatCount": 1 + rng.below(3),
                        "diamondCount": diamonds, "giftType": 0, "repeatEnd": true,
                    })
                }
                6 => {
                    let batch = 1 + rng.below(15);
                    total_likes += batch;
                    json!({
                        "type": "like", "msgId": msg_id, "createTime": now_ms(), "user": user,
                        "likeCount": batch, "totalLikeCount": total_likes,
                    })
                }
                7 => {
                    json!({"type": "member", "msgId": msg_id, "createTime": now_ms(), "user": user, "viewerCount": viewers})
                }
                8 => {
                    json!({"type": "follow", "msgId": msg_id, "createTime": now_ms(), "user": user})
                }
                9 => {
                    json!({"type": "share", "msgId": msg_id, "createTime": now_ms(), "user": user})
                }
                10 => json!({
                    "type": "fanclub", "subtype": if rng.below(2) == 0 { "superFanJoin" } else { "fanClubUpdate" },
                    "msgId": msg_id, "createTime": now_ms(), "user": user,
                }),
                _ => {
                    let drift = rng.below(15) as i64 - 7;
                    viewers = ((viewers as i64 + drift).clamp(20, 50_000)) as u64;
                    json!({
                        "type": "roomUser", "createTime": now_ms(),
                        "viewerCount": viewers,
                    })
                }
            };

            if sink
                .send(ConnectorNotice {
                    tag,
                    message: ConnectorMessage::Event(payload),
                })
                .await
                .is_err()
            {
                break;
            }
        }
    });
    SimulatorHandle {
        kill_tx: Some(kill_tx),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::event::{normalize_bridge_event, EventKind, EventSource};

    fn tag() -> ConnectorTag {
        ConnectorTag {
            generation: 1,
            connector_id: 1,
        }
    }

    #[test]
    fn parser_maps_bridge_frames() {
        let status =
            parse_bridge_line(&json!({"type": "status", "state": "connected", "roomId": "123"}))
                .unwrap();
        assert!(
            matches!(status, ConnectorMessage::Status { state, room_id: Some(room_id), .. } if state == "connected" && room_id == "123")
        );
        let event = parse_bridge_line(
            &json!({"type": "event", "event": {"type": "chat", "comment": "hi"}}),
        )
        .unwrap();
        assert!(matches!(event, ConnectorMessage::Event(_)));
        let err = parse_bridge_line(
            &json!({"type": "error", "message": "boom", "code": "X", "retryable": false}),
        )
        .unwrap();
        assert!(matches!(
            err,
            ConnectorMessage::Error {
                retryable: Some(false),
                ..
            }
        ));
        assert!(parse_bridge_line(&json!({"type": "nope"})).is_none());
        assert!(parse_bridge_line(&json!({"type": "status"})).is_none());
    }

    #[test]
    fn missing_bridge_dir_is_reported() {
        let paths = BridgePaths {
            node: PathBuf::from("node"),
            bridge: PathBuf::from("definitely-missing-bridge.mjs"),
            bridge_dir: PathBuf::from("."),
        };
        let (tx, _rx) = mpsc::channel(4);
        assert!(spawn_bridge(&paths, tag(), tx).is_err());
    }

    #[tokio::test]
    async fn bounded_line_reader_handles_crlf_lf_and_limits() {
        let data = b"one\r\ntwo\nthree";
        let mut reader = BufReader::new(&data[..]);
        let mut line = Vec::new();
        assert!(read_bounded_line(&mut reader, &mut line, 64).await.unwrap());
        assert_eq!(line, b"one\r");
        line.clear();
        assert!(read_bounded_line(&mut reader, &mut line, 64).await.unwrap());
        assert_eq!(line, b"two");
        line.clear();
        assert!(read_bounded_line(&mut reader, &mut line, 64).await.unwrap());
        assert_eq!(line, b"three");
        line.clear();
        assert!(!read_bounded_line(&mut reader, &mut line, 64).await.unwrap());

        let long = b"0123456789\n";
        let mut reader = BufReader::new(&long[..]);
        assert!(read_bounded_line(&mut reader, &mut line, 4).await.is_err());
    }

    async fn collect_simulated(count: usize) -> Vec<crate::event::LiveEvent> {
        std::env::set_var("TLD_SIM_INTERVAL_MS", "2");
        let (tx, mut rx) = mpsc::channel(2048);
        let mut handle = spawn_simulator(tag(), tx);
        let mut out = Vec::new();
        while out.len() < count {
            let notice = tokio::time::timeout(std::time::Duration::from_secs(10), rx.recv())
                .await
                .expect("simulator stalled")
                .expect("simulator channel closed");
            if let ConnectorMessage::Event(v) = notice.message {
                let mut ev = normalize_bridge_event(&v).unwrap().unwrap();
                ev.source = EventSource::Simulated;
                out.push(ev);
            }
        }
        handle.stop();
        out
    }

    #[tokio::test]
    async fn simulator_produces_all_core_event_kinds() {
        let events = collect_simulated(80).await;
        let mut kinds = std::collections::HashSet::new();
        for e in &events {
            assert_eq!(e.source, EventSource::Simulated);
            kinds.insert(e.kind);
        }
        for expected in [
            EventKind::Comment,
            EventKind::Gift,
            EventKind::Like,
            EventKind::Follow,
            EventKind::Join,
            EventKind::FanClub,
            EventKind::Share,
            EventKind::ViewerStats,
        ] {
            assert!(kinds.contains(&expected), "missing {expected:?}");
        }
        assert!(events
            .iter()
            .any(|e| e.kind == EventKind::Gift && e.gift.as_ref().unwrap().counted_amount > 0));
        assert!(events.iter().any(|e| e.kind == EventKind::Gift
            && e.gift.as_ref().unwrap().streakable
            && !e.gift.as_ref().unwrap().repeat_end));
    }
}
