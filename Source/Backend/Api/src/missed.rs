//! Missed-call lights (ADR-019, management-api "Notifications to phones"). The dialplan records a phone's latest
//! missed caller in `app.missed_calls`; a trigger NOTIFYs `missed` with the phone's number on every change. This
//! task turns each change into the phone's `<number>-missed@chalkphone` mailbox through Asterisk's ARI, and
//! Asterisk sends the phone a message-waiting NOTIFY, again whenever it registers.
//!
//! At start, and after any error, every phone's mailbox is set from the table, so nothing missed while this
//! service or Asterisk was down is lost. Rows older than 7 days are deleted hourly (FR-CAL-028).

use std::time::Duration;

use anyhow::Context;
use sqlx::postgres::PgListener;
use sqlx::PgPool;

#[derive(clap::Args, Debug, Clone)]
pub struct AriArgs {
    /// Password of Asterisk's ARI user `chalkphone` (the same ARI_PASSWORD Asterisk gets). Unset: no missed-call light
    #[arg(long, env = "ARI_PASSWORD", hide_env_values = true)]
    pub ari_password: Option<String>,
    /// Port of Asterisk's ARI on 127.0.0.1
    #[arg(long, env = "ARI_PORT", default_value_t = 8088)]
    pub ari_port: u16,
}

/// A phone's missed-call mailbox, as on its endpoint (accounts.rs).
pub(crate) fn mailbox(number: &str) -> String {
    format!("{number}-missed@chalkphone")
}

struct Ari {
    client: reqwest::Client,
    base: String,
    password: String,
}

impl Ari {
    /// Sets the mailbox to one new message or none.
    async fn set(&self, number: &str, missed: bool) -> anyhow::Result<()> {
        let url = format!("{}/mailboxes/{}", self.base, mailbox(number));
        let r = self
            .client
            .put(url)
            .basic_auth("chalkphone", Some(&self.password))
            .query(&[("oldMessages", "0"), ("newMessages", if missed { "1" } else { "0" })])
            .send()
            .await
            .context("reaching Asterisk's ARI")?;
        // 404 here means Asterisk has no mailboxes resource (res_ari_mailboxes not built or loaded).
        anyhow::ensure!(r.status().is_success(), "ARI refused the mailbox update: {}", r.status());
        Ok(())
    }

    /// A deleted phone's mailbox goes too; one that never existed is fine.
    async fn delete(&self, number: &str) -> anyhow::Result<()> {
        let url = format!("{}/mailboxes/{}", self.base, mailbox(number));
        let r = self.client.delete(url).basic_auth("chalkphone", Some(&self.password)).send().await?;
        anyhow::ensure!(
            r.status().is_success() || r.status() == reqwest::StatusCode::NOT_FOUND,
            "ARI refused the mailbox delete: {}",
            r.status()
        );
        Ok(())
    }
}

/// Runs for the life of the service; without ARI_PASSWORD it only says so.
// Verifies: DS-MGT-001 (management-api) [FR-CAL-026] (each missed-call change reaches the phone's mailbox; all resynced at start)
pub async fn run(pool: PgPool, args: AriArgs) {
    let Some(password) = args.ari_password.map(|p| p.trim().to_owned()).filter(|p| !p.is_empty()) else {
        tracing::warn!("ARI_PASSWORD is not set: phones get no missed-call light");
        return;
    };
    let ari = Ari {
        client: reqwest::Client::builder().timeout(Duration::from_secs(5)).build().expect("HTTP client"),
        base: format!("http://127.0.0.1:{}/ari", args.ari_port),
        password,
    };
    // The last error logged: a repeat of it stays quiet, a different one is logged.
    let mut last_error: Option<String> = None;
    loop {
        if let Err(e) = session(&pool, &ari, &mut last_error).await {
            let e = format!("{e:#}");
            if last_error.as_deref() != Some(e.as_str()) {
                tracing::warn!(error = %e, "missed-call lights: retrying every 10 s");
                last_error = Some(e);
            }
        }
        tokio::time::sleep(Duration::from_secs(10)).await;
    }
}

async fn session(pool: &PgPool, ari: &Ari, last_error: &mut Option<String>) -> anyhow::Result<()> {
    // Listen first, then sync, so a change made during the sync still arrives.
    let mut listener = PgListener::connect_with(pool).await?;
    listener.listen("missed").await?;
    purge(pool).await?;
    let phones: Vec<(String, bool)> = sqlx::query_as(
        "SELECT a.number, EXISTS (SELECT 1 FROM app.missed_calls m
                                   WHERE m.phone_number = a.number AND m.at > now() - interval '7 days')
           FROM app.accounts a WHERE a.kind = 'phone'",
    )
    .fetch_all(pool)
    .await?;
    for (number, missed) in &phones {
        ari.set(number, *missed).await?;
    }
    tracing::info!(phones = phones.len(), "missed-call lights: connected to ARI, every phone's mailbox set");
    *last_error = None;
    let mut hourly = tokio::time::interval(Duration::from_secs(3600));
    hourly.tick().await;
    loop {
        tokio::select! {
            n = listener.recv() => {
                let n = n?;
                apply(pool, ari, n.payload()).await?;
            }
            _ = hourly.tick() => {
                purge(pool).await?;
            }
        }
    }
}

/// Brings one phone's mailbox into line with the table.
async fn apply(pool: &PgPool, ari: &Ari, number: &str) -> anyhow::Result<()> {
    // Only an account number ever reaches a URL.
    if !crate::numbers::is_number(number) {
        return Ok(());
    }
    let row: Option<(bool,)> = sqlx::query_as(
        "SELECT EXISTS (SELECT 1 FROM app.missed_calls m
                         WHERE m.phone_number = a.number AND m.at > now() - interval '7 days')
           FROM app.accounts a WHERE a.number = $1 AND a.kind = 'phone'",
    )
    .bind(number)
    .fetch_optional(pool)
    .await?;
    match row {
        Some((missed,)) => ari.set(number, missed).await,
        None => ari.delete(number).await,
    }
}

/// Missed calls are kept 7 days at most (FR-CAL-028); deleting one notifies, so its light goes out.
// Verifies: DS-MGT-001 (management-api) [FR-CAL-028] (missed calls older than 7 days are deleted)
pub(crate) async fn purge(pool: &PgPool) -> sqlx::Result<u64> {
    Ok(sqlx::query("DELETE FROM app.missed_calls WHERE at <= now() - interval '7 days'")
        .execute(pool)
        .await?
        .rows_affected())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn mailbox_names_match_the_endpoint() {
        assert_eq!(mailbox("1234"), "1234-missed@chalkphone");
    }
}
