//! Engine actor: single owner of connection lifecycle, normalized events,
//! statistics, configuration, persistence, updates and IPC clients.
//!
//! Everything that mutates state runs on one async task, reached through a
//! bounded mpsc channel. Connector, IPC and timer tasks only send messages.
//! That removes lock contention and makes ordering deterministic.

use crate::config::{
    load_config, load_secrets, save_config, save_secrets, Config, RetentionConfig, Secrets,
    CONFIG_FILE, SECRETS_FILE,
};
use crate::connection::{
    backoff_delay_now, classify_error, ConnectionState, ConnectionStatus, ErrorClass,
};
use crate::connector::{
    bridge_availability, resolve_bridge_paths, spawn_bridge, spawn_simulator, BridgeCommand,
    ConnectorHandle, ConnectorMessage, ConnectorNotice, ConnectorTag,
};
use crate::db::{ClearWhat, Database, DbHandle, SessionRecord};
use crate::event::{EventKind, EventSource, LiveEvent};
use crate::ipc::{self, encode_server_message, ClientInfo, IpcEvent};
use crate::protocol::{
    ClientMessage, EngineInfo, ServerMessage, SessionSummary, Snapshot, UpdateStatus,
    PROTOCOL_VERSION,
};
use crate::stats::{ApplyOutcome, Stats, StatsSnapshot, DEFAULT_COIN_USD_VALUE};
use crate::util::{
    atomic_write, default_data_dir, default_pipe_name, normalize_username, now_ms, truncate_chars,
    ENGINE_VERSION,
};
use serde_json::{json, Value};
use std::collections::{HashMap, HashSet, VecDeque};
use std::path::{Path, PathBuf};
use std::sync::Arc;
use std::time::{Duration, Instant};
use tokio::sync::mpsc;

pub const RECENT_EVENTS_CAP: usize = 200;
pub const DEDUPE_CAP: usize = 4096;
pub const STATS_MIN_INTERVAL_MS: u64 = 200;
pub const DEFAULT_GRACE_MS: u64 = 10_000;
pub const UPDATE_POLL_INTERVAL_MS: u64 = 250;
pub const PERIODIC_UPDATE_CHECK_SECS: u64 = 6 * 3600;
pub const RUNTIME_FILE: &str = "runtime.json";
pub const TOKEN_FILE: &str = "engine.token";
pub const UPDATE_STATUS_FILE: &str = "update-status.json";
pub const MAX_CLIENTS: usize = 8;
pub const UPDATE_CHANNEL_PATH: &str = "releases/download/update-channel";

// ---------------------------------------------------------------------------
// CLI arguments
// ---------------------------------------------------------------------------

#[derive(Debug, Clone)]
pub struct EngineArgs {
    pub data_dir: PathBuf,
    pub pipe: String,
    pub parent_pid: Option<u32>,
    pub obs_pid: Option<u32>,
    pub obs_exe: Option<PathBuf>,
    pub obs_root: Option<PathBuf>,
    pub plugin_data_dir: Option<PathBuf>,
    pub obs_version: Option<String>,
    pub plugin_version: Option<String>,
    pub stay_alive: bool,
    pub grace_ms: u64,
}

impl Default for EngineArgs {
    fn default() -> Self {
        Self {
            data_dir: default_data_dir(),
            pipe: default_pipe_name(),
            parent_pid: None,
            obs_pid: None,
            obs_exe: None,
            obs_root: None,
            plugin_data_dir: None,
            obs_version: None,
            plugin_version: None,
            stay_alive: false,
            grace_ms: DEFAULT_GRACE_MS,
        }
    }
}

pub fn parse_args<I: IntoIterator<Item = String>>(iter: I) -> Result<EngineArgs, String> {
    let args: Vec<String> = iter.into_iter().collect();
    let mut out = EngineArgs::default();
    let mut i = 0;
    while i < args.len() {
        let arg = args[i].as_str();
        let mut value = |name: &str| -> Result<String, String> {
            i += 1;
            args.get(i)
                .cloned()
                .ok_or_else(|| format!("missing value for {name}"))
        };
        match arg {
            "--version" | "-V" => {
                println!("tld-engine {ENGINE_VERSION} (IPC protocol {PROTOCOL_VERSION})");
                std::process::exit(0);
            }
            "--help" | "-h" => {
                println!(
                    "tld-engine {ENGINE_VERSION}\n\n\
                     Options:\n\
                     \x20 --data-dir <dir>         Data directory (default: %LOCALAPPDATA%\\TikTokLIVEDock)\n\
                     \x20 --pipe <name>            IPC pipe name (default: derived from username)\n\
                     \x20 --parent-pid <pid>       Exit when this process exits (OBS)\n\
                     \x20 --obs-pid <pid>          OBS process id used by the updater\n\
                     \x20 --obs-exe <path>         OBS executable path (for relaunch after update)\n\
                     \x20 --obs-root <dir>         OBS installation root (for update install)\n\
                     \x20 --plugin-data-dir <dir>  Plugin data root (for update install)\n\
                     \x20 --obs-version <ver>      OBS version (for update compatibility checks)\n\
                     \x20 --plugin-version <ver>   Plugin version reported in EngineInfo\n\
                     \x20 --grace-ms <ms>          Idle shutdown grace after last client (default 10000)\n\
                     \x20 --stay-alive             Never exit just because no IPC clients remain\n"
                );
                std::process::exit(0);
            }
            "--stay-alive" => out.stay_alive = true,
            "--data-dir" => out.data_dir = PathBuf::from(value(arg)?),
            "--pipe" => out.pipe = value(arg)?,
            "--parent-pid" => {
                let v = value(arg)?;
                let pid: u32 = v.parse().map_err(|_| "--parent-pid must be a number")?;
                out.parent_pid = if pid > 0 { Some(pid) } else { None };
            }
            "--obs-pid" => {
                let v = value(arg)?;
                let pid: u32 = v.parse().map_err(|_| "--obs-pid must be a number")?;
                out.obs_pid = if pid > 0 { Some(pid) } else { None };
            }
            "--obs-exe" => out.obs_exe = Some(PathBuf::from(value(arg)?)),
            "--obs-root" => out.obs_root = Some(PathBuf::from(value(arg)?)),
            "--plugin-data-dir" => out.plugin_data_dir = Some(PathBuf::from(value(arg)?)),
            "--obs-version" => out.obs_version = Some(value(arg)?),
            "--plugin-version" => out.plugin_version = Some(value(arg)?),
            "--grace-ms" => {
                let v = value(arg)?;
                out.grace_ms = v.parse().map_err(|_| "--grace-ms must be a number")?;
            }
            other => return Err(format!("unknown argument '{other}' (try --help)")),
        }
        i += 1;
    }
    if out.pipe.is_empty()
        || out.pipe.len() > 100
        || !out
            .pipe
            .chars()
            .all(|c| c.is_ascii_alphanumeric() || matches!(c, '-' | '_' | '.'))
    {
        return Err(
            "invalid pipe name (allowed: letters, digits, '-', '_', '.', max 100 chars)".into(),
        );
    }
    if out.obs_pid.is_none() {
        out.obs_pid = out.parent_pid;
    }
    Ok(out)
}

// ---------------------------------------------------------------------------
// Inbound message model
// ---------------------------------------------------------------------------

enum UpdateOutcome {
    UpToDate,
    Available(Box<tld_update_core::ReleaseManifest>),
}

enum Inbound {
    Ipc(IpcEvent),
    Connector(ConnectorNotice),
    RetryTimer {
        generation: u32,
        token: u64,
    },
    StatsTick {
        token: u64,
    },
    ExitTimer {
        serial: u64,
    },
    ParentExited,
    UpdateCheckResult {
        serial: u64,
        manual: bool,
        result: Result<UpdateOutcome, String>,
    },
    UpdateFile {
        serial: u64,
        status: UpdateStatus,
    },
    UpdateChildExited {
        serial: u64,
        code: Option<i32>,
    },
    PeriodicUpdateCheck,
}

struct ClientHandle {
    tx: mpsc::Sender<Vec<u8>>,
    info: ClientInfo,
}

enum Flow {
    Continue,
    Stop,
}

// ---------------------------------------------------------------------------
// Public entry point
// ---------------------------------------------------------------------------

pub async fn run(args: EngineArgs) -> Result<(), String> {
    std::fs::create_dir_all(&args.data_dir).map_err(|e| {
        format!(
            "could not create data directory {}: {e}",
            args.data_dir.display()
        )
    })?;
    let logs_dir = args.data_dir.join("logs");
    std::fs::create_dir_all(&logs_dir)
        .map_err(|e| format!("could not create logs directory: {e}"))?;
    cleanup_old_logs(&logs_dir);

    let (config, config_warning) = load_config(&args.data_dir);
    let secrets = load_secrets(&args.data_dir);
    let _log_guard = init_logging(&logs_dir, &config.log_level);
    tracing::info!(
        version = ENGINE_VERSION,
        data_dir = %args.data_dir.display(),
        pipe = %args.pipe,
        "starting TikTok LIVE Dock engine"
    );
    if let Some(w) = &config_warning {
        tracing::warn!("{w}");
    }

    // ---- Database (degrade to in-memory on failure) ----------------------
    let mut startup_notices: Vec<(String, String)> = Vec::new();
    if let Some(w) = config_warning {
        startup_notices.push(("warn".into(), w));
    }
    let db_path = args.data_dir.join("tld.db");
    let db = match Database::open(&db_path) {
        Ok(mut db) => {
            let closed = db.close_open_sessions(now_ms(), "interrupted");
            if let Ok(n) = closed {
                if n > 0 {
                    tracing::info!(
                        count = n,
                        "closed sessions interrupted by a previous shutdown"
                    );
                }
            }
            match db.prune(&config.retention, now_ms()) {
                Ok(()) => {}
                Err(e) => tracing::warn!(error = %e, "startup retention prune failed"),
            }
            db
        }
        Err(e) => {
            tracing::error!(error = %e, "persistent database unavailable; using in-memory history");
            startup_notices.push((
                "warn".into(),
                "History database could not be opened; this session's history will not be saved."
                    .into(),
            ));
            Database::open_in_memory().map_err(|e2| format!("in-memory database failed: {e2}"))?
        }
    };
    let (db, db_join) = DbHandle::spawn(db);

    // ---- IPC endpoint + files ---------------------------------------------
    let endpoint = endpoint_for(&args);
    let token = Arc::new(crate::util::random_hex(32));
    let (ipc_tx, mut ipc_rx) = mpsc::channel::<IpcEvent>(512);
    let (inbound_tx, mut inbound_rx) = mpsc::channel::<Inbound>(2048);
    let (ready_tx, ready_rx) = tokio::sync::oneshot::channel();
    {
        let token = token.clone();
        let ipc_tx = ipc_tx.clone();
        let endpoint_task = endpoint.clone();
        tokio::spawn(async move {
            if let Err(e) = ipc::run_listener(&endpoint_task, token, ipc_tx, ready_tx).await {
                tracing::debug!(error = %e, "IPC listener stopped");
            }
        });
    }
    match ready_rx.await {
        Ok(Ok(())) => {}
        Ok(Err(e)) => {
            return Err(format!(
                "could not open local IPC endpoint '{endpoint}': {e}"
            ));
        }
        Err(_) => return Err("IPC listener failed to start".into()),
    }
    {
        let inbound_tx = inbound_tx.clone();
        tokio::spawn(async move {
            while let Some(ev) = ipc_rx.recv().await {
                if inbound_tx.send(Inbound::Ipc(ev)).await.is_err() {
                    break;
                }
            }
        });
    }

    write_runtime_files(&args, &token)?;
    tracing::info!(endpoint = %endpoint, "IPC listening");

    let mut actor = Actor::new(
        args.clone(),
        config,
        secrets,
        db,
        inbound_tx.clone(),
        startup_notices,
    );
    actor.startup_tasks();

    let mut exit_code_reason: Option<String> = None;
    while let Some(message) = inbound_rx.recv().await {
        match actor.handle(message).await {
            Flow::Continue => {}
            Flow::Stop => {
                exit_code_reason = Some("shutdown requested".into());
                break;
            }
        }
    }
    tracing::info!(
        reason = exit_code_reason.as_deref().unwrap_or("channel closed"),
        "engine stopping"
    );
    actor.shutdown().await;
    db_join.await.ok();
    remove_runtime_files(&args, &endpoint);
    let _ = atomic_write(&args.data_dir.join("last-exit.json"), b"{\"clean\":true}");
    Ok(())
}

fn endpoint_for(args: &EngineArgs) -> String {
    #[cfg(windows)]
    {
        format!(r"\\.\pipe\{}", args.pipe)
    }
    #[cfg(not(windows))]
    {
        args.data_dir
            .join(format!("ipc-{}.sock", args.pipe))
            .to_string_lossy()
            .to_string()
    }
}

fn write_runtime_files(args: &EngineArgs, token: &str) -> Result<(), String> {
    let token_path = args.data_dir.join(TOKEN_FILE);
    atomic_write(&token_path, token.as_bytes())
        .map_err(|e| format!("could not write IPC token: {e}"))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = std::fs::set_permissions(&token_path, std::fs::Permissions::from_mode(0o600));
    }
    let runtime = json!({
        "pid": std::process::id(),
        "pipeName": args.pipe,
        "dataDir": args.data_dir.to_string_lossy(),
        "tokenFile": token_path.to_string_lossy(),
        "engineVersion": ENGINE_VERSION,
        "protocol": PROTOCOL_VERSION,
        "startedMs": now_ms(),
    });
    let bytes = serde_json::to_vec_pretty(&runtime).map_err(|e| e.to_string())?;
    atomic_write(&args.data_dir.join(RUNTIME_FILE), &bytes)
        .map_err(|e| format!("could not write runtime descriptor: {e}"))?;
    let _ = std::fs::remove_file(args.data_dir.join("last-exit.json"));
    Ok(())
}

fn remove_runtime_files(args: &EngineArgs, endpoint: &str) {
    let _ = std::fs::remove_file(args.data_dir.join(RUNTIME_FILE));
    let _ = std::fs::remove_file(args.data_dir.join(TOKEN_FILE));
    #[cfg(not(windows))]
    {
        let _ = std::fs::remove_file(endpoint);
    }
    #[cfg(windows)]
    {
        let _ = endpoint;
    }
}

fn cleanup_old_logs(logs_dir: &Path) {
    let Ok(entries) = std::fs::read_dir(logs_dir) else {
        return;
    };
    let cutoff = std::time::SystemTime::now() - Duration::from_secs(14 * 86_400);
    for entry in entries.flatten() {
        let path = entry.path();
        let name = entry.file_name().to_string_lossy().to_string();
        if !name.starts_with("engine.log") {
            continue;
        }
        if let Ok(meta) = entry.metadata() {
            if let Ok(modified) = meta.modified() {
                if modified < cutoff {
                    let _ = std::fs::remove_file(path);
                }
            }
        }
    }
}

fn init_logging(
    logs_dir: &Path,
    level: &str,
) -> Option<tracing_appender::non_blocking::WorkerGuard> {
    let level = match level {
        "error" | "warn" | "info" | "debug" | "trace" => level,
        _ => "info",
    };
    let appender = tracing_appender::rolling::daily(logs_dir, "engine.log");
    let (writer, guard) = tracing_appender::non_blocking(appender);
    let filter = tracing_subscriber::EnvFilter::try_from_default_env().unwrap_or_else(|_| {
        tracing_subscriber::EnvFilter::new(format!(
            "tld_engine={level},tld_update_core={level},warn"
        ))
    });
    let result = tracing_subscriber::fmt()
        .with_env_filter(filter)
        .with_writer(writer)
        .with_ansi(false)
        .with_target(true)
        .try_init();
    if result.is_ok() {
        Some(guard)
    } else {
        None
    }
}

// ---------------------------------------------------------------------------
// Actor
// ---------------------------------------------------------------------------

struct Actor {
    args: EngineArgs,
    tx: mpsc::Sender<Inbound>,
    http: reqwest::Client,
    db: DbHandle,
    clients: HashMap<u64, ClientHandle>,

    config: Config,
    secrets: Secrets,
    stats: Stats,
    started_ms: u64,
    session_active: bool,
    session_db_id: Option<i64>,
    session_username: String,
    session_mode: String,
    connection: ConnectionStatus,

    generation: u32,
    next_connector_id: u32,
    connector_tag: Option<ConnectorTag>,
    connector: Option<ConnectorHandle>,
    retry_token: u64,

    recent: VecDeque<LiveEvent>,
    dedupe_seen: HashSet<String>,
    dedupe_order: VecDeque<String>,

    exit_serial: u64,
    stats_token: u64,
    stats_timer_active: bool,
    stats_dirty: bool,
    last_stats_broadcast: Instant,

    update: UpdateStatus,
    update_manifest: Option<tld_update_core::ReleaseManifest>,
    update_serial: u64,
    update_in_progress: bool,

    bridge_available: bool,
    node_path: Option<String>,
    engine_started_ms: u64,
    startup_notices: Vec<(String, String)>,
}

impl Actor {
    fn new(
        args: EngineArgs,
        config: Config,
        secrets: Secrets,
        db: DbHandle,
        tx: mpsc::Sender<Inbound>,
        startup_notices: Vec<(String, String)>,
    ) -> Self {
        let http = reqwest::Client::builder()
            .user_agent(format!("TikTokLIVEDock-Engine/{ENGINE_VERSION}"))
            .connect_timeout(Duration::from_secs(10))
            .timeout(Duration::from_secs(25))
            .build()
            .unwrap_or_else(|_| reqwest::Client::new());
        let (bridge_available, node_path) = bridge_availability();
        let connection = ConnectionStatus::idle(&config.connector_mode, &config.username);
        Self {
            args,
            tx,
            http,
            db,
            clients: HashMap::new(),
            config,
            secrets,
            stats: Stats::default(),
            started_ms: 0,
            session_active: false,
            session_db_id: None,
            session_username: String::new(),
            session_mode: String::new(),
            connection,
            generation: 0,
            next_connector_id: 0,
            connector_tag: None,
            connector: None,
            retry_token: 0,
            recent: VecDeque::new(),
            dedupe_seen: HashSet::new(),
            dedupe_order: VecDeque::new(),
            exit_serial: 0,
            stats_token: 0,
            stats_timer_active: false,
            stats_dirty: false,
            last_stats_broadcast: Instant::now() - Duration::from_secs(10),
            update: UpdateStatus::idle(ENGINE_VERSION),
            update_manifest: None,
            update_serial: 0,
            update_in_progress: false,
            bridge_available,
            node_path,
            engine_started_ms: now_ms(),
            startup_notices,
        }
    }

    fn startup_tasks(&mut self) {
        // Parent (OBS) watcher.
        if let Some(pid) = self.args.parent_pid {
            let tx = self.tx.clone();
            tokio::spawn(async move {
                let exited = tokio::task::spawn_blocking(move || wait_for_process_exit(pid))
                    .await
                    .unwrap_or(false);
                if exited {
                    let _ = tx.send(Inbound::ParentExited).await;
                }
            });
        }
        // Idle-exit timer if no client ever connects.
        if !self.args.stay_alive {
            self.schedule_exit_timer();
        }
        // Periodic (6-hourly) update check — a single long timer, not a poll.
        {
            let tx = self.tx.clone();
            tokio::spawn(async move {
                loop {
                    tokio::time::sleep(Duration::from_secs(PERIODIC_UPDATE_CHECK_SECS)).await;
                    if tx.send(Inbound::PeriodicUpdateCheck).await.is_err() {
                        break;
                    }
                }
            });
        }
        // Initial asynchronous update check (never blocks startup).
        if self.config.updates.auto_check {
            if let Err(e) = self.begin_update_check(false) {
                tracing::debug!(error = %e, "automatic update check not started");
            }
        }
    }

    // ----- outbound helpers ------------------------------------------------

    fn try_send_frame(&mut self, client_id: u64, frame: Vec<u8>) -> bool {
        let failed = match self.clients.get(&client_id) {
            Some(client) => match client.tx.try_send(frame) {
                Ok(()) => false,
                Err(mpsc::error::TrySendError::Full(_)) => {
                    tracing::warn!(client_id, "IPC client too slow; disconnecting it");
                    true
                }
                Err(mpsc::error::TrySendError::Closed(_)) => true,
            },
            None => true,
        };
        if failed {
            self.clients.remove(&client_id);
        }
        !failed
    }

    fn send(&mut self, client_id: u64, message: &ServerMessage) {
        let frame = encode_server_message(message);
        self.try_send_frame(client_id, frame);
    }

    fn broadcast(&mut self, message: &ServerMessage) {
        if self.clients.is_empty() {
            return;
        }
        let frame = encode_server_message(message);
        let ids: Vec<u64> = self.clients.keys().copied().collect();
        for id in ids {
            self.try_send_frame(id, frame.clone());
        }
    }

    fn send_notice(&mut self, level: &str, message: &str) {
        self.broadcast(&ServerMessage::Notice {
            level: level.to_string(),
            message: truncate_chars(message, 400),
        });
    }

    fn send_command_result(&mut self, client_id: u64, id: &str, result: Result<(), String>) {
        match result {
            Ok(()) => self.send(
                client_id,
                &ServerMessage::CommandResult {
                    id: id.to_string(),
                    ok: true,
                    error: None,
                },
            ),
            Err(error) => self.send(
                client_id,
                &ServerMessage::CommandResult {
                    id: id.to_string(),
                    ok: false,
                    error: Some(truncate_chars(&error, 400)),
                },
            ),
        }
    }

    // ----- snapshots -------------------------------------------------------

    fn stats_snapshot(&self) -> StatsSnapshot {
        self.stats.snapshot(
            self.started_ms,
            self.session_active,
            self.config.coin_usd_value,
        )
    }

    fn updater_path(&self) -> PathBuf {
        if let Some(p) = std::env::var_os("TLD_UPDATER_PATH") {
            return PathBuf::from(p);
        }
        std::env::current_exe()
            .ok()
            .and_then(|p| p.parent().map(|d| d.join("tld-updater.exe")))
            .unwrap_or_else(|| PathBuf::from("tld-updater.exe"))
    }

    fn plugin_data_root(&self) -> Option<PathBuf> {
        if let Some(dir) = &self.args.plugin_data_dir {
            return Some(dir.clone());
        }
        // Layout: <plugin-data>/engine/tld-engine.exe
        std::env::current_exe()
            .ok()
            .and_then(|p| p.parent().map(Path::to_path_buf))
            .and_then(|engine_dir| engine_dir.parent().map(Path::to_path_buf))
            .filter(|p| p.join("engine").is_dir())
    }

    fn obs_root(&self) -> Option<PathBuf> {
        if let Some(root) = &self.args.obs_root {
            return Some(root.clone());
        }
        // Layout: <obs-root>/bin/64bit/obs64.exe
        let exe = self.args.obs_exe.as_ref()?;
        let mut dir = exe.parent()?;
        dir = dir.parent()?;
        dir = dir.parent()?;
        Some(dir.to_path_buf())
    }

    fn engine_info(&self) -> EngineInfo {
        EngineInfo {
            pid: std::process::id(),
            started_ms: self.engine_started_ms,
            data_dir: self.args.data_dir.to_string_lossy().to_string(),
            pipe_name: self.args.pipe.clone(),
            obs_version: self.args.obs_version.clone(),
            plugin_version: self.args.plugin_version.clone(),
            updater_available: self.updater_path().is_file(),
            bridge_available: self.bridge_available,
            node_path: self.node_path.clone(),
        }
    }

    fn snapshot(&self) -> Snapshot {
        Snapshot {
            engine_version: ENGINE_VERSION.to_string(),
            protocol: PROTOCOL_VERSION,
            session_id: format!("{:x}-{}", self.engine_started_ms, std::process::id()),
            config: self.config.clone(),
            api_key_set: self.secrets.euler_api_key.is_some(),
            stats: self.stats_snapshot(),
            connection: self.connection.clone(),
            recent_events: self.recent.iter().cloned().collect(),
            update: self.update.clone(),
            engine: self.engine_info(),
        }
    }

    // ----- timers ----------------------------------------------------------

    fn schedule_exit_timer(&mut self) {
        if self.args.stay_alive {
            return;
        }
        let serial = self.exit_serial;
        let tx = self.tx.clone();
        let grace = Duration::from_millis(self.args.grace_ms.max(10));
        tokio::spawn(async move {
            tokio::time::sleep(grace).await;
            let _ = tx.send(Inbound::ExitTimer { serial }).await;
        });
    }

    fn schedule_stats_tick(&mut self, wait: Duration) {
        self.stats_timer_active = true;
        let token = self.stats_token;
        let tx = self.tx.clone();
        tokio::spawn(async move {
            tokio::time::sleep(wait).await;
            let _ = tx.send(Inbound::StatsTick { token }).await;
        });
    }

    fn broadcast_stats_now(&mut self) {
        self.stats_token = self.stats_token.wrapping_add(1);
        self.stats_timer_active = false;
        self.stats_dirty = false;
        self.last_stats_broadcast = Instant::now();
        if self.clients.is_empty() {
            return;
        }
        let stats = self.stats_snapshot();
        self.broadcast(&ServerMessage::Stats {
            stats,
            server_time_ms: now_ms(),
        });
    }

    fn schedule_stats_broadcast(&mut self) {
        let elapsed = self.last_stats_broadcast.elapsed();
        if elapsed >= Duration::from_millis(STATS_MIN_INTERVAL_MS) {
            self.broadcast_stats_now();
            return;
        }
        self.stats_dirty = true;
        if !self.stats_timer_active {
            let wait = Duration::from_millis(STATS_MIN_INTERVAL_MS).saturating_sub(elapsed);
            self.schedule_stats_tick(wait);
        }
    }

    fn broadcast_connection(&mut self) {
        let connection = self.connection.clone();
        self.broadcast(&ServerMessage::Connection { connection });
    }

    fn broadcast_config(&mut self) {
        let config = self.config.clone();
        let api_key_set = self.secrets.euler_api_key.is_some();
        self.broadcast(&ServerMessage::Config {
            config,
            api_key_set,
        });
    }

    fn broadcast_update(&mut self) {
        let update = self.update.clone();
        self.broadcast(&ServerMessage::Update { update });
    }

    // ----- inbound dispatch ------------------------------------------------

    async fn handle(&mut self, message: Inbound) -> Flow {
        match message {
            Inbound::Ipc(ev) => self.handle_ipc(ev).await,
            Inbound::Connector(notice) => {
                self.handle_connector(notice);
                Flow::Continue
            }
            Inbound::RetryTimer { generation, token } => {
                self.handle_retry_timer(generation, token);
                Flow::Continue
            }
            Inbound::StatsTick { token } => {
                if token == self.stats_token && self.stats_timer_active {
                    self.stats_timer_active = false;
                    if self.stats_dirty {
                        self.broadcast_stats_now();
                    }
                }
                Flow::Continue
            }
            Inbound::ExitTimer { serial } => {
                if serial == self.exit_serial && self.clients.is_empty() && !self.args.stay_alive {
                    tracing::info!("no IPC clients remain; shutting down");
                    Flow::Stop
                } else {
                    Flow::Continue
                }
            }
            Inbound::ParentExited => {
                tracing::info!("parent process exited; shutting down");
                Flow::Stop
            }
            Inbound::UpdateCheckResult {
                serial,
                manual,
                result,
            } => {
                self.handle_update_check_result(serial, manual, result);
                Flow::Continue
            }
            Inbound::UpdateFile { serial, status } => {
                self.handle_update_file(serial, status);
                Flow::Continue
            }
            Inbound::UpdateChildExited { serial, code } => {
                self.handle_update_child_exited(serial, code);
                Flow::Continue
            }
            Inbound::PeriodicUpdateCheck => {
                if self.config.updates.auto_check
                    && !self.update_in_progress
                    && matches!(self.update.state.as_str(), "idle" | "up_to_date" | "failed")
                {
                    if let Err(e) = self.begin_update_check(false) {
                        tracing::debug!(error = %e, "periodic update check skipped");
                    }
                }
                Flow::Continue
            }
        }
    }

    async fn handle_ipc(&mut self, ev: IpcEvent) -> Flow {
        match ev {
            IpcEvent::Connected {
                client_id,
                tx,
                info,
            } => {
                if self.clients.len() >= MAX_CLIENTS {
                    // Politely reject extra clients instead of growing without bound.
                    let frame = encode_server_message(&ServerMessage::Error {
                        code: "too_many_clients".into(),
                        message: "too many simultaneous IPC clients".into(),
                    });
                    let _ = tx.try_send(frame);
                    return Flow::Continue;
                }
                tracing::info!(client_id, client = %info.client, version = %info.client_version, "IPC client connected");
                self.exit_serial = self.exit_serial.wrapping_add(1);
                self.clients.insert(client_id, ClientHandle { tx, info });
                self.send(
                    client_id,
                    &ServerMessage::Welcome {
                        protocol: PROTOCOL_VERSION,
                        engine_version: ENGINE_VERSION.to_string(),
                        session_id: format!("{:x}-{}", self.engine_started_ms, std::process::id()),
                        server_time_ms: now_ms(),
                    },
                );
                let snapshot = self.snapshot();
                self.send(
                    client_id,
                    &ServerMessage::Snapshot {
                        snapshot: Box::new(snapshot),
                    },
                );
                let notices = self.startup_notices.clone();
                for (level, message) in notices {
                    self.send(client_id, &ServerMessage::Notice { level, message });
                }
            }
            IpcEvent::Message { client_id, msg } => {
                if !self.clients.contains_key(&client_id) {
                    return Flow::Continue;
                }
                match msg {
                    ClientMessage::Hello { .. } => {
                        self.send(
                            client_id,
                            &ServerMessage::Error {
                                code: "already_authenticated".into(),
                                message: "hello may only be sent once per connection".into(),
                            },
                        );
                    }
                    ClientMessage::Ping { t } => {
                        self.send(
                            client_id,
                            &ServerMessage::Pong {
                                t,
                                server_time_ms: now_ms(),
                            },
                        );
                    }
                    ClientMessage::Command { id, name, args } => {
                        let id_clone = id.clone();
                        // `shutdown` replies before stopping the loop.
                        let is_shutdown = name == "shutdown";
                        let result = self.handle_command(client_id, &name, args).await;
                        self.send_command_result(client_id, &id_clone, result);
                        if is_shutdown {
                            return Flow::Stop;
                        }
                    }
                }
            }
            IpcEvent::Disconnected { client_id } => {
                if let Some(client) = self.clients.remove(&client_id) {
                    tracing::info!(client_id, client = %client.info.client, "IPC client disconnected");
                }
                if self.clients.is_empty() && !self.args.stay_alive {
                    self.schedule_exit_timer();
                }
            }
        }
        Flow::Continue
    }

    // ----- commands --------------------------------------------------------

    async fn handle_command(
        &mut self,
        client_id: u64,
        name: &str,
        args: Value,
    ) -> Result<(), String> {
        match name {
            "get_snapshot" => {
                let snapshot = self.snapshot();
                self.send(
                    client_id,
                    &ServerMessage::Snapshot {
                        snapshot: Box::new(snapshot),
                    },
                );
                Ok(())
            }
            "get_sessions" => {
                let limit = args
                    .get("limit")
                    .and_then(Value::as_u64)
                    .unwrap_or(50)
                    .clamp(1, 100) as u32;
                let sessions = self.db.list_sessions(limit).await?;
                self.send(client_id, &ServerMessage::Sessions { sessions });
                Ok(())
            }
            "set_config" => self.cmd_set_config(args),
            "set_api_key" => self.cmd_set_api_key(args),
            "connect" => self.cmd_connect(args).await,
            "disconnect" => self.cmd_disconnect(),
            "clear_history" => self.cmd_clear_history(args).await,
            "check_update" => {
                let manual = args.get("manual").and_then(Value::as_bool).unwrap_or(true);
                self.begin_update_check(manual)
            }
            "download_update" => self.cmd_download_update(args),
            "shutdown" => Ok(()),
            other => Err(format!("unknown command '{other}'")),
        }
    }

    fn cmd_set_config(&mut self, args: Value) -> Result<(), String> {
        let value = args
            .get("config")
            .cloned()
            .ok_or_else(|| "set_config requires a 'config' object".to_string())?;
        let incoming: Config =
            serde_json::from_value(value).map_err(|e| format!("invalid configuration: {e}"))?;
        let new_config = incoming.normalized()?;
        save_config(&self.args.data_dir, &new_config)?;
        let previous = std::mem::replace(&mut self.config, new_config);
        if previous.sound.like_milestone_value != self.config.sound.like_milestone_value {
            self.stats
                .set_like_milestone(self.config.sound.like_milestone_value);
            self.broadcast_stats_now();
        }
        if previous.retention != self.config.retention {
            self.db.prune(self.config.retention.clone(), now_ms());
        }
        // Keep the idle/ended connection label in sync with the saved settings
        // while nothing is being monitored.
        if !self.session_active && !self.connection.is_active() {
            let keep_state = self.connection.state;
            self.connection.mode = self.config.connector_mode.clone();
            self.connection.username = self.config.username.clone();
            self.connection.state = keep_state;
            self.broadcast_connection();
        }
        self.broadcast_config();
        Ok(())
    }

    fn cmd_set_api_key(&mut self, args: Value) -> Result<(), String> {
        let raw = args.get("apiKey").cloned().unwrap_or(Value::Null);
        let key = match raw {
            Value::Null => None,
            Value::String(s) => {
                let trimmed = s.trim().to_string();
                if trimmed.is_empty() {
                    None
                } else if trimmed.len() > 512 || trimmed.chars().any(|c| c.is_control()) {
                    return Err("API key is too long or contains invalid characters".into());
                } else {
                    Some(trimmed)
                }
            }
            _ => return Err("apiKey must be a string or null".into()),
        };
        let new_secrets = Secrets {
            euler_api_key: key.clone(),
        };
        save_secrets(&self.args.data_dir, &new_secrets)?;
        self.secrets = new_secrets;
        self.broadcast_config();
        self.send_notice(
            "info",
            if key.is_some() {
                "Euler Stream API key saved. Reconnect to use it."
            } else {
                "Euler Stream API key removed."
            },
        );
        Ok(())
    }

    async fn cmd_connect(&mut self, args: Value) -> Result<(), String> {
        let raw_username = args
            .get("username")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or_else(|| self.config.username.clone());
        let username = normalize_username(&raw_username, false)?;
        let mode = args
            .get("mode")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or_else(|| self.config.connector_mode.clone());
        if mode != "live" && mode != "simulator" {
            return Err("mode must be 'live' or 'simulator'".into());
        }
        if mode == "live" {
            // Fail fast with a clear message when the connector runtime is
            // missing, before creating a session or touching the network.
            let paths = resolve_bridge_paths()?;
            if !paths.bridge.is_file() {
                return Err(format!(
                    "connector bridge script not found at {}",
                    paths.bridge.display()
                ));
            }
        }
        self.start_monitoring(username, mode).await;
        Ok(())
    }

    fn cmd_disconnect(&mut self) -> Result<(), String> {
        let was_active = self.session_active;
        let username = self.session_username.clone();
        self.generation = self.generation.wrapping_add(1);
        self.retry_token = self.retry_token.wrapping_add(1);
        self.teardown_connector();
        if was_active {
            self.emit_lifecycle(EventKind::Disconnected, "Monitoring stopped by user");
            self.end_session("user_disconnect");
        }
        self.connection.state = ConnectionState::Disconnected;
        self.connection.detail = None;
        self.connection.error_class = None;
        self.connection.retryable = false;
        self.connection.attempt = 0;
        self.connection.next_retry_ms = None;
        self.connection.connected_since_ms = None;
        self.connection.room_id = None;
        self.connection.mode = self.session_mode_or_config();
        self.connection.username = if username.is_empty() {
            self.config.username.clone()
        } else {
            username.clone()
        };
        self.broadcast_connection();
        self.broadcast_stats_now();
        if was_active {
            self.send_notice("info", &format!("Stopped monitoring @{username}."));
        }
        Ok(())
    }

    fn session_mode_or_config(&self) -> String {
        if self.session_mode.is_empty() {
            self.config.connector_mode.clone()
        } else {
            self.session_mode.clone()
        }
    }

    async fn cmd_clear_history(&mut self, args: Value) -> Result<(), String> {
        let what = match args.get("what").and_then(Value::as_str).unwrap_or("all") {
            "events" => ClearWhat::Events,
            "sessions" => ClearWhat::Sessions,
            "all" => ClearWhat::All,
            other => {
                return Err(format!(
                    "what must be events, sessions or all (got '{other}')"
                ))
            }
        };
        self.db.clear(what, self.session_db_id).await?;
        if matches!(what, ClearWhat::Events | ClearWhat::All) {
            self.recent.clear();
            self.send_notice("info", "Event history cleared.");
        } else {
            self.send_notice("info", "Session history cleared.");
        }
        let sessions = self.db.list_sessions(50).await?;
        self.broadcast(&ServerMessage::Sessions { sessions });
        self.broadcast(&ServerMessage::Resync {
            reason: "history_cleared".into(),
        });
        Ok(())
    }

    // ----- monitoring lifecycle -------------------------------------------

    async fn start_monitoring(&mut self, username: String, mode: String) {
        self.generation = self.generation.wrapping_add(1);
        self.retry_token = self.retry_token.wrapping_add(1);
        self.teardown_connector();
        if self.session_active {
            self.end_session("reconnect");
        }
        self.attempt_reset();
        let now = now_ms();
        self.stats
            .reset(self.config.sound.like_milestone_value, now);
        self.started_ms = now;
        self.session_active = true;
        self.session_username = username.clone();
        self.session_mode = mode.clone();
        self.connection = ConnectionStatus::idle(&mode, &username);
        self.connection.state = ConnectionState::Connecting;
        self.session_db_id = match self.db.create_session(now, &username, &mode).await {
            Ok(id) => Some(id),
            Err(e) => {
                tracing::warn!(error = %e, "could not create session row");
                None
            }
        };
        tracing::info!(%username, %mode, generation = self.generation, "starting monitoring");
        self.broadcast_connection();
        self.broadcast_stats_now();
        self.spawn_connector_for_current();
    }

    fn attempt_reset(&mut self) {
        // Only clears the retry counter; connection state is owned by callers.
    }

    fn spawn_connector_for_current(&mut self) {
        self.next_connector_id = self.next_connector_id.wrapping_add(1);
        let tag = ConnectorTag {
            generation: self.generation,
            connector_id: self.next_connector_id,
        };
        // Connector tasks send notices through a bounded channel; a
        // forwarding task moves them into the actor inbox (also bounded).
        let (notice_tx, mut notice_rx) = mpsc::channel::<ConnectorNotice>(1024);
        let inbound = self.tx.clone();
        tokio::spawn(async move {
            while let Some(notice) = notice_rx.recv().await {
                if inbound.send(Inbound::Connector(notice)).await.is_err() {
                    break;
                }
            }
        });

        if self.session_mode == "simulator" {
            let handle = spawn_simulator(tag, notice_tx);
            self.connector = Some(ConnectorHandle::Simulator(handle));
            self.connector_tag = Some(tag);
            return;
        }

        let paths = match resolve_bridge_paths() {
            Ok(paths) => paths,
            Err(e) => {
                let class = ErrorClass::Configuration;
                self.handle_connector_failure(
                    class,
                    &e,
                    Some(false),
                    Some("connector_unavailable"),
                );
                return;
            }
        };
        match spawn_bridge(&paths, tag, notice_tx) {
            Ok(handle) => {
                handle.send(BridgeCommand::Connect {
                    username: self.session_username.clone(),
                    api_key: self.secrets.euler_api_key.clone(),
                });
                self.connector = Some(ConnectorHandle::Bridge(handle));
                self.connector_tag = Some(tag);
            }
            Err(e) => {
                self.handle_connector_failure(
                    ErrorClass::Configuration,
                    &e,
                    Some(false),
                    Some("spawn_failed"),
                );
            }
        }
    }

    fn teardown_connector(&mut self) {
        // Invalidate messages from the old connector before stopping it.
        self.connector_tag = None;
        if let Some(mut handle) = self.connector.take() {
            handle.stop();
        }
    }

    fn handle_connector(&mut self, notice: ConnectorNotice) {
        if self.connector_tag != Some(notice.tag) {
            return;
        }
        match notice.message {
            ConnectorMessage::Status {
                state,
                room_id,
                detail: _,
            } => match state.as_str() {
                "connected" => self.on_connector_connected(room_id),
                "stream_end" => self.on_stream_ended(),
                "connecting" => {}
                other => {
                    tracing::debug!(state = %other, "ignoring connector status");
                }
            },
            ConnectorMessage::Event(value) => {
                let event = match crate::event::normalize_bridge_event(&value) {
                    Ok(Some(event)) => event,
                    Ok(None) => return,
                    Err(e) => {
                        tracing::warn!(error = %e, "rejected malformed connector event");
                        return;
                    }
                };
                let event = if self.session_mode == "simulator" {
                    let mut event = event;
                    event.source = EventSource::Simulated;
                    event
                } else {
                    event
                };
                self.process_event(event);
            }
            ConnectorMessage::Error {
                message,
                code,
                class,
                retryable,
            } => {
                let class = class
                    .as_deref()
                    .and_then(parse_error_class)
                    .unwrap_or_else(|| classify_error(&message, code.as_deref()));
                self.handle_connector_failure(class, &message, retryable, code.as_deref());
            }
            ConnectorMessage::Exited { code, stderr_tail } => {
                if !self.session_active {
                    return;
                }
                let mut message = match code {
                    Some(c) => format!("live connector stopped unexpectedly (exit code {c})"),
                    None => "live connector stopped unexpectedly".to_string(),
                };
                if !stderr_tail.trim().is_empty() {
                    message.push_str(": ");
                    message.push_str(&truncate_chars(stderr_tail.trim(), 200));
                }
                self.handle_connector_failure(
                    ErrorClass::Network,
                    &message,
                    None,
                    Some("connector_exited"),
                );
            }
        }
    }

    fn on_connector_connected(&mut self, room_id: Option<String>) {
        if matches!(self.connection.state, ConnectionState::Connected) {
            return;
        }
        self.connection.state = ConnectionState::Connected;
        self.connection.detail = None;
        self.connection.error_class = None;
        self.connection.retryable = false;
        self.connection.attempt = 0;
        self.connection.next_retry_ms = None;
        self.connection.connected_since_ms = Some(now_ms());
        self.connection.room_id = room_id;
        self.retry_token = self.retry_token.wrapping_add(1);
        tracing::info!(username = %self.session_username, mode = %self.session_mode, "connector connected");
        let detail = format!("Connected to @{}", self.session_username);
        self.broadcast_connection();
        self.emit_lifecycle(EventKind::Connected, &detail);
        self.broadcast_stats_now();
    }

    fn on_stream_ended(&mut self) {
        if !self.session_active {
            return;
        }
        self.generation = self.generation.wrapping_add(1);
        self.retry_token = self.retry_token.wrapping_add(1);
        self.teardown_connector();
        self.emit_lifecycle(EventKind::StreamEnd, "The TikTok LIVE stream ended");
        self.end_session("stream_end");
        self.connection.state = ConnectionState::Ended;
        self.connection.detail = Some("The LIVE stream ended".into());
        self.connection.error_class = None;
        self.connection.retryable = false;
        self.connection.next_retry_ms = None;
        self.connection.connected_since_ms = None;
        self.connection.room_id = None;
        self.broadcast_connection();
        self.broadcast_stats_now();
        self.send_notice("info", "The TikTok LIVE stream ended.");
    }

    fn handle_retry_timer(&mut self, generation: u32, token: u64) {
        if generation != self.generation
            || token != self.retry_token
            || !self.session_active
            || self.connection.state != ConnectionState::Reconnecting
        {
            return;
        }
        tracing::info!(attempt = self.connection.attempt, "retrying connector");
        self.connection.state = ConnectionState::Connecting;
        self.connection.next_retry_ms = None;
        self.broadcast_connection();
        self.spawn_connector_for_current();
    }

    fn handle_connector_failure(
        &mut self,
        class: ErrorClass,
        message: &str,
        retry_override: Option<bool>,
        code: Option<&str>,
    ) {
        if !self.session_active {
            tracing::debug!(?class, "connector error ignored: no active session");
            return;
        }
        let message = truncate_chars(message.trim(), 300);
        let message = if message.is_empty() {
            "Unknown connector error".to_string()
        } else {
            message
        };
        tracing::warn!(?class, code = code.unwrap_or(""), error = %message, "connector failure");
        self.teardown_connector();

        let retryable = retry_override.unwrap_or_else(|| class.retryable());
        if self.config.auto_reconnect && retryable {
            self.connection.attempt = self.connection.attempt.saturating_add(1);
            let delay = backoff_delay_now(self.connection.attempt, class);
            self.retry_token = self.retry_token.wrapping_add(1);
            let token = self.retry_token;
            let generation = self.generation;
            self.connection.state = ConnectionState::Reconnecting;
            self.connection.error_class = Some(class);
            self.connection.detail = Some(message.clone());
            self.connection.retryable = true;
            self.connection.next_retry_ms = Some(now_ms().saturating_add(delay));
            self.connection.connected_since_ms = None;
            self.connection.room_id = None;
            self.broadcast_connection();
            self.broadcast_stats_now();
            if self.connection.attempt <= 1 || self.connection.attempt % 5 == 0 {
                let secs = (delay + 999) / 1000;
                self.send_notice(
                    "warn",
                    &format!(
                        "Connection problem: {message}. Retrying in {secs}s (attempt {}).",
                        self.connection.attempt
                    ),
                );
            }
            let tx = self.tx.clone();
            tokio::spawn(async move {
                tokio::time::sleep(Duration::from_millis(delay.min(24 * 3600 * 1000))).await;
                let _ = tx.send(Inbound::RetryTimer { generation, token }).await;
            });
            return;
        }

        // Terminal failure for this monitoring run.
        self.generation = self.generation.wrapping_add(1);
        self.retry_token = self.retry_token.wrapping_add(1);
        self.connection.state = ConnectionState::Error;
        self.connection.detail = Some(message.clone());
        self.connection.error_class = Some(class);
        self.connection.retryable = false;
        self.connection.next_retry_ms = None;
        self.connection.connected_since_ms = None;
        self.connection.room_id = None;
        let was_active = self.session_active;
        if was_active {
            self.emit_lifecycle(
                EventKind::Disconnected,
                &format!("Connection failed: {message}"),
            );
            self.end_session(class.as_str());
        }
        self.broadcast_connection();
        self.broadcast_stats_now();
        self.send_notice("error", &format!("Connection failed: {message}"));
    }

    fn emit_lifecycle(&mut self, kind: EventKind, detail: &str) {
        let source = if self.session_mode == "simulator" {
            EventSource::Simulated
        } else {
            EventSource::Real
        };
        let event = LiveEvent::simple(kind, source, detail).sanitized();
        self.process_event(event);
    }

    fn process_event(&mut self, event: LiveEvent) {
        // Duplicate suppression for provider message ids (bounded memory).
        if event.is_dedupable() {
            if self.dedupe_seen.contains(&event.id) {
                tracing::debug!(id = %event.id, "dropping duplicate event");
                return;
            }
            self.dedupe_seen.insert(event.id.clone());
            self.dedupe_order.push_back(event.id.clone());
            while self.dedupe_order.len() > DEDUPE_CAP {
                if let Some(old) = self.dedupe_order.pop_front() {
                    self.dedupe_seen.remove(&old);
                }
            }
        }

        let mut outcome = ApplyOutcome::default();
        if event.kind.is_counted_stat() {
            outcome = self.stats.apply_event(&event);
        }

        if let Some(milestone) = outcome.milestone_reached {
            let mut marker = LiveEvent::simple(
                EventKind::LikeMilestone,
                EventSource::Derived,
                &format!("{milestone} likes reached"),
            )
            .sanitized();
            marker.milestone = Some(milestone);
            marker.total_likes = Some(milestone);
            self.push_recent(marker.clone());
            self.broadcast(&ServerMessage::Event {
                event: marker.clone(),
            });
            if marker.kind.is_persistable() {
                self.db.insert_event(self.session_db_id, marker);
            }
        }

        if event.kind.is_recent_worthy() {
            self.push_recent(event.clone());
            self.broadcast(&ServerMessage::Event {
                event: event.clone(),
            });
            if event.kind.is_persistable() {
                self.db.insert_event(self.session_db_id, event);
            }
        }

        if outcome.stats_changed || outcome.milestone_reached.is_some() {
            self.schedule_stats_broadcast();
        }
    }

    fn push_recent(&mut self, event: LiveEvent) {
        self.recent.push_back(event);
        while self.recent.len() > RECENT_EVENTS_CAP {
            self.recent.pop_front();
        }
    }

    fn end_session(&mut self, reason: &str) {
        let ended_ms = now_ms();
        self.session_active = false;
        let Some(id) = self.session_db_id.take() else {
            return;
        };
        let snap = self
            .stats
            .snapshot(self.started_ms, true, self.config.coin_usd_value);
        let rec = SessionRecord {
            id,
            started_ms: self.started_ms,
            ended_ms: Some(ended_ms),
            username: self.session_username.clone(),
            mode: self.session_mode.clone(),
            end_reason: Some(reason.to_string()),
            peak_viewers: snap.peak_viewers,
            viewers: snap.viewers,
            likes: snap.likes,
            total_followers: snap.total_followers,
            new_followers: snap.new_followers,
            gifts: snap.gifts,
            coins: snap.coins,
            events_processed: snap.events_processed,
            real_events: snap.real_events,
            simulated_events: snap.simulated_events,
        };
        self.db.update_session(rec);
    }

    // ----- updates ---------------------------------------------------------

    fn begin_update_check(&mut self, manual: bool) -> Result<(), String> {
        if self.update_in_progress {
            return Err("An update is already downloading or waiting to install.".into());
        }
        if matches!(self.update.state.as_str(), "checking") {
            return Err("An update check is already running.".into());
        }
        self.update_serial = self.update_serial.wrapping_add(1);
        let serial = self.update_serial;
        self.update.state = "checking".into();
        self.update.error = None;
        self.update.progress = None;
        self.update.mode = None;
        self.update.available_version = None;
        self.update.notes = None;
        self.update.mandatory = false;
        self.update.published_at = None;
        self.update.size_bytes = None;
        let url = self.config.manifest_url();
        self.update.manifest_url = Some(url.clone());
        self.broadcast_update();

        let client = self.http.clone();
        let current = ENGINE_VERSION.to_string();
        let channel = self.config.updates.channel.clone();
        let obs_version = self.args.obs_version.clone();
        let tx = self.tx.clone();
        tokio::spawn(async move {
            let result =
                do_update_check(&client, &url, &current, &channel, obs_version.as_deref()).await;
            let _ = tx
                .send(Inbound::UpdateCheckResult {
                    serial,
                    manual,
                    result,
                })
                .await;
        });
        Ok(())
    }

    fn handle_update_check_result(
        &mut self,
        serial: u64,
        manual: bool,
        result: Result<UpdateOutcome, String>,
    ) {
        if serial != self.update_serial || self.update_in_progress {
            return;
        }
        let checked_at = now_ms();
        self.update.checked_at_ms = Some(checked_at);
        self.update.progress = None;
        self.update.mode = None;
        match result {
            Ok(UpdateOutcome::UpToDate) => {
                self.update.state = "up_to_date".into();
                self.update.available_version = None;
                self.update.notes = None;
                self.update.mandatory = false;
                self.update.published_at = None;
                self.update.size_bytes = None;
                self.update.error = None;
                self.update_manifest = None;
                tracing::info!("update check: up to date");
                if manual {
                    self.send_notice(
                        "info",
                        &format!("TikTok LIVE Dock {ENGINE_VERSION} is up to date."),
                    );
                }
            }
            Ok(UpdateOutcome::Available(manifest)) => {
                self.update.state = "available".into();
                self.update.available_version = Some(manifest.application_version.clone());
                self.update.notes = if manifest.notes.trim().is_empty() {
                    None
                } else {
                    Some(manifest.notes.clone())
                };
                self.update.mandatory = manifest.mandatory;
                self.update.published_at = if manifest.published_at.is_empty() {
                    None
                } else {
                    Some(manifest.published_at.clone())
                };
                self.update.size_bytes = Some(manifest.package.size_bytes);
                self.update.error = None;
                tracing::info!(version = %manifest.application_version, "update available");
                let version = manifest.application_version.clone();
                let mandatory = manifest.mandatory;
                self.update_manifest = Some(*manifest);
                if self.config.updates.notify || manual {
                    let msg = if mandatory {
                        format!("Important update: TikTok LIVE Dock {version} is available. Open Settings → Updates.")
                    } else {
                        format!("TikTok LIVE Dock {version} is available. Open Settings → Updates.")
                    };
                    self.send_notice("info", &msg);
                }
            }
            Err(e) => {
                self.update.state = "failed".into();
                self.update.available_version = None;
                self.update.error = Some(truncate_chars(&e, 300));
                self.update_manifest = None;
                tracing::info!(error = %e, manual, "update check failed");
                if manual {
                    self.send_notice("warn", &format!("Update check failed: {e}"));
                }
            }
        }
        self.broadcast_update();
    }

    fn cmd_download_update(&mut self, args: Value) -> Result<(), String> {
        let action = args
            .get("action")
            .and_then(Value::as_str)
            .unwrap_or("on_exit");
        if action != "now" && action != "on_exit" {
            return Err("action must be 'now' or 'on_exit'".into());
        }
        if self.update_in_progress {
            return Err("An update is already in progress.".into());
        }
        if self.update.state != "available" {
            return Err("No verified update is ready to install.".into());
        }
        let manifest = self
            .update_manifest
            .clone()
            .ok_or_else(|| "No verified update manifest is available.".to_string())?;
        let updater = self.updater_path();
        if !updater.is_file() {
            return Err(format!(
                "Updater component is missing at {}; reinstall TikTok LIVE Dock to repair updates.",
                updater.display()
            ));
        }
        let obs_pid = self.args.obs_pid.unwrap_or(0);
        if obs_pid == 0 {
            return Err("OBS process id is unavailable; cannot schedule an update.".into());
        }
        let plugin_data_dir = self
            .plugin_data_root()
            .ok_or_else(|| "Plugin data directory could not be determined.".to_string())?;
        let obs_root = self
            .obs_root()
            .ok_or_else(|| "OBS installation directory could not be determined.".to_string())?;
        if !obs_root.join("obs-plugins").join("64bit").is_dir() {
            return Err(format!(
                "OBS plugins folder not found under {}; use the installer to update.",
                obs_root.display()
            ));
        }
        if !plugin_data_dir.is_dir() {
            return Err("Plugin data directory does not exist.".into());
        }
        let status_file = self.args.data_dir.join(UPDATE_STATUS_FILE);

        let mut command = tokio::process::Command::new(&updater);
        command
            .arg("--manifest-url")
            .arg(self.config.manifest_url())
            .arg("--current-version")
            .arg(ENGINE_VERSION)
            .arg("--obs-root")
            .arg(&obs_root)
            .arg("--plugin-data-dir")
            .arg(&plugin_data_dir)
            .arg("--status-file")
            .arg(&status_file)
            .arg("--obs-pid")
            .arg(obs_pid.to_string())
            .arg("--mode")
            .arg(if action == "now" {
                "update_now"
            } else {
                "install_on_exit"
            })
            .stdin(std::process::Stdio::null())
            .stdout(std::process::Stdio::null())
            .stderr(std::process::Stdio::null());
        if action == "now" {
            let obs_exe = self
                .args
                .obs_exe
                .clone()
                .filter(|p| p.is_file())
                .ok_or_else(|| {
                    "OBS executable path is unavailable; use 'Install on OBS exit' instead."
                        .to_string()
                })?;
            command
                .arg("--close-obs")
                .arg("--relaunch-obs")
                .arg(obs_exe);
        }
        #[cfg(windows)]
        {
            command.creation_flags(0x0800_0000); // CREATE_NO_WINDOW
        }

        let _ = std::fs::remove_file(&status_file);
        let mut child = match command.spawn() {
            Ok(child) => child,
            Err(e) => {
                let msg = format!("Could not start the updater: {e}");
                self.update.state = "failed".into();
                self.update.error = Some(msg.clone());
                self.broadcast_update();
                return Err(msg);
            }
        };
        tracing::info!(version = %manifest.application_version, action, "updater started");

        self.update_serial = self.update_serial.wrapping_add(1);
        let serial = self.update_serial;
        self.update_in_progress = true;
        self.update.state = "downloading".into();
        self.update.mode = Some(action.to_string());
        self.update.progress = Some(0.0);
        self.update.error = None;
        self.update.available_version = Some(manifest.application_version.clone());
        self.update.mandatory = manifest.mandatory;
        self.update.size_bytes = Some(manifest.package.size_bytes);
        self.update.manifest_url = Some(self.config.manifest_url());
        self.update.notes = if manifest.notes.trim().is_empty() {
            None
        } else {
            Some(manifest.notes.clone())
        };
        self.broadcast_update();

        let tx = self.tx.clone();
        let status_path = status_file.clone();
        tokio::spawn(async move {
            let mut last_text: Option<String> = None;
            loop {
                if let Ok(text) = tokio::fs::read_to_string(&status_path).await {
                    if last_text.as_deref() != Some(text.as_str()) {
                        last_text = Some(text.clone());
                        if let Ok(status) = serde_json::from_str::<UpdateStatus>(&text) {
                            if tx
                                .send(Inbound::UpdateFile { serial, status })
                                .await
                                .is_err()
                            {
                                return;
                            }
                        }
                    }
                }
                match child.try_wait() {
                    Ok(Some(exit)) => {
                        // Final read in case the last status landed just now.
                        if let Ok(text) = tokio::fs::read_to_string(&status_path).await {
                            if last_text.as_deref() != Some(text.as_str()) {
                                if let Ok(status) = serde_json::from_str::<UpdateStatus>(&text) {
                                    let _ = tx.send(Inbound::UpdateFile { serial, status }).await;
                                }
                            }
                        }
                        let _ = tx
                            .send(Inbound::UpdateChildExited {
                                serial,
                                code: exit.code(),
                            })
                            .await;
                        return;
                    }
                    Ok(None) => {}
                    Err(_) => {
                        let _ = tx
                            .send(Inbound::UpdateChildExited { serial, code: None })
                            .await;
                        return;
                    }
                }
                tokio::time::sleep(Duration::from_millis(UPDATE_POLL_INTERVAL_MS)).await;
            }
        });
        Ok(())
    }

    fn handle_update_file(&mut self, serial: u64, mut status: UpdateStatus) {
        if serial != self.update_serial || !self.update_in_progress {
            return;
        }
        if status.current_version.is_empty() {
            status.current_version = ENGINE_VERSION.to_string();
        }
        if status.available_version.is_none() {
            status.available_version = self.update.available_version.clone();
        }
        if status.manifest_url.is_none() {
            status.manifest_url = self.update.manifest_url.clone();
        }
        if status.mode.is_none() {
            status.mode = self.update.mode.clone();
        }
        let state = status.state.clone();
        self.update = status;
        tracing::debug!(state = %state, "update status changed");
        self.broadcast_update();
    }

    fn handle_update_child_exited(&mut self, serial: u64, code: Option<i32>) {
        if serial != self.update_serial || !self.update_in_progress {
            return;
        }
        self.update_in_progress = false;
        self.update.progress = None;
        match self.update.state.as_str() {
            "done" => {
                tracing::info!("updater finished successfully");
                self.broadcast_update();
                self.send_notice("info", "Update installed.");
            }
            "failed" => {
                tracing::warn!(
                    error = self.update.error.as_deref().unwrap_or(""),
                    "updater failed"
                );
                self.broadcast_update();
                let detail = self
                    .update
                    .error
                    .clone()
                    .unwrap_or_else(|| "the updater reported an error".into());
                self.send_notice("error", &format!("Update failed: {detail}"));
            }
            _ => {
                let msg = match code {
                    Some(c) => format!("The updater exited unexpectedly (code {c})."),
                    None => "The updater exited unexpectedly.".to_string(),
                };
                tracing::warn!("{msg}");
                self.update.state = "failed".into();
                self.update.error = Some(msg.clone());
                self.broadcast_update();
                self.send_notice("error", &format!("Update failed: {msg}"));
            }
        }
    }

    // ----- shutdown --------------------------------------------------------

    async fn shutdown(&mut self) {
        self.generation = self.generation.wrapping_add(1);
        self.retry_token = self.retry_token.wrapping_add(1);
        self.teardown_connector();
        if self.session_active {
            self.end_session("engine_shutdown");
        }
        self.clients.clear();
        self.db.shutdown().await;
    }
}

fn parse_error_class(raw: &str) -> Option<ErrorClass> {
    match raw {
        "auth" => Some(ErrorClass::Auth),
        "rate_limited" => Some(ErrorClass::RateLimited),
        "offline" => Some(ErrorClass::Offline),
        "user_not_found" => Some(ErrorClass::UserNotFound),
        "network" => Some(ErrorClass::Network),
        "protocol" => Some(ErrorClass::Protocol),
        "configuration" => Some(ErrorClass::Configuration),
        "unknown" => Some(ErrorClass::Unknown),
        _ => None,
    }
}

async fn do_update_check(
    client: &reqwest::Client,
    manifest_url: &str,
    current_version: &str,
    expected_channel: &str,
    obs_version: Option<&str>,
) -> Result<UpdateOutcome, String> {
    let response = client
        .get(manifest_url)
        .header("Accept", "application/json")
        .send()
        .await
        .map_err(|e| {
            if e.is_timeout() {
                "update server timed out".to_string()
            } else {
                format!("could not reach update server: {e}")
            }
        })?;
    let status = response.status();
    if !status.is_success() {
        return Err(format!("update server returned HTTP {status}"));
    }
    if let Some(len) = response.content_length() {
        if len as usize > tld_update_core::MAX_MANIFEST_BYTES {
            return Err("update manifest is unexpectedly large".into());
        }
    }
    let mut bytes: Vec<u8> = Vec::new();
    let mut response = response;
    while let Some(chunk) = response
        .chunk()
        .await
        .map_err(|e| format!("manifest download failed: {e}"))?
    {
        if bytes.len() + chunk.len() > tld_update_core::MAX_MANIFEST_BYTES {
            return Err("update manifest exceeds the size limit".into());
        }
        bytes.extend_from_slice(&chunk);
    }
    let manifest = tld_update_core::parse_manifest(&bytes)
        .map_err(|e| format!("invalid update manifest: {e}"))?;
    manifest
        .verify_official()
        .map_err(|e| format!("update manifest failed signature verification: {e}"))?;
    if manifest.channel != expected_channel {
        return Err(format!(
            "update manifest channel '{}' does not match configured channel '{expected_channel}'",
            manifest.channel
        ));
    }
    if manifest.platform != "windows" || manifest.architecture != "x64" {
        return Err(format!(
            "update package is for {}/{} but this is windows/x64",
            manifest.platform, manifest.architecture
        ));
    }
    if let (Some(obs_installed), Some(min_obs)) = (obs_version, manifest.min_obs_version.as_deref())
    {
        if let Some(std::cmp::Ordering::Less) =
            tld_update_core::compare_versions(obs_installed, min_obs)
        {
            return Err(format!(
                "TikTok LIVE Dock {} requires OBS {} or newer (this OBS is {})",
                manifest.application_version, min_obs, obs_installed
            ));
        }
    }
    match tld_update_core::compare_versions(&manifest.application_version, current_version) {
        Some(std::cmp::Ordering::Greater) => Ok(UpdateOutcome::Available(Box::new(manifest))),
        Some(_) => Ok(UpdateOutcome::UpToDate),
        None => Err(format!(
            "cannot compare version '{}' with installed version '{current_version}'",
            manifest.application_version
        )),
    }
}

// ---------------------------------------------------------------------------
// Parent process watcher
// ---------------------------------------------------------------------------

#[cfg(windows)]
fn wait_for_process_exit(pid: u32) -> bool {
    use windows_sys::Win32::Foundation::{CloseHandle, WAIT_OBJECT_0};
    use windows_sys::Win32::System::Threading::{
        OpenProcess, WaitForSingleObject, PROCESS_SYNCHRONIZE,
    };
    const INFINITE: u32 = 0xFFFF_FFFF;
    if pid == 0 {
        return false;
    }
    let handle = unsafe { OpenProcess(PROCESS_SYNCHRONIZE, 0, pid) };
    if handle.is_null() {
        // If the process is already gone there is nothing to wait for; access
        // denied is treated as "cannot monitor" rather than killing the engine.
        return unsafe { windows_sys::Win32::Foundation::GetLastError() } == 87;
    }
    let result = unsafe { WaitForSingleObject(handle, INFINITE) };
    unsafe { CloseHandle(handle) };
    result == WAIT_OBJECT_0
}

#[cfg(not(windows))]
fn wait_for_process_exit(pid: u32) -> bool {
    if pid == 0 {
        return false;
    }
    let proc_path = format!("/proc/{pid}");
    // Polling /proc is only used on non-Windows builds, which are not yet a
    // shipped target; Windows uses a blocking wait on the process handle.
    loop {
        if !Path::new(&proc_path).exists() {
            return true;
        }
        std::thread::sleep(Duration::from_millis(500));
    }
}

// ---------------------------------------------------------------------------
// Single-instance guard (Windows named mutex; Unix lock file)
// ---------------------------------------------------------------------------

pub struct InstanceGuard {
    #[cfg(windows)]
    handle: isize,
    #[cfg(unix)]
    lock_path: PathBuf,
}

pub fn acquire_instance(pipe_name: &str) -> Result<InstanceGuard, String> {
    #[cfg(windows)]
    {
        use windows_sys::Win32::Foundation::{CloseHandle, GetLastError, ERROR_ALREADY_EXISTS};
        use windows_sys::Win32::System::Threading::CreateMutexW;
        let name = format!(
            "Local\\TikTokLIVEDockEngine-v4-{:08x}",
            crate::util::fnv1a32(pipe_name.as_bytes())
        );
        let wide: Vec<u16> = name.encode_utf16().chain(std::iter::once(0)).collect();
        let handle = unsafe { CreateMutexW(std::ptr::null(), 1, wide.as_ptr()) };
        if handle.is_null() {
            return Err("could not create single-instance mutex".into());
        }
        let already = unsafe { GetLastError() } == ERROR_ALREADY_EXISTS;
        if already {
            unsafe { CloseHandle(handle) };
            return Err("ALREADY_RUNNING".into());
        }
        Ok(InstanceGuard {
            handle: handle as isize,
        })
    }
    #[cfg(not(windows))]
    {
        let _ = pipe_name;
        // Unix: use a lock file created exclusively. Stale locks after a crash
        // are not cleaned automatically on this future platform; Windows is
        // the supported target and uses a kernel mutex that disappears with
        // the process.
        let path = default_data_dir().join("engine.lock");
        let _ = std::fs::create_dir_all(default_data_dir());
        match std::fs::OpenOptions::new()
            .write(true)
            .create_new(true)
            .open(&path)
        {
            Ok(mut file) => {
                use std::io::Write;
                let _ = write!(file, "{}", std::process::id());
                Ok(InstanceGuard { lock_path: path })
            }
            Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
                Err("ALREADY_RUNNING".into())
            }
            Err(e) => Err(format!("could not create instance lock: {e}")),
        }
    }
}

impl Drop for InstanceGuard {
    fn drop(&mut self) {
        #[cfg(windows)]
        unsafe {
            windows_sys::Win32::Foundation::CloseHandle(self.handle as _);
        }
        #[cfg(unix)]
        {
            let _ = std::fs::remove_file(&self.lock_path);
        }
    }
}

// Marker for code that is referenced only in tests / future features.
#[allow(dead_code)]
fn _keep_imports() {
    let _ = CONFIG_FILE;
    let _ = SECRETS_FILE;
    let _ = DEFAULT_COIN_USD_VALUE;
    let _ = UPDATE_CHANNEL_PATH;
    let _: Option<SessionSummary> = None;
    let _: Option<RetentionConfig> = None;
}
