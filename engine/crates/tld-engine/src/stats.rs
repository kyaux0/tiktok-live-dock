//! Session statistics. The engine is the single source of truth: the UI only
//! renders snapshots pushed over IPC.

use crate::event::{EventKind, EventSource, LiveEvent};
use crate::util::now_ms;
use serde::{Deserialize, Serialize};

/// Approximate creator payout per coin (USD). Explicitly an ESTIMATE, never
/// an official TikTok payout figure. Configurable, clamped to 0.0..=1.0.
pub const DEFAULT_COIN_USD_VALUE: f64 = 0.005;
pub const MAX_TOP_GIFTERS: usize = 5;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct GifterTotal {
    pub user_id: String,
    pub nickname: String,
    pub coins: u64,
}

#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct StatsSnapshot {
    pub viewers: u64,
    pub likes: u64,
    pub total_followers: Option<u64>,
    pub new_followers: u64,
    pub gifts: u64,
    pub coins: u64,
    pub estimated_usd: f64,
    pub peak_viewers: u64,
    pub session_started_ms: u64,
    pub session_duration_ms: u64,
    pub events_processed: u64,
    pub real_events: u64,
    pub simulated_events: u64,
    pub like_milestone: u64,
    pub coin_usd_value: f64,
    pub top_gifters: Vec<GifterTotal>,
    /// True while a monitoring session is active (as opposed to idle after
    /// a disconnect, when the last session numbers remain visible).
    pub session_active: bool,
}

#[derive(Debug, Clone, PartialEq)]
pub struct Stats {
    pub viewers: u64,
    pub likes: u64,
    pub total_followers: Option<u64>,
    pub new_followers: u64,
    pub gifts: u64,
    pub coins: u64,
    pub peak_viewers: u64,
    pub events_processed: u64,
    pub real_events: u64,
    pub simulated_events: u64,
    pub like_milestone: u64,
    next_milestone: u64,
    pub top_gifters: Vec<GifterTotal>,
}

impl Default for Stats {
    fn default() -> Self {
        Self {
            viewers: 0,
            likes: 0,
            total_followers: None,
            new_followers: 0,
            gifts: 0,
            coins: 0,
            peak_viewers: 0,
            events_processed: 0,
            real_events: 0,
            simulated_events: 0,
            like_milestone: 500,
            next_milestone: 500,
            top_gifters: Vec::new(),
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default)]
pub struct ApplyOutcome {
    /// True when the event changed a displayed statistic.
    pub stats_changed: bool,
    /// True when the event contributed counted gift value.
    pub gift_counted: bool,
    /// Set when this event crossed a like milestone.
    pub milestone_reached: Option<u64>,
}

impl Stats {
    pub fn reset(&mut self, like_milestone: u64, started_ms: u64) {
        let milestone = like_milestone.clamp(10, 1_000_000);
        *self = Self {
            like_milestone: milestone,
            next_milestone: milestone,
            ..Self::default()
        };
        let _ = started_ms; // start time lives in SessionContext / snapshot
    }

    pub fn set_like_milestone(&mut self, like_milestone: u64) {
        let m = like_milestone.clamp(10, 1_000_000);
        self.like_milestone = m;
        self.next_milestone = ((self.likes / m) + 1) * m;
    }

    pub fn apply_event(&mut self, event: &LiveEvent) -> ApplyOutcome {
        let mut out = ApplyOutcome::default();
        self.events_processed = self.events_processed.saturating_add(1);
        match event.source {
            EventSource::Simulated => {
                self.simulated_events = self.simulated_events.saturating_add(1)
            }
            EventSource::Real | EventSource::Derived => {
                self.real_events = self.real_events.saturating_add(1)
            }
        }

        match event.kind {
            EventKind::Gift => {
                if let Some(gift) = &event.gift {
                    if gift.counted_amount > 0 && gift.coins > 0 || gift.counted_amount > 0 {
                        self.gifts = self.gifts.saturating_add(gift.counted_amount as u64);
                        self.coins = self.coins.saturating_add(gift.coins);
                        out.gift_counted = gift.counted_amount > 0;
                        out.stats_changed = true;
                        if gift.coins > 0 {
                            if let Some(user) = &event.user {
                                self.add_gifter(&user.id, &user.nickname, gift.coins);
                            }
                        }
                    }
                }
                // A gift event is still an event for UI counters even when it
                // is an intermediate streak update.
                out.stats_changed = true;
            }
            EventKind::Like => {
                let before_likes = self.likes;
                match (event.total_likes, event.like_count) {
                    (Some(total), _) if total >= self.likes => self.likes = total,
                    (_, Some(batch)) if batch > 0 => self.likes = self.likes.saturating_add(batch),
                    _ => {}
                }
                if self.likes != before_likes {
                    out.stats_changed = true;
                    let m = self.like_milestone;
                    if m > 0 && self.likes >= self.next_milestone {
                        let mut reached = self.next_milestone;
                        while self.next_milestone <= self.likes {
                            reached = self.next_milestone;
                            self.next_milestone = self.next_milestone.saturating_add(m);
                        }
                        out.milestone_reached = Some(reached);
                    }
                }
            }
            EventKind::Follow => {
                self.new_followers = self.new_followers.saturating_add(1);
                if let Some(total) = self.total_followers.as_mut() {
                    *total = total.saturating_add(1);
                }
                out.stats_changed = true;
            }
            EventKind::Join | EventKind::ViewerStats => {
                if let Some(total) = event.total_followers {
                    if self.total_followers != Some(total) {
                        self.total_followers = Some(total);
                        out.stats_changed = true;
                    }
                }
                if let Some(viewers) = event.viewer_count {
                    if self.viewers != viewers {
                        self.viewers = viewers;
                        out.stats_changed = true;
                    }
                    if viewers > self.peak_viewers {
                        self.peak_viewers = viewers;
                        out.stats_changed = true;
                    }
                }
                if event.like_count.is_some() && event.kind == EventKind::ViewerStats {
                    // roomInfo carries the authoritative like total as well.
                    if let Some(total) = event.total_likes {
                        if total > self.likes {
                            self.likes = total;
                            out.stats_changed = true;
                        }
                    }
                }
            }
            EventKind::Connected
            | EventKind::Disconnected
            | EventKind::StreamEnd
            | EventKind::SessionStart
            | EventKind::SessionEnd
            | EventKind::System
            | EventKind::Comment
            | EventKind::Share
            | EventKind::FanClub
            | EventKind::LikeMilestone => {}
        }
        out
    }

    fn add_gifter(&mut self, user_id: &str, nickname: &str, coins: u64) {
        if let Some(existing) = self.top_gifters.iter_mut().find(|g| g.user_id == user_id) {
            existing.coins = existing.coins.saturating_add(coins);
            existing.nickname = nickname.to_string();
        } else {
            self.top_gifters.push(GifterTotal {
                user_id: user_id.to_string(),
                nickname: nickname.to_string(),
                coins,
            });
        }
        self.top_gifters
            .sort_by(|a, b| b.coins.cmp(&a.coins).then(a.user_id.cmp(&b.user_id)));
        self.top_gifters.truncate(MAX_TOP_GIFTERS);
    }

    pub fn snapshot(&self, started_ms: u64, active: bool, coin_usd_value: f64) -> StatsSnapshot {
        let now = now_ms();
        let duration = if started_ms == 0 || !active {
            0
        } else {
            now.saturating_sub(started_ms)
        };
        StatsSnapshot {
            viewers: self.viewers,
            likes: self.likes,
            total_followers: self.total_followers,
            new_followers: self.new_followers,
            gifts: self.gifts,
            coins: self.coins,
            estimated_usd: (self.coins as f64) * coin_usd_value,
            peak_viewers: self.peak_viewers,
            session_started_ms: started_ms,
            session_duration_ms: duration,
            events_processed: self.events_processed,
            real_events: self.real_events,
            simulated_events: self.simulated_events,
            like_milestone: self.like_milestone,
            coin_usd_value,
            top_gifters: self.top_gifters.clone(),
            session_active: active,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::event::{EventKind, EventSource, EventUser, GiftInfo, LiveEvent};

    fn ev(kind: EventKind) -> LiveEvent {
        LiveEvent {
            id: String::new(),
            kind,
            timestamp_ms: 1,
            source: EventSource::Real,
            user: None,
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

    fn gift(units: u32, diamonds: u64, counted: u32) -> LiveEvent {
        let mut e = ev(EventKind::Gift);
        e.user = Some(EventUser {
            id: "u1".into(),
            nickname: "Alice".into(),
        });
        e.gift = Some(GiftInfo {
            id: "1".into(),
            name: "Rose".into(),
            repeat_count: units,
            diamond_count: diamonds,
            counted_amount: counted,
            coins: diamonds * counted as u64,
            streakable: counted != units,
            repeat_end: counted == units,
        });
        e
    }

    #[test]
    fn gift_totals_and_estimate() {
        let mut s = Stats::default();
        s.reset(500, 1);
        let o = s.apply_event(&gift(3, 5, 3));
        assert!(o.gift_counted);
        assert_eq!(s.gifts, 3);
        assert_eq!(s.coins, 15);
        let snap = s.snapshot(1, true, DEFAULT_COIN_USD_VALUE);
        assert!((snap.estimated_usd - 0.075).abs() < 1e-9);
        assert_eq!(s.top_gifters[0].nickname, "Alice");
    }

    #[test]
    fn intermediate_streak_gift_does_not_count() {
        let mut s = Stats::default();
        let o = s.apply_event(&gift(5, 1, 0));
        assert!(!o.gift_counted);
        assert_eq!(s.gifts, 0);
        assert_eq!(s.coins, 0);
        assert!(s.top_gifters.is_empty());
        assert_eq!(s.events_processed, 1);
    }

    #[test]
    fn like_total_and_batch_fallback() {
        let mut s = Stats::default();
        let mut e = ev(EventKind::Like);
        e.total_likes = Some(250);
        e.like_count = Some(10);
        s.apply_event(&e);
        assert_eq!(s.likes, 250);
        // Stale/lower total falls back to adding the batch.
        let mut stale = ev(EventKind::Like);
        stale.total_likes = Some(100);
        stale.like_count = Some(7);
        s.apply_event(&stale);
        assert_eq!(s.likes, 257);
        // Authoritative total always wins when >= current.
        let mut newer = ev(EventKind::Like);
        newer.total_likes = Some(1000);
        s.apply_event(&newer);
        assert_eq!(s.likes, 1000);
    }

    #[test]
    fn like_milestones_fire_once_per_crossing() {
        let mut s = Stats::default();
        s.set_like_milestone(500);
        let mut e = ev(EventKind::Like);
        e.total_likes = Some(499);
        assert_eq!(s.apply_event(&e).milestone_reached, None);
        e.total_likes = Some(500);
        assert_eq!(s.apply_event(&e).milestone_reached, Some(500));
        e.total_likes = Some(700);
        assert_eq!(s.apply_event(&e).milestone_reached, None);
        e.total_likes = Some(1200);
        assert_eq!(s.apply_event(&e).milestone_reached, Some(1000));
    }

    #[test]
    fn follow_updates_new_and_total_followers() {
        let mut s = Stats::default();
        let mut info = ev(EventKind::ViewerStats);
        info.total_followers = Some(1000);
        s.apply_event(&info);
        assert_eq!(s.total_followers, Some(1000));
        s.apply_event(&ev(EventKind::Follow));
        assert_eq!(s.new_followers, 1);
        assert_eq!(s.total_followers, Some(1001));
    }

    #[test]
    fn viewers_track_peak() {
        let mut s = Stats::default();
        let mut e = ev(EventKind::ViewerStats);
        e.viewer_count = Some(40);
        s.apply_event(&e);
        e.viewer_count = Some(120);
        s.apply_event(&e);
        e.viewer_count = Some(80);
        s.apply_event(&e);
        assert_eq!(s.viewers, 80);
        assert_eq!(s.peak_viewers, 120);
    }

    #[test]
    fn derived_and_simulated_sources_are_counted_separately() {
        let mut s = Stats::default();
        let mut sim = gift(1, 1, 1);
        sim.source = EventSource::Simulated;
        s.apply_event(&sim);
        s.apply_event(&gift(1, 1, 1));
        assert_eq!(s.simulated_events, 1);
        assert_eq!(s.real_events, 1);
        assert_eq!(s.events_processed, 2);
    }

    #[test]
    fn top_gifters_are_sorted_and_capped() {
        let mut s = Stats::default();
        for (i, coins) in [
            (1u32, 10u64),
            (2, 50),
            (3, 30),
            (2, 100),
            (4, 5),
            (5, 70),
            (6, 20),
            (7, 60),
        ] {
            let mut e = ev(EventKind::Gift);
            e.user = Some(EventUser {
                id: format!("u{i}"),
                nickname: format!("user{i}"),
            });
            e.gift = Some(GiftInfo {
                id: "1".into(),
                name: "G".into(),
                repeat_count: 1,
                diamond_count: coins,
                counted_amount: 1,
                coins,
                streakable: false,
                repeat_end: true,
            });
            s.apply_event(&e);
        }
        assert_eq!(s.top_gifters.len(), MAX_TOP_GIFTERS);
        assert_eq!(s.top_gifters[0].user_id, "u2");
        assert_eq!(s.top_gifters[0].coins, 150);
        assert_eq!(s.top_gifters[1].user_id, "u5");
    }
}
