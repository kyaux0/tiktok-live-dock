//! Strongly typed normalized LIVE event model.
//!
//! Both the live connector bridge and the built-in simulator funnel their
//! data through `normalize_bridge_event` / constructors in this module, so the
//! rest of the engine only ever sees one validated representation.

use crate::util::{fnv1a32, now_ms, truncate_chars};
use serde::{Deserialize, Serialize};
use serde_json::Value;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EventKind {
    Comment,
    Gift,
    Like,
    Follow,
    Join,
    FanClub,
    Share,
    ViewerStats,
    LikeMilestone,
    Connected,
    Disconnected,
    StreamEnd,
    SessionStart,
    SessionEnd,
    System,
}

impl EventKind {
    pub fn as_str(&self) -> &'static str {
        match self {
            EventKind::Comment => "comment",
            EventKind::Gift => "gift",
            EventKind::Like => "like",
            EventKind::Follow => "follow",
            EventKind::Join => "join",
            EventKind::FanClub => "fan_club",
            EventKind::Share => "share",
            EventKind::ViewerStats => "viewer_stats",
            EventKind::LikeMilestone => "like_milestone",
            EventKind::Connected => "connected",
            EventKind::Disconnected => "disconnected",
            EventKind::StreamEnd => "stream_end",
            EventKind::SessionStart => "session_start",
            EventKind::SessionEnd => "session_end",
            EventKind::System => "system",
        }
    }

    /// High-volume bookkeeping and lifecycle events are counted in memory but
    /// not written to the event history table (keeps disk writes bounded and
    /// stops synthetic/connected noise filling the Activity feed history).
    pub fn is_persistable(&self) -> bool {
        matches!(
            self,
            EventKind::Comment
                | EventKind::Gift
                | EventKind::Follow
                | EventKind::Join
                | EventKind::FanClub
                | EventKind::Share
                | EventKind::LikeMilestone
                | EventKind::Connected
                | EventKind::Disconnected
                | EventKind::StreamEnd
        )
    }

    /// Events that contribute to the counters (as opposed to notifications
    /// and derived milestone markers).
    pub fn is_counted_stat(&self) -> bool {
        matches!(
            self,
            EventKind::Comment
                | EventKind::Gift
                | EventKind::Like
                | EventKind::Follow
                | EventKind::Join
                | EventKind::FanClub
                | EventKind::Share
                | EventKind::ViewerStats
        )
    }

    /// Events kept in the bounded recent-events ring and pushed to the
    /// Activity/Alerts docks. High-volume Like and ViewerStats ticks are
    /// folded into Stats frames instead of flooding the UI.
    pub fn is_recent_worthy(&self) -> bool {
        matches!(
            self,
            EventKind::Comment
                | EventKind::Gift
                | EventKind::Follow
                | EventKind::Join
                | EventKind::FanClub
                | EventKind::Share
                | EventKind::LikeMilestone
                | EventKind::Connected
                | EventKind::Disconnected
                | EventKind::StreamEnd
        )
    }

    /// Events that are mirrored to the Alerts dock.
    pub fn is_alert_kind(&self) -> bool {
        matches!(
            self,
            EventKind::Comment
                | EventKind::Gift
                | EventKind::Follow
                | EventKind::Join
                | EventKind::FanClub
                | EventKind::Share
                | EventKind::LikeMilestone
        )
    }
}

/// Provenance flag: real TikTok data must never be confused with simulated
/// or derived data.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EventSource {
    Real,
    Simulated,
    Derived,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct EventUser {
    pub id: String,
    pub nickname: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct GiftInfo {
    pub id: String,
    pub name: String,
    /// Units sent in this event (e.g. 5 roses).
    pub repeat_count: u32,
    /// Diamonds per single unit.
    pub diamond_count: u64,
    /// Units newly counted by this event (0 while a streak gift is in progress).
    pub counted_amount: u32,
    /// Coins (diamonds) newly counted by this event.
    pub coins: u64,
    pub streakable: bool,
    pub repeat_end: bool,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct LiveEvent {
    pub id: String,
    pub kind: EventKind,
    pub timestamp_ms: u64,
    pub source: EventSource,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub user: Option<EventUser>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub text: Option<String>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub gift: Option<GiftInfo>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub like_count: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub total_likes: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub viewer_count: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub total_followers: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub milestone: Option<u64>,
    #[serde(default, skip_serializing_if = "Option::is_none")]
    pub detail: Option<String>,
}

impl LiveEvent {
    pub fn simple(kind: EventKind, source: EventSource, detail: impl Into<String>) -> Self {
        let timestamp_ms = now_ms();
        let detail = detail.into();
        Self {
            id: format!("e:{:08x}:{}", fnv1a32(detail.as_bytes()), timestamp_ms),
            kind,
            timestamp_ms,
            source,
            user: None,
            text: None,
            gift: None,
            like_count: None,
            total_likes: None,
            viewer_count: None,
            total_followers: None,
            milestone: None,
            detail: Some(detail),
        }
    }

    /// Only connector message events carry a provider id (`m:` prefix) and
    /// participate in duplicate suppression.
    pub fn is_dedupable(&self) -> bool {
        self.id.starts_with("m:")
    }

    /// Enforce bounds on every externally-derived field.
    pub fn sanitized(mut self) -> Self {
        if self.id.is_empty() || self.id.len() > 160 {
            self.id = format!(
                "e:{:08x}:{}",
                fnv1a32(self.kind.as_str().as_bytes()),
                self.timestamp_ms
            );
        }
        if let Some(user) = self.user.as_mut() {
            user.id = truncate_chars(&user.id, 64);
            user.nickname = truncate_chars(user.nickname.trim(), 64);
            if user.nickname.is_empty() {
                user.nickname = "unknown".into();
            }
        }
        self.text = self
            .text
            .take()
            .map(|t| truncate_chars(t.trim(), 500))
            .filter(|t| !t.is_empty());
        if let Some(gift) = self.gift.as_mut() {
            gift.id = truncate_chars(&gift.id, 32);
            gift.name = truncate_chars(gift.name.trim(), 80);
            if gift.name.is_empty() {
                gift.name = "Gift".into();
            }
            gift.repeat_count = gift.repeat_count.clamp(1, 10_000);
            gift.diamond_count = gift.diamond_count.min(1_000_000);
            gift.counted_amount = gift.counted_amount.min(gift.repeat_count);
            gift.coins = gift.coins.min(1_000_000_000_000);
        }
        self.like_count = self.like_count.map(|v| v.min(1_000_000_000));
        self.total_likes = self.total_likes.map(|v| v.min(1_000_000_000_000));
        self.viewer_count = self.viewer_count.map(|v| v.min(100_000_000));
        self.total_followers = self.total_followers.map(|v| v.min(2_000_000_000));
        self.milestone = self.milestone.map(|v| v.min(1_000_000_000));
        self.detail = self.detail.take().map(|d| truncate_chars(&d, 300));
        self
    }
}

fn value_u64(v: &Value, key: &str) -> Option<u64> {
    let raw = v.get(key)?;
    if let Some(n) = raw.as_u64() {
        return Some(n);
    }
    if let Some(f) = raw.as_f64() {
        return if f.is_finite() && f >= 0.0 {
            Some(f as u64)
        } else {
            None
        };
    }
    if let Some(s) = raw.as_str() {
        return s.trim().parse::<u64>().ok();
    }
    None
}

fn value_string(v: &Value, key: &str) -> Option<String> {
    match v.get(key)? {
        Value::String(s) if !s.is_empty() => Some(s.clone()),
        Value::Number(n) => Some(n.to_string()),
        _ => None,
    }
}

fn parse_user(v: &Value) -> Option<EventUser> {
    let user = v.get("user")?;
    if !user.is_object() {
        return None;
    }
    let unique = value_string(user, "uniqueId")
        .or_else(|| value_string(user, "unique_id"))
        .or_else(|| value_string(user, "nickname"))
        .unwrap_or_else(|| "unknown".into());
    let nickname = value_string(user, "nickname").unwrap_or_else(|| unique.clone());
    let id = value_string(user, "id")
        .or_else(|| value_string(user, "userId"))
        .or_else(|| value_string(user, "user_id"))
        .unwrap_or_else(|| unique.clone());
    Some(EventUser { id, nickname })
}

fn event_id(
    v: &Value,
    kind: &str,
    timestamp_ms: u64,
    user: Option<&EventUser>,
    salt: &str,
) -> String {
    if let Some(msg_id) = value_string(v, "msgId") {
        let trimmed = msg_id.trim();
        if !trimmed.is_empty() && trimmed.len() <= 120 {
            return format!("m:{kind}:{trimmed}");
        }
    }
    let user_key = user.map(|u| u.id.as_str()).unwrap_or("");
    format!(
        "h:{:08x}:{timestamp_ms}",
        fnv1a32(format!("{kind}|{user_key}|{salt}|{timestamp_ms}").as_bytes())
    )
}

/// Convert one flattened bridge message (see `engine/connector-bridge/bridge.mjs`)
/// into a normalized event. Returns `Ok(None)` for message kinds that are
/// intentionally ignored. Unknown kinds are rejected, never mislabelled.
pub fn normalize_bridge_event(v: &Value) -> Result<Option<LiveEvent>, String> {
    let kind = v
        .get("type")
        .and_then(Value::as_str)
        .ok_or_else(|| "bridge event is missing a type".to_string())?;
    let timestamp_ms = value_u64(v, "createTime").unwrap_or_else(now_ms);
    // TikTok timestamps are milliseconds; ignore implausible values.
    let timestamp_ms = if timestamp_ms > 1_000_000_000_000 && timestamp_ms < 4_000_000_000_000 {
        timestamp_ms
    } else {
        now_ms()
    };
    let user = parse_user(v);

    let event = match kind {
        "chat" => {
            let text = value_string(v, "comment").unwrap_or_default();
            if text.trim().is_empty() {
                return Ok(None);
            }
            let mut e = base_event(v, EventKind::Comment, timestamp_ms, user.clone(), &text);
            e.text = Some(text);
            e
        }
        "gift" => {
            let repeat_count = value_u64(v, "repeatCount").unwrap_or(1).clamp(1, 10_000) as u32;
            let diamond_count = value_u64(v, "diamondCount").unwrap_or(0).min(1_000_000);
            let gift_type = value_u64(v, "giftType").unwrap_or(0);
            let repeat_end = v.get("repeatEnd").and_then(Value::as_bool).unwrap_or(false);
            let streakable = gift_type == 1;
            let counted_amount = if streakable {
                if repeat_end {
                    repeat_count
                } else {
                    0
                }
            } else {
                repeat_count
            };
            let name = value_string(v, "giftName").unwrap_or_else(|| {
                let id = value_string(v, "giftId").unwrap_or_else(|| "?".into());
                format!("Gift #{id}")
            });
            let gift_id = value_string(v, "giftId").unwrap_or_else(|| "0".into());
            let mut e = base_event(v, EventKind::Gift, timestamp_ms, user.clone(), &gift_id);
            e.gift = Some(GiftInfo {
                id: gift_id,
                name,
                repeat_count,
                diamond_count,
                counted_amount,
                coins: diamond_count.saturating_mul(counted_amount as u64),
                streakable,
                repeat_end,
            });
            e
        }
        "like" => {
            let total = value_u64(v, "totalLikeCount").filter(|t| *t > 0);
            let batch = value_u64(v, "likeCount").unwrap_or(0);
            if total.is_none() && batch == 0 {
                return Ok(None);
            }
            let mut e = base_event(v, EventKind::Like, timestamp_ms, user.clone(), "like");
            e.like_count = Some(batch);
            e.total_likes = total;
            e
        }
        "member" => {
            let mut e = base_event(v, EventKind::Join, timestamp_ms, user.clone(), "join");
            e.viewer_count = value_u64(v, "viewerCount");
            e
        }
        "follow" => base_event(v, EventKind::Follow, timestamp_ms, user.clone(), "follow"),
        "share" => base_event(v, EventKind::Share, timestamp_ms, user.clone(), "share"),
        "fanclub" => {
            let subtype = value_string(v, "subtype").unwrap_or_else(|| "fan_club".into());
            let mut e = base_event(v, EventKind::FanClub, timestamp_ms, user.clone(), &subtype);
            e.detail = Some(match subtype.as_str() {
                "superFanJoin" | "super_fan_join" => "joined the Fan Club".into(),
                _ => "Fan Club event".into(),
            });
            e
        }
        "roomUser" => {
            let viewers = value_u64(v, "viewerCount")
                .ok_or_else(|| "roomUser event without viewerCount".to_string())?;
            let mut e = base_event(v, EventKind::ViewerStats, timestamp_ms, None, "viewers");
            e.viewer_count = Some(viewers);
            e
        }
        "roomInfo" => {
            let follower_count = value_u64(v, "followerCount");
            let like_count = value_u64(v, "likeCount").filter(|l| *l > 0);
            let viewers = value_u64(v, "viewerCount");
            if follower_count.is_none() && like_count.is_none() && viewers.is_none() {
                return Ok(None);
            }
            let mut e = base_event(v, EventKind::ViewerStats, timestamp_ms, None, "roomInfo");
            e.total_followers = follower_count;
            e.total_likes = like_count;
            e.viewer_count = viewers;
            e.detail = Some("room stats".into());
            e
        }
        "badge" => {
            // Lightweight placeholder for connector status notes; ignored.
            return Ok(None);
        }
        other => return Err(format!("unsupported bridge event type '{other}'")),
    };
    Ok(Some(event.sanitized()))
}

fn base_event(
    raw: &Value,
    kind: EventKind,
    timestamp_ms: u64,
    user: Option<EventUser>,
    salt: &str,
) -> LiveEvent {
    let id = event_id(raw, kind.as_str(), timestamp_ms, user.as_ref(), salt);
    LiveEvent {
        id,
        kind,
        timestamp_ms,
        source: EventSource::Real,
        user,
        text: None,
        gift: None,
        like_count: None,
        total_likes: None,
        viewer_count: None,
        total_followers: None,
        milestone: None,
        detail: None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn norm(v: Value) -> LiveEvent {
        normalize_bridge_event(&v).unwrap().unwrap()
    }

    #[test]
    fn chat_event_is_normalized_and_marked_real() {
        let e = norm(json!({
            "type": "chat", "msgId": "7137750790064065286", "createTime": "1766000000000",
            "user": {"id": "42", "uniqueId": "alice", "nickname": "Alice"},
            "comment": "hello there"
        }));
        assert_eq!(e.kind, EventKind::Comment);
        assert_eq!(e.source, EventSource::Real);
        assert_eq!(e.id, "m:comment:7137750790064065286");
        assert_eq!(e.timestamp_ms, 1_766_000_000_000);
        assert_eq!(e.user.as_ref().unwrap().nickname, "Alice");
        assert_eq!(e.text.as_deref(), Some("hello there"));
        assert!(e.is_dedupable());
    }

    #[test]
    fn empty_chat_is_ignored() {
        let out = normalize_bridge_event(&json!({"type": "chat", "comment": "   "})).unwrap();
        assert!(out.is_none());
    }

    #[test]
    fn streak_gift_only_counts_on_repeat_end() {
        let mid = norm(json!({
            "type": "gift", "giftId": 5655, "giftName": "Rose", "repeatCount": 3,
            "diamondCount": 1, "giftType": 1, "repeatEnd": false,
            "user": {"id": "1", "uniqueId": "bob", "nickname": "Bob"}
        }));
        let g = mid.gift.clone().unwrap();
        assert!(g.streakable);
        assert_eq!(g.counted_amount, 0);
        assert_eq!(g.coins, 0);

        let end = norm(json!({
            "type": "gift", "giftId": 5655, "giftName": "Rose", "repeatCount": 3,
            "diamondCount": 1, "giftType": 1, "repeatEnd": true,
            "user": {"id": "1", "uniqueId": "bob", "nickname": "Bob"}
        }));
        let g = end.gift.unwrap();
        assert_eq!(g.counted_amount, 3);
        assert_eq!(g.coins, 3);
    }

    #[test]
    fn non_streak_gift_counts_immediately() {
        let e = norm(json!({
            "type": "gift", "giftId": 999, "giftName": "Car", "repeatCount": 2,
            "diamondCount": 500, "giftType": 0, "repeatEnd": false
        }));
        let g = e.gift.unwrap();
        assert!(!g.streakable);
        assert_eq!(g.counted_amount, 2);
        assert_eq!(g.coins, 1000);
    }

    #[test]
    fn gift_without_name_gets_fallback_name() {
        let e = norm(json!({"type": "gift", "giftId": 77, "repeatCount": 1, "diamondCount": 5}));
        assert_eq!(e.gift.unwrap().name, "Gift #77");
    }

    #[test]
    fn like_prefers_authoritative_total() {
        let e = norm(
            json!({"type": "like", "likeCount": 5, "totalLikeCount": 120, "user": {"uniqueId": "u"}}),
        );
        assert_eq!(e.like_count, Some(5));
        assert_eq!(e.total_likes, Some(120));
        let e = norm(json!({"type": "like", "likeCount": 2, "totalLikeCount": 0}));
        assert_eq!(e.total_likes, None);
        assert!(normalize_bridge_event(
            &json!({"type": "like", "likeCount": 0, "totalLikeCount": 0})
        )
        .unwrap()
        .is_none());
    }

    #[test]
    fn room_info_maps_followers_and_viewers() {
        let e = norm(
            json!({"type": "roomInfo", "followerCount": 1000, "likeCount": 50, "viewerCount": 12}),
        );
        assert_eq!(e.kind, EventKind::ViewerStats);
        assert_eq!(e.total_followers, Some(1000));
        assert_eq!(e.total_likes, Some(50));
        assert_eq!(e.viewer_count, Some(12));
    }

    #[test]
    fn unknown_bridge_type_is_rejected() {
        assert!(normalize_bridge_event(&json!({"type": "mystery"})).is_err());
        assert!(normalize_bridge_event(&json!({})).is_err());
    }

    #[test]
    fn hostile_strings_are_bounded() {
        let e = norm(json!({
            "type": "chat", "comment": "x".repeat(2000),
            "user": {"id": "u".repeat(500), "uniqueId": "n".repeat(300), "nickname": "n".repeat(300)}
        }));
        assert!(e.text.unwrap().chars().count() <= 500);
        let u = e.user.unwrap();
        assert!(u.id.chars().count() <= 64);
        assert!(u.nickname.chars().count() <= 64);
    }

    #[test]
    fn implausible_timestamps_fall_back_to_now() {
        let before = now_ms();
        let e = norm(json!({"type": "chat", "comment": "hi", "createTime": "12345"}));
        assert!(e.timestamp_ms >= before);
    }

    #[test]
    fn fan_club_subtypes() {
        let e =
            norm(json!({"type": "fanclub", "subtype": "superFanJoin", "user": {"uniqueId": "a"}}));
        assert_eq!(e.kind, EventKind::FanClub);
        assert_eq!(e.detail.as_deref(), Some("joined the Fan Club"));
    }
}
