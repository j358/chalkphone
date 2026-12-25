//! Registration watch (FR-OPS-005): tells the operator when a phone that was registered stays unregistered,
//! and when it's back. Asterisk keeps registrations in `public.ps_contacts` (sorcery.conf), so this reads them
//! there. Alerts name the phone's number only, never a household's names (ADR-012).
//!
//! The watch is in memory: a phone has to be seen registered after the service starts before its absence is
//! reported. A turned-off phone is left out (it can't register, on purpose).

use std::collections::{HashMap, HashSet};
use std::time::{Duration, Instant};

use sqlx::PgPool;

#[derive(clap::Args, Debug, Clone)]
pub struct AlertArgs {
    /// URL alerts are POSTed to as plain text (an ntfy topic, a webhook). Unset: alerts only go to the log
    #[arg(long, env = "ALERT_URL", hide_env_values = true)]
    pub alert_url: Option<String>,
    /// Bearer token for ALERT_URL (a protected ntfy topic), if it needs one
    #[arg(long, env = "ALERT_TOKEN", hide_env_values = true)]
    pub alert_token: Option<String>,
    /// Seconds a registered phone may stay unregistered before the alert
    #[arg(long, env = "ALERT_AFTER_SECONDS", default_value_t = 300)]
    pub alert_after_seconds: u64,
}

#[derive(Debug, PartialEq, Eq)]
pub(crate) enum Event {
    Down(String),
    Up(String),
}

struct Seen {
    last: Instant,
    alerted: bool,
}

/// Which phones were registered when, and which have been reported.
#[derive(Default)]
pub(crate) struct Watch {
    seen: HashMap<String, Seen>,
}

impl Watch {
    /// One look at the phones: `phones` are the enabled ones, `registered` those with a live registration.
    pub(crate) fn update(
        &mut self,
        phones: &HashSet<String>,
        registered: &HashSet<String>,
        now: Instant,
        after: Duration,
    ) -> Vec<Event> {
        self.seen.retain(|n, _| phones.contains(n));
        let mut events = Vec::new();
        for n in registered.iter().filter(|n| phones.contains(*n)) {
            let s = self.seen.entry(n.clone()).or_insert(Seen { last: now, alerted: false });
            if s.alerted {
                events.push(Event::Up(n.clone()));
            }
            *s = Seen { last: now, alerted: false };
        }
        for (n, s) in self.seen.iter_mut() {
            if !registered.contains(n) && !s.alerted && now.duration_since(s.last) >= after {
                s.alerted = true;
                events.push(Event::Down(n.clone()));
            }
        }
        events.sort_by(|a, b| format!("{a:?}").cmp(&format!("{b:?}")));
        events
    }

    /// The alert didn't go out: try again at the next look.
    fn retry(&mut self, number: &str) {
        if let Some(s) = self.seen.get_mut(number) {
            s.alerted = false;
        }
    }
}

async fn look(pool: &PgPool) -> sqlx::Result<(HashSet<String>, HashSet<String>)> {
    let rows: Vec<(String, bool)> = sqlx::query_as(
        "SELECT a.number,
                EXISTS (SELECT 1 FROM public.ps_contacts c
                         WHERE c.endpoint = a.number AND c.expiration_time > extract(epoch FROM now())::bigint)
           FROM app.accounts a
          WHERE a.kind = 'phone' AND a.enabled",
    )
    .fetch_all(pool)
    .await?;
    let registered = rows.iter().filter(|(_, r)| *r).map(|(n, _)| n.clone()).collect();
    Ok((rows.into_iter().map(|(n, _)| n).collect(), registered))
}

fn message(e: &Event, after: Duration) -> String {
    match e {
        Event::Down(n) => {
            let m = after.as_secs().div_ceil(60);
            format!("ChalkPhone: phone {n} hasn't been registered for {m} minute{}", if m == 1 { "" } else { "s" })
        }
        Event::Up(n) => format!("ChalkPhone: phone {n} is registered again"),
    }
}

async fn send(client: &reqwest::Client, url: &str, token: Option<&str>, e: &Event, text: &str) -> anyhow::Result<()> {
    // Title, Priority and Tags are ntfy's; other webhooks ignore them.
    let mut req = client
        .post(url)
        .header("Title", "ChalkPhone")
        .header("Priority", if matches!(e, Event::Down(_)) { "high" } else { "default" })
        .header("Tags", "telephone_receiver");
    if let Some(t) = token {
        req = req.bearer_auth(t);
    }
    req
        .header(reqwest::header::CONTENT_TYPE, "text/plain; charset=utf-8")
        .body(text.to_string())
        .send()
        .await?
        .error_for_status()?;
    Ok(())
}

// Verifies: DS-OPS-001 (operations) [FR-OPS-005] (a registered phone that stays unregistered is reported, numbers only)
/// Runs until the service stops. Looks every fifth of the alert delay, at most once a minute.
pub async fn run(pool: PgPool, args: AlertArgs) {
    let after = Duration::from_secs(args.alert_after_seconds.max(1));
    let every = (after / 5).clamp(Duration::from_secs(1), Duration::from_secs(60));
    let url = args.alert_url.filter(|u| !u.trim().is_empty());
    let token = args.alert_token.filter(|t| !t.trim().is_empty());
    if url.is_none() {
        tracing::info!("ALERT_URL unset: phones that stop registering are only logged");
    }
    let client = reqwest::Client::builder().timeout(Duration::from_secs(10)).build().expect("HTTP client");
    let mut watch = Watch::default();
    let mut tick = tokio::time::interval(every);
    loop {
        tick.tick().await;
        let (phones, registered) = match look(&pool).await {
            Ok(v) => v,
            Err(e) => {
                tracing::warn!(error = %e, "registration watch: can't read registrations");
                continue;
            }
        };
        for e in watch.update(&phones, &registered, Instant::now(), after) {
            let text = message(&e, after);
            match &e {
                Event::Down(n) => tracing::warn!(number = %n, "phone stopped registering"),
                Event::Up(n) => tracing::info!(number = %n, "phone registered again"),
            }
            if let Some(url) = &url
                && let Err(err) = send(&client, url, token.as_deref(), &e, &text).await
            {
                tracing::warn!(error = %err, "registration alert not sent");
                if let Event::Down(n) = &e {
                    watch.retry(n);
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn set(v: &[&str]) -> HashSet<String> {
        v.iter().map(|s| s.to_string()).collect()
    }

    // Tests: DS-OPS-001 (operations) [FR-OPS-005]
    #[test]
    fn alerts_once_after_the_delay_and_when_back() {
        let after = Duration::from_secs(300);
        let t0 = Instant::now();
        let phones = set(&["1001", "1002"]);
        let mut w = Watch::default();
        assert!(w.update(&phones, &set(&["1001"]), t0, after).is_empty());
        // 1002 was never seen registered: never reported.
        assert!(w.update(&phones, &set(&[]), t0 + Duration::from_secs(299), after).is_empty());
        assert_eq!(w.update(&phones, &set(&[]), t0 + after, after), vec![Event::Down("1001".into())]);
        assert!(w.update(&phones, &set(&[]), t0 + after * 3, after).is_empty(), "only once");
        assert_eq!(w.update(&phones, &set(&["1001"]), t0 + after * 4, after), vec![Event::Up("1001".into())]);
        assert!(w.update(&phones, &set(&["1001"]), t0 + after * 5, after).is_empty());
    }

    // Tests: DS-OPS-001 (operations) [FR-OPS-005]
    #[test]
    fn a_short_gap_or_a_turned_off_phone_is_not_reported() {
        let after = Duration::from_secs(300);
        let t0 = Instant::now();
        let mut w = Watch::default();
        w.update(&set(&["1001"]), &set(&["1001"]), t0, after);
        assert!(w.update(&set(&["1001"]), &set(&[]), t0 + Duration::from_secs(120), after).is_empty());
        assert!(w.update(&set(&["1001"]), &set(&["1001"]), t0 + Duration::from_secs(180), after).is_empty());
        // Turned off: gone from the enabled phones, so never reported.
        assert!(w.update(&set(&[]), &set(&[]), t0 + after * 4, after).is_empty());
    }

    // Tests: DS-OPS-001 (operations) [FR-OPS-005]
    #[test]
    fn a_failed_alert_is_tried_again() {
        let after = Duration::from_secs(60);
        let t0 = Instant::now();
        let phones = set(&["1001"]);
        let mut w = Watch::default();
        w.update(&phones, &phones, t0, after);
        assert_eq!(w.update(&phones, &set(&[]), t0 + after, after).len(), 1);
        w.retry("1001");
        assert_eq!(w.update(&phones, &set(&[]), t0 + after * 2, after), vec![Event::Down("1001".into())]);
    }

    #[test]
    fn the_message_names_the_number_only() {
        assert_eq!(
            message(&Event::Down("1001".into()), Duration::from_secs(300)),
            "ChalkPhone: phone 1001 hasn't been registered for 5 minutes"
        );
        assert_eq!(
            message(&Event::Down("1001".into()), Duration::from_secs(4)),
            "ChalkPhone: phone 1001 hasn't been registered for 1 minute"
        );
    }
}
