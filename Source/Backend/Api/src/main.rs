//! ChalkPhone management service and admin command line (Design/backend/management-api.md, DS-MGT-001).
#![cfg_attr(test, allow(dead_code))] // test builds start from the harness, not main

mod accounts;
mod admin;
mod auth;
mod config;
mod crypto;
mod error;
mod guard;
mod http;
mod links;
mod monitor;
mod names;
mod numbers;
mod pki;
mod session;

#[cfg(test)]
mod db_tests;

use std::io::{BufRead, Write as _};
use std::sync::Arc;

use anyhow::Context;
use clap::{Parser, Subcommand};
use sqlx::PgPool;
use sqlx::postgres::PgPoolOptions;
use uuid::Uuid;

use config::{CaArgs, DbArgs, DialplanArgs, PepperArgs, ServeArgs, SipArgs, SiteArgs};

static MIGRATOR: sqlx::migrate::Migrator = sqlx::migrate!("../../Database/migrations");

#[derive(Parser)]
#[command(version, about = "ChalkPhone management service and admin command line")]
struct Cli {
    #[command(subcommand)]
    command: Command,
}

#[derive(Subcommand)]
enum Command {
    /// Run migrations, then serve the parents' API
    Serve {
        #[command(flatten)]
        db: DbArgs,
        #[command(flatten)]
        dialplan: DialplanArgs,
        #[command(flatten)]
        pepper: PepperArgs,
        #[command(flatten)]
        sip: SipArgs,
        #[command(flatten)]
        ca: CaArgs,
        #[command(flatten)]
        site: SiteArgs,
        #[command(flatten)]
        serve: ServeArgs,
        #[command(flatten)]
        alert: monitor::AlertArgs,
    },
    /// Apply pending migrations to the app schema and exit
    Migrate {
        #[command(flatten)]
        db: DbArgs,
        #[command(flatten)]
        dialplan: DialplanArgs,
    },
    /// Server admins
    Admin {
        #[command(flatten)]
        db: DbArgs,
        #[command(subcommand)]
        cmd: AdminCmd,
    },
    /// Households (as a server admin)
    Household {
        #[command(flatten)]
        db: DbArgs,
        #[command(flatten)]
        pepper: PepperArgs,
        #[command(flatten)]
        site: SiteArgs,
        #[command(subcommand)]
        cmd: HouseholdCmd,
    },
    /// Phones and contacts (as a server admin)
    Account {
        #[command(flatten)]
        db: DbArgs,
        #[command(subcommand)]
        cmd: AccountCmd,
    },
    /// Parent logins (as a server admin)
    Parent {
        #[command(flatten)]
        db: DbArgs,
        #[command(flatten)]
        pepper: PepperArgs,
        #[command(flatten)]
        site: SiteArgs,
        #[command(subcommand)]
        cmd: ParentCmd,
    },
}

#[derive(Subcommand)]
enum AdminCmd {
    /// Create an admin login (prompts for the password)
    Add { username: String },
}

#[derive(Subcommand)]
enum HouseholdCmd {
    /// List households: numbers and parent counts, never names or emails
    List,
    /// Find a household by account number, or by a parent's email (prompted, not on the command line)
    Find {
        number: Option<String>,
        #[arg(long)]
        email: bool,
    },
    /// Create a household and its first parent (prompts for the email); prints a first-login link
    Add,
    /// Remove a household and everything it owns
    Remove { id: Uuid },
}

#[derive(Subcommand)]
enum AccountCmd {
    /// Turn an account off: its calls and registration are refused (a lost or stolen device)
    Disable { number: String },
    /// Turn an account back on; its device needs no new setup
    Enable { number: String },
}

#[derive(Subcommand)]
enum ParentCmd {
    /// Issue a reset link (prompts for the email)
    Reset,
    /// Remove a parent login, never a household's last (prompts for the email)
    Remove,
}

fn prompt(label: &str) -> anyhow::Result<String> {
    eprint!("{label}: ");
    std::io::stderr().flush()?;
    let mut line = String::new();
    std::io::stdin().lock().read_line(&mut line)?;
    Ok(line.trim().to_string())
}

fn prompt_new_password() -> anyhow::Result<String> {
    let a = rpassword::prompt_password("Password: ")?;
    let b = rpassword::prompt_password("Again: ")?;
    anyhow::ensure!(a == b, "passwords differ");
    Ok(a)
}

async fn connect(db: &DbArgs) -> anyhow::Result<PgPool> {
    PgPoolOptions::new().max_connections(5).connect(&db.database_url).await.context("connecting to Postgres")
}

fn print_handover(h: &admin::Handover, public_url: &str, what: &str) {
    println!("Household  {}", h.household_id);
    println!("{what} link (single use, until {}):", h.expires_at.format("%Y-%m-%d %H:%M UTC"));
    println!("  {}", h.link(public_url));
    println!("  or code: {}", h.code);
    println!("Hand it to the parent outside ChalkPhone. It is not shown again.");
}

fn print_households(list: &[admin::HouseholdSummary]) {
    if list.is_empty() {
        println!("No households.");
    }
    for h in list {
        let pending = if h.parents_pending > 0 { format!(" (+{} not signed in yet)", h.parents_pending) } else { String::new() };
        println!("{}  created {}  parents {}{}", h.id, h.created_at.format("%Y-%m-%d"), h.parents, pending);
        for a in &h.accounts {
            println!("    {:<8} {:<7}{}", a.number, a.kind, if a.enabled { "" } else { "  disabled" });
        }
    }
}

/// What the dialplan's read-only role may read. The migration that made the role grants the same; they are
/// granted again at every start because roles live outside the database: a database restored from a dump into
/// a fresh server has the migration marked as run but no role and no grants (operations.md §1).
const DIALPLAN_GRANTS: &[&str] = &[
    "DO $$ BEGIN IF NOT EXISTS (SELECT FROM pg_roles WHERE rolname = 'chalkphone_dialplan') THEN CREATE ROLE chalkphone_dialplan NOLOGIN; END IF; END $$",
    "GRANT USAGE ON SCHEMA app TO chalkphone_dialplan",
    "GRANT SELECT ON app.v_kind, app.v_speed_dial, app.v_hotline, app.v_is_emergency, app.v_can_call, app.v_can_receive TO chalkphone_dialplan",
];

/// Lets the dialplan's read-only role log in with the password Asterisk was given, making the role and its
/// grants first if they are missing. Without it every lookup fails, and the dialplan refuses every call.
// Verifies: DS-MGT-002 (data-model) [FR-CAL-002] (the dialplan's role can log in, read-only)
async fn enable_dialplan_login(pool: &PgPool, args: &DialplanArgs) -> anyhow::Result<()> {
    let Some(pw) = args.dialplan_db_password.as_deref().map(str::trim) else {
        tracing::warn!("DIALPLAN_DB_PASSWORD is not set: the dialplan can't read the allow-lists, so every call is refused");
        return Ok(());
    };
    anyhow::ensure!(config::dialplan_password_ok(pw), "DIALPLAN_DB_PASSWORD must be 32-128 hex characters (openssl rand -hex 24)");
    let mut tx = pool.begin().await?;
    for sql in DIALPLAN_GRANTS {
        sqlx::query(sql).execute(&mut *tx).await.context("making the dialplan role and its grants")?;
    }
    sqlx::query(&format!("ALTER ROLE chalkphone_dialplan WITH LOGIN PASSWORD '{pw}'"))
        .execute(&mut *tx)
        .await
        .context("enabling the dialplan role")?;
    tx.commit().await?;
    Ok(())
}

#[tokio::main]
async fn main() -> anyhow::Result<()> {
    tracing_subscriber::fmt()
        .with_env_filter(tracing_subscriber::EnvFilter::try_from_default_env().unwrap_or_else(|_| "info,sqlx=warn".into()))
        .with_writer(std::io::stderr)
        // Plain text in container logs: fail2ban reads `auth failed ip=...` lines (guard.rs).
        .with_ansi(std::io::IsTerminal::is_terminal(&std::io::stderr()))
        .init();

    match Cli::parse().command {
        Command::Serve { db, dialplan, pepper, sip, ca, site, serve, alert } => {
            let pool = connect(&db).await?;
            MIGRATOR.run(&pool).await.context("running migrations")?;
            enable_dialplan_login(&pool, &dialplan).await?;
            let mut sip = sip;
            if sip.sip_host.as_deref().is_none_or(str::is_empty) {
                sip.sip_host = config::url_host(&site.public_url);
            }
            let changed = accounts::sync_endpoints(&pool, &sip).await.context("matching accounts to SIP_MODE")?;
            tracing::info!(mode = ?sip.sip_mode, srtp = sip.srtp(), changed, "SIP accounts follow the mode");
            let ca = ca.load()?;
            match &ca {
                Some(ca) => tracing::info!(expires = %ca.not_after(), "signing phone certificates"),
                None if sip.phone_tls() => {
                    tracing::warn!("SIP_MODE=internet but no issuing CA in ISSUING_CA_DIR: phones can't be set up")
                }
                None => {}
            }
            tokio::spawn(monitor::run(pool.clone(), alert));
            let state = http::AppState {
                pool,
                ca: ca.map(Arc::new),
                pepper: Arc::new(pepper.load()?),
                sip: Arc::new(sip),
                sessions: Default::default(),
                secure_cookie: site.public_url.starts_with("https://"),
                guard: Default::default(),
            };
            let listener = tokio::net::TcpListener::bind(serve.listen).await?;
            tracing::info!(listen = %serve.listen, "serving");
            // The peer address feeds guard.rs's limits (X-Forwarded-For only from a loopback proxy).
            let app = http::router(state, serve.static_dir.as_deref())
                .into_make_service_with_connect_info::<std::net::SocketAddr>();
            axum::serve(listener, app)
                .with_graceful_shutdown(async {
                    let _ = tokio::signal::ctrl_c().await;
                })
                .await?;
        }
        Command::Migrate { db, dialplan } => {
            let pool = connect(&db).await?;
            MIGRATOR.run(&pool).await.context("running migrations")?;
            enable_dialplan_login(&pool, &dialplan).await?;
            println!("Migrations applied.");
        }
        Command::Admin { db, cmd: AdminCmd::Add { username } } => {
            let pool = connect(&db).await?;
            let password = prompt_new_password()?;
            let id = admin::add_admin(&pool, &username, &password).await?;
            println!("Admin {username} added ({id}).");
        }
        Command::Household { db, pepper, site, cmd } => {
            let pool = connect(&db).await?;
            let pepper = pepper.load()?;
            match cmd {
                HouseholdCmd::List => print_households(&admin::list_households(&pool, None).await?),
                HouseholdCmd::Find { number, email } => {
                    let id = match (number, email) {
                        (Some(n), false) => admin::find_by_number(&pool, &n).await?,
                        (None, true) => admin::find_by_email(&pool, &pepper, &prompt("Parent's email")?).await?,
                        _ => anyhow::bail!("give a number or --email"),
                    };
                    print_households(&admin::list_households(&pool, Some(id)).await?);
                }
                HouseholdCmd::Add => {
                    let email = prompt("First parent's email")?;
                    let h = admin::add_household(&pool, &pepper, &email, None).await?;
                    print_handover(&h, &site.public_url, "First-login");
                }
                HouseholdCmd::Remove { id } => {
                    let typed = prompt(&format!("Type the household id again to remove {id} and everything it owns"))?;
                    anyhow::ensure!(typed == id.to_string(), "ids differ; nothing removed");
                    admin::remove_household(&pool, id, None).await?;
                    println!("Household {id} removed.");
                }
            }
        }
        Command::Account { db, cmd } => {
            let pool = connect(&db).await?;
            let (number, enabled) = match cmd {
                AccountCmd::Disable { number } => (number, false),
                AccountCmd::Enable { number } => (number, true),
            };
            admin::set_account_enabled(&pool, &number, enabled, None).await?;
            println!("{number} turned {}.", if enabled { "on" } else { "off" });
        }
        Command::Parent { db, pepper, site, cmd } => {
            let pool = connect(&db).await?;
            let pepper = pepper.load()?;
            let email = prompt("Parent's email")?;
            match cmd {
                ParentCmd::Reset => {
                    let h = admin::reset_parent(&pool, &pepper, &email, None).await?;
                    print_handover(&h, &site.public_url, "Reset (clears the household's names)");
                }
                ParentCmd::Remove => {
                    admin::remove_parent(&pool, &pepper, &email, None).await?;
                    println!("Parent removed.");
                }
            }
        }
    }
    Ok(())
}
