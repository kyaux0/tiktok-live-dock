//! SQLite persistence with a versioned schema and a batched writer task.
//!
//! The async engine never touches SQLite directly. It sends commands over a
//! bounded channel to a dedicated blocking writer task which coalesces event
//! inserts into short transactions, keeping disk activity and lock contention
//! low during event bursts.

use crate::config::RetentionConfig;
use crate::event::LiveEvent;
use crate::protocol::SessionSummary;
use rusqlite::{params, Connection};
use std::path::Path;
use std::time::Duration;
use tokio::sync::{mpsc, oneshot};

pub const SCHEMA_VERSION: i32 = 1;
const WRITER_QUEUE_CAPACITY: usize = 2048;
const MAX_BATCH: usize = 200;
const FLUSH_INTERVAL_MS: u64 = 250;

#[derive(Debug, thiserror::Error)]
pub enum DbError {
    #[error("sqlite error: {0}")]
    Sqlite(#[from] rusqlite::Error),
    #[error("i/o error: {0}")]
    Io(#[from] std::io::Error),
    #[error("database schema version {found} is newer than this engine supports ({supported})")]
    SchemaTooNew { found: i32, supported: i32 },
}

#[derive(Debug, Clone, PartialEq, Eq, Default)]
pub struct SessionRecord {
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

pub struct Database {
    conn: Connection,
}

impl Database {
    pub fn open(path: &Path) -> Result<Self, DbError> {
        if let Some(parent) = path.parent() {
            std::fs::create_dir_all(parent)?;
        }
        let conn = Connection::open(path)?;
        let mut db = Self { conn };
        db.configure()?;
        db.migrate()?;
        Ok(db)
    }

    /// Open a private in-memory database (used as a fallback when the
    /// on-disk database cannot be opened, and by unit tests).
    pub fn open_in_memory() -> Result<Self, DbError> {
        let conn = Connection::open_in_memory()?;
        let mut db = Self { conn };
        db.configure()?;
        db.migrate()?;
        Ok(db)
    }

    fn configure(&mut self) -> Result<(), DbError> {
        self.conn.busy_timeout(Duration::from_millis(5000))?;
        // WAL is a no-op for in-memory databases; ignore its result there.
        let _ = self.conn.pragma_update(None, "journal_mode", "WAL");
        self.conn.pragma_update(None, "synchronous", "NORMAL")?;
        self.conn.pragma_update(None, "foreign_keys", "ON")?;
        Ok(())
    }

    fn migrate(&mut self) -> Result<(), DbError> {
        let current: i32 = self
            .conn
            .query_row("PRAGMA user_version", [], |row| row.get(0))?;
        if current > SCHEMA_VERSION {
            return Err(DbError::SchemaTooNew {
                found: current,
                supported: SCHEMA_VERSION,
            });
        }
        if current < 1 {
            let tx = self.conn.transaction()?;
            tx.execute_batch(
                r#"
                CREATE TABLE IF NOT EXISTS sessions (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    started_ms INTEGER NOT NULL,
                    ended_ms INTEGER,
                    username TEXT NOT NULL DEFAULT '',
                    mode TEXT NOT NULL DEFAULT 'live',
                    end_reason TEXT,
                    peak_viewers INTEGER NOT NULL DEFAULT 0,
                    viewers INTEGER NOT NULL DEFAULT 0,
                    likes INTEGER NOT NULL DEFAULT 0,
                    total_followers INTEGER,
                    new_followers INTEGER NOT NULL DEFAULT 0,
                    gifts INTEGER NOT NULL DEFAULT 0,
                    coins INTEGER NOT NULL DEFAULT 0,
                    events_processed INTEGER NOT NULL DEFAULT 0,
                    real_events INTEGER NOT NULL DEFAULT 0,
                    simulated_events INTEGER NOT NULL DEFAULT 0
                );
                CREATE INDEX IF NOT EXISTS idx_sessions_started ON sessions(started_ms DESC);

                CREATE TABLE IF NOT EXISTS events (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    session_id INTEGER,
                    event_id TEXT NOT NULL,
                    kind TEXT NOT NULL,
                    source TEXT NOT NULL,
                    timestamp_ms INTEGER NOT NULL,
                    user_id TEXT,
                    nickname TEXT,
                    text TEXT,
                    gift_name TEXT,
                    gift_id TEXT,
                    repeat_count INTEGER,
                    diamond_count INTEGER,
                    counted_amount INTEGER,
                    coins INTEGER,
                    like_count INTEGER,
                    total_likes INTEGER,
                    viewer_count INTEGER,
                    milestone INTEGER,
                    detail TEXT
                );
                CREATE INDEX IF NOT EXISTS idx_events_session ON events(session_id, id);
                CREATE INDEX IF NOT EXISTS idx_events_ts ON events(timestamp_ms);
                "#,
            )?;
            tx.pragma_update(None, "user_version", 1)?;
            tx.commit()?;
        }
        Ok(())
    }

    pub fn schema_version(&self) -> Result<i32, DbError> {
        Ok(self
            .conn
            .query_row("PRAGMA user_version", [], |row| row.get(0))?)
    }

    pub fn create_session(
        &mut self,
        started_ms: u64,
        username: &str,
        mode: &str,
    ) -> Result<i64, DbError> {
        self.conn.execute(
            "INSERT INTO sessions (started_ms, username, mode) VALUES (?1, ?2, ?3)",
            params![started_ms as i64, username, mode],
        )?;
        Ok(self.conn.last_insert_rowid())
    }

    pub fn update_session(&mut self, rec: &SessionRecord) -> Result<(), DbError> {
        self.conn.execute(
            "UPDATE sessions SET ended_ms = ?2, end_reason = ?3, peak_viewers = ?4, viewers = ?5,
                 likes = ?6, total_followers = ?7, new_followers = ?8, gifts = ?9, coins = ?10,
                 events_processed = ?11, real_events = ?12, simulated_events = ?13,
                 username = ?14, mode = ?15
             WHERE id = ?1",
            params![
                rec.id,
                rec.ended_ms.map(|v| v as i64),
                rec.end_reason,
                rec.peak_viewers as i64,
                rec.viewers as i64,
                rec.likes as i64,
                rec.total_followers.map(|v| v as i64),
                rec.new_followers as i64,
                rec.gifts as i64,
                rec.coins as i64,
                rec.events_processed as i64,
                rec.real_events as i64,
                rec.simulated_events as i64,
                rec.username,
                rec.mode,
            ],
        )?;
        Ok(())
    }

    pub fn insert_events_batch(
        &mut self,
        session_id: Option<i64>,
        events: &[LiveEvent],
    ) -> Result<usize, DbError> {
        if events.is_empty() {
            return Ok(0);
        }
        let tx = self.conn.transaction()?;
        {
            let mut stmt = tx.prepare_cached(
                "INSERT INTO events (session_id, event_id, kind, source, timestamp_ms, user_id, nickname,
                    text, gift_name, gift_id, repeat_count, diamond_count, counted_amount, coins,
                    like_count, total_likes, viewer_count, milestone, detail)
                 VALUES (?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,?18,?19)",
            )?;
            for e in events {
                let g = e.gift.as_ref();
                stmt.execute(params![
                    session_id,
                    e.id,
                    e.kind.as_str(),
                    source_str(e.source),
                    e.timestamp_ms as i64,
                    e.user.as_ref().map(|u| u.id.as_str()),
                    e.user.as_ref().map(|u| u.nickname.as_str()),
                    e.text.as_deref(),
                    g.map(|g| g.name.as_str()),
                    g.map(|g| g.id.as_str()),
                    g.map(|g| g.repeat_count as i64),
                    g.map(|g| g.diamond_count as i64),
                    g.map(|g| g.counted_amount as i64),
                    g.map(|g| g.coins as i64),
                    e.like_count.map(|v| v as i64),
                    e.total_likes.map(|v| v as i64),
                    e.viewer_count.map(|v| v as i64),
                    e.milestone.map(|v| v as i64),
                    e.detail.as_deref(),
                ])?;
            }
        }
        tx.commit()?;
        Ok(events.len())
    }

    pub fn count_events(&self) -> Result<u64, DbError> {
        Ok(self
            .conn
            .query_row("SELECT COUNT(*) FROM events", [], |row| {
                row.get::<_, i64>(0)
            })? as u64)
    }

    pub fn list_sessions(&self, limit: u32) -> Result<Vec<SessionSummary>, DbError> {
        let limit = limit.clamp(1, 100) as i64;
        let mut stmt = self.conn.prepare(
            "SELECT id, started_ms, ended_ms, username, mode, end_reason, peak_viewers, viewers, likes,
                    total_followers, new_followers, gifts, coins, events_processed, real_events, simulated_events
             FROM sessions ORDER BY started_ms DESC, id DESC LIMIT ?1",
        )?;
        let rows = stmt.query_map([limit], |row| {
            Ok(SessionSummary {
                id: row.get(0)?,
                started_ms: row.get::<_, i64>(1)? as u64,
                ended_ms: row.get::<_, Option<i64>>(2)?.map(|v| v as u64),
                username: row.get(3)?,
                mode: row.get(4)?,
                end_reason: row.get(5)?,
                peak_viewers: row.get::<_, i64>(6)? as u64,
                viewers: row.get::<_, i64>(7)? as u64,
                likes: row.get::<_, i64>(8)? as u64,
                total_followers: row.get::<_, Option<i64>>(9)?.map(|v| v as u64),
                new_followers: row.get::<_, i64>(10)? as u64,
                gifts: row.get::<_, i64>(11)? as u64,
                coins: row.get::<_, i64>(12)? as u64,
                events_processed: row.get::<_, i64>(13)? as u64,
                real_events: row.get::<_, i64>(14)? as u64,
                simulated_events: row.get::<_, i64>(15)? as u64,
            })
        })?;
        let mut out = Vec::new();
        for row in rows {
            out.push(row?);
        }
        Ok(out)
    }

    /// Close sessions left open by a previous engine that exited without
    /// finalizing (crash, power loss). Their stored per-event rows remain.
    pub fn close_open_sessions(&mut self, ended_ms: u64, reason: &str) -> Result<usize, DbError> {
        Ok(self.conn.execute(
            "UPDATE sessions SET ended_ms = ?1, end_reason = ?2 WHERE ended_ms IS NULL",
            params![ended_ms as i64, reason],
        )?)
    }

    pub fn clear_events(&mut self) -> Result<usize, DbError> {
        Ok(self.conn.execute("DELETE FROM events", [])?)
    }

    pub fn clear_sessions(&mut self, keep_session_id: Option<i64>) -> Result<usize, DbError> {
        match keep_session_id {
            Some(id) => Ok(self
                .conn
                .execute("DELETE FROM sessions WHERE id != ?1", [id])?),
            None => Ok(self.conn.execute("DELETE FROM sessions", [])?),
        }
    }

    /// Enforce retention: delete events older than the retention window,
    /// trim the oldest rows above the row budget, and drop old sessions.
    pub fn prune(&mut self, retention: &RetentionConfig, now_ms: u64) -> Result<(), DbError> {
        let event_cutoff =
            now_ms.saturating_sub(retention.event_retention_days as u64 * 86_400_000);
        let tx = self.conn.transaction()?;
        tx.execute(
            "DELETE FROM events WHERE timestamp_ms < ?1",
            [event_cutoff as i64],
        )?;
        tx.execute(
            "DELETE FROM events WHERE id NOT IN (SELECT id FROM events ORDER BY id DESC LIMIT ?1)",
            [retention.max_stored_events as i64],
        )?;
        let session_cutoff =
            now_ms.saturating_sub(retention.session_retention_days as u64 * 86_400_000);
        tx.execute(
            "DELETE FROM sessions WHERE ended_ms IS NOT NULL AND ended_ms < ?1",
            [session_cutoff as i64],
        )?;
        tx.commit()?;
        Ok(())
    }
}

fn source_str(s: crate::event::EventSource) -> &'static str {
    use crate::event::EventSource::*;
    match s {
        Real => "real",
        Simulated => "simulated",
        Derived => "derived",
    }
}

// ---------------------------------------------------------------------------
// Async handle + writer task
// ---------------------------------------------------------------------------

enum DbCmd {
    CreateSession {
        started_ms: u64,
        username: String,
        mode: String,
        reply: oneshot::Sender<Result<i64, String>>,
    },
    UpdateSession(SessionRecord),
    InsertEvent {
        session_id: Option<i64>,
        event: Box<LiveEvent>,
    },
    Prune {
        retention: RetentionConfig,
        now_ms: u64,
    },
    Clear {
        what: ClearWhat,
        keep_session_id: Option<i64>,
        reply: oneshot::Sender<Result<(), String>>,
    },
    ListSessions {
        limit: u32,
        reply: oneshot::Sender<Result<Vec<SessionSummary>, String>>,
    },
    Shutdown {
        reply: oneshot::Sender<()>,
    },
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum ClearWhat {
    Events,
    Sessions,
    All,
}

#[derive(Clone)]
pub struct DbHandle {
    tx: mpsc::Sender<DbCmd>,
}

impl DbHandle {
    pub fn spawn(db: Database) -> (DbHandle, tokio::task::JoinHandle<()>) {
        let (tx, rx) = mpsc::channel(WRITER_QUEUE_CAPACITY);
        let join = tokio::spawn(writer_loop(db, rx));
        (DbHandle { tx }, join)
    }

    pub async fn create_session(
        &self,
        started_ms: u64,
        username: &str,
        mode: &str,
    ) -> Result<i64, String> {
        let (reply, rx) = oneshot::channel();
        self.tx
            .send(DbCmd::CreateSession {
                started_ms,
                username: username.to_string(),
                mode: mode.to_string(),
                reply,
            })
            .await
            .map_err(|_| "database writer stopped".to_string())?;
        rx.await
            .map_err(|_| "database writer stopped".to_string())?
    }

    pub fn update_session(&self, rec: SessionRecord) {
        let _ = self.tx.try_send(DbCmd::UpdateSession(rec));
    }

    pub fn insert_event(&self, session_id: Option<i64>, event: LiveEvent) {
        let _ = self.tx.try_send(DbCmd::InsertEvent {
            session_id,
            event: Box::new(event),
        });
    }

    pub fn prune(&self, retention: RetentionConfig, now_ms: u64) {
        let _ = self.tx.try_send(DbCmd::Prune { retention, now_ms });
    }

    pub async fn clear(&self, what: ClearWhat, keep_session_id: Option<i64>) -> Result<(), String> {
        let (reply, rx) = oneshot::channel();
        self.tx
            .send(DbCmd::Clear {
                what,
                keep_session_id,
                reply,
            })
            .await
            .map_err(|_| "database writer stopped".to_string())?;
        rx.await
            .map_err(|_| "database writer stopped".to_string())?
    }

    pub async fn list_sessions(&self, limit: u32) -> Result<Vec<SessionSummary>, String> {
        let (reply, rx) = oneshot::channel();
        self.tx
            .send(DbCmd::ListSessions { limit, reply })
            .await
            .map_err(|_| "database writer stopped".to_string())?;
        rx.await
            .map_err(|_| "database writer stopped".to_string())?
    }

    pub async fn shutdown(&self) {
        let (reply, rx) = oneshot::channel();
        if self.tx.send(DbCmd::Shutdown { reply }).await.is_ok() {
            let _ = rx.await;
        }
    }
}

async fn writer_loop(mut db: Database, mut rx: mpsc::Receiver<DbCmd>) {
    let mut pending: Vec<(Option<i64>, LiveEvent)> = Vec::with_capacity(MAX_BATCH);
    let mut interval = tokio::time::interval(Duration::from_millis(FLUSH_INTERVAL_MS));
    interval.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);

    fn flush(db: &mut Database, pending: &mut Vec<(Option<i64>, LiveEvent)>) {
        if pending.is_empty() {
            return;
        }
        // Group consecutive events with the same session id (almost always one group).
        let mut idx = 0;
        while idx < pending.len() {
            let sid = pending[idx].0;
            let mut end = idx + 1;
            while end < pending.len() && pending[end].0 == sid {
                end += 1;
            }
            let batch: Vec<LiveEvent> = pending[idx..end].iter().map(|(_, e)| e.clone()).collect();
            if let Err(e) = db.insert_events_batch(sid, &batch) {
                tracing::warn!(error = %e, count = batch.len(), "failed to persist events batch");
            }
            idx = end;
        }
        pending.clear();
    }

    loop {
        tokio::select! {
            biased;
            cmd = rx.recv() => {
                let Some(cmd) = cmd else { break; };
                match cmd {
                    DbCmd::InsertEvent { session_id, event } => {
                        pending.push((session_id, *event));
                        if pending.len() >= MAX_BATCH {
                            flush(&mut db, &mut pending);
                        }
                    }
                    DbCmd::UpdateSession(rec) => {
                        if let Err(e) = db.update_session(&rec) {
                            tracing::warn!(error = %e, "failed to update session row");
                        }
                    }
                    DbCmd::CreateSession { started_ms, username, mode, reply } => {
                        let _ = reply.send(db.create_session(started_ms, &username, &mode).map_err(|e| e.to_string()));
                    }
                    DbCmd::Prune { retention, now_ms } => {
                        if let Err(e) = db.prune(&retention, now_ms) {
                            tracing::warn!(error = %e, "failed to prune history");
                        }
                    }
                    DbCmd::Clear { what, keep_session_id, reply } => {
                        flush(&mut db, &mut pending);
                        let res = match what {
                            ClearWhat::Events => db.clear_events().map(|_| ()),
                            ClearWhat::Sessions => db.clear_sessions(keep_session_id).map(|_| ()),
                            ClearWhat::All => db.clear_events().and_then(|_| db.clear_sessions(keep_session_id)).map(|_| ()),
                        }.map_err(|e| e.to_string());
                        let _ = reply.send(res);
                    }
                    DbCmd::ListSessions { limit, reply } => {
                        flush(&mut db, &mut pending);
                        let _ = reply.send(db.list_sessions(limit).map_err(|e| e.to_string()));
                    }
                    DbCmd::Shutdown { reply } => {
                        flush(&mut db, &mut pending);
                        let _ = reply.send(());
                        return;
                    }
                }
            }
            _ = interval.tick() => {
                flush(&mut db, &mut pending);
            }
        }
    }
    flush(&mut db, &mut pending);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::config::RetentionConfig;
    use crate::event::{EventKind, EventSource, EventUser, GiftInfo, LiveEvent};

    fn event(kind: EventKind, ts: u64) -> LiveEvent {
        let mut e = LiveEvent::simple(kind, EventSource::Real, "test");
        e.timestamp_ms = ts;
        e.id = format!("m:{kind:?}:{ts}");
        e.user = Some(EventUser {
            id: "1".into(),
            nickname: "A".into(),
        });
        e
    }

    #[test]
    fn migration_sets_schema_version_and_is_idempotent() {
        let mut db = Database::open_in_memory().unwrap();
        assert_eq!(db.schema_version().unwrap(), SCHEMA_VERSION);
        let id = db.create_session(1000, "alice", "live").unwrap();
        assert!(id > 0);
        db.migrate().unwrap();
    }

    #[test]
    fn rejects_newer_schema_versions() {
        let dir = std::env::temp_dir().join(format!("tld-db-newer-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("tld.db");
        {
            let conn = Connection::open(&path).unwrap();
            conn.pragma_update(None, "user_version", 99).unwrap();
        }
        let err = Database::open(&path).err().unwrap();
        assert!(matches!(err, DbError::SchemaTooNew { found: 99, .. }));
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn session_update_and_listing() {
        let mut db = Database::open_in_memory().unwrap();
        let id = db.create_session(1000, "alice", "live").unwrap();
        let mut rec = SessionRecord {
            id,
            started_ms: 1000,
            ended_ms: Some(5000),
            username: "alice".into(),
            mode: "live".into(),
            end_reason: Some("user_disconnect".into()),
            peak_viewers: 10,
            viewers: 4,
            likes: 99,
            total_followers: Some(123),
            new_followers: 2,
            gifts: 5,
            coins: 50,
            events_processed: 42,
            real_events: 42,
            simulated_events: 0,
        };
        db.update_session(&rec).unwrap();
        db.create_session(6000, "bob", "simulator").unwrap();
        let list = db.list_sessions(10).unwrap();
        assert_eq!(list.len(), 2);
        assert_eq!(list[0].username, "bob");
        assert_eq!(list[0].ended_ms, None);
        assert_eq!(
            list[1],
            SessionSummary {
                id,
                started_ms: 1000,
                ended_ms: Some(5000),
                username: "alice".into(),
                mode: "live".into(),
                end_reason: Some("user_disconnect".into()),
                peak_viewers: 10,
                viewers: 4,
                likes: 99,
                total_followers: Some(123),
                new_followers: 2,
                gifts: 5,
                coins: 50,
                events_processed: 42,
                real_events: 42,
                simulated_events: 0,
            }
        );
        rec.ended_ms = None;
        db.update_session(&rec).unwrap();
    }

    #[test]
    fn events_are_stored_with_gift_fields() {
        let mut db = Database::open_in_memory().unwrap();
        let mut gift = event(EventKind::Gift, 2000);
        gift.gift = Some(GiftInfo {
            id: "5655".into(),
            name: "Rose".into(),
            repeat_count: 3,
            diamond_count: 1,
            counted_amount: 3,
            coins: 3,
            streakable: true,
            repeat_end: true,
        });
        let batch = vec![event(EventKind::Comment, 1000), gift];
        assert_eq!(db.insert_events_batch(Some(1), &batch).unwrap(), 2);
        assert_eq!(db.count_events().unwrap(), 2);
        let (name, coins): (String, i64) = db
            .conn
            .query_row(
                "SELECT gift_name, coins FROM events WHERE kind = 'gift'",
                [],
                |r| Ok((r.get(0)?, r.get(1)?)),
            )
            .unwrap();
        assert_eq!(name, "Rose");
        assert_eq!(coins, 3);
    }

    #[test]
    fn prune_enforces_days_and_row_budget_and_keeps_active_sessions() {
        let mut db = Database::open_in_memory().unwrap();
        let now = 300 * 86_400_000u64;
        // 5 recent events + 2 old ones.
        let events: Vec<LiveEvent> = (0..7)
            .map(|i| event(EventKind::Comment, if i < 2 { 1 } else { now - 1000 + i }))
            .collect();
        db.insert_events_batch(None, &events).unwrap();
        let ended = db
            .create_session(now - 200 * 86_400_000, "old", "live")
            .unwrap();
        let active = db
            .create_session(now - 200 * 86_400_000, "active", "live")
            .unwrap();
        db.update_session(&SessionRecord {
            id: ended,
            ended_ms: Some(now - 190 * 86_400_000),
            ..Default::default()
        })
        .unwrap();
        assert_eq!(db.count_events().unwrap(), 7);

        let retention = RetentionConfig {
            event_retention_days: 30,
            max_stored_events: 4,
            session_retention_days: 180,
        };
        db.prune(&retention, now).unwrap();
        assert_eq!(db.count_events().unwrap(), 4);
        let sessions = db.list_sessions(10).unwrap();
        assert_eq!(sessions.len(), 1);
        assert_eq!(sessions[0].id, active);
        // Old events are always gone.
        let old_count: i64 = db
            .conn
            .query_row(
                "SELECT COUNT(*) FROM events WHERE timestamp_ms = 1",
                [],
                |r| r.get(0),
            )
            .unwrap();
        assert_eq!(old_count, 0);
    }

    #[test]
    fn clear_history_respects_keep_session() {
        let mut db = Database::open_in_memory().unwrap();
        let a = db.create_session(1, "a", "live").unwrap();
        let b = db.create_session(2, "b", "live").unwrap();
        db.insert_events_batch(Some(a), &[event(EventKind::Comment, 3)])
            .unwrap();
        db.clear_events().unwrap();
        assert_eq!(db.count_events().unwrap(), 0);
        db.clear_sessions(Some(b)).unwrap();
        let list = db.list_sessions(10).unwrap();
        assert_eq!(list.len(), 1);
        assert_eq!(list[0].id, b);
    }

    #[tokio::test]
    async fn async_writer_batches_orders_and_shuts_down_cleanly() {
        let dir = std::env::temp_dir().join(format!("tld-db-async-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        let db = Database::open(&dir.join("tld.db")).unwrap();
        let (handle, join) = DbHandle::spawn(db);
        let sid = handle
            .create_session(1000, "alice", "simulator")
            .await
            .unwrap();
        for i in 0..250u64 {
            handle.insert_event(Some(sid), event(EventKind::Comment, 1000 + i));
        }
        handle.update_session(SessionRecord {
            id: sid,
            ended_ms: Some(2000),
            end_reason: Some("done".into()),
            ..Default::default()
        });
        let sessions = handle.list_sessions(5).await.unwrap();
        assert_eq!(sessions.len(), 1);
        assert_eq!(sessions[0].ended_ms, Some(2000));
        handle.clear(ClearWhat::Events, Some(sid)).await.unwrap();
        handle.shutdown().await;
        join.await.unwrap();
        // Reopen to confirm data reached disk.
        let db = Database::open(&dir.join("tld.db")).unwrap();
        assert_eq!(db.count_events().unwrap(), 0);
        assert_eq!(
            db.list_sessions(5).unwrap()[0].end_reason.as_deref(),
            Some("done")
        );
        let _ = std::fs::remove_dir_all(&dir);
    }
}
