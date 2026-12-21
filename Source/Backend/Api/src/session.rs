//! Parent sessions, held in this process's memory only (account-data-protection §3): the household key never
//! reaches the database or the cookie, and a restart ends every session.

use std::collections::HashMap;
use std::sync::Mutex;
use std::time::{Duration, Instant};

use sha2::{Digest, Sha256};
use uuid::Uuid;

use crate::crypto::{self, Key};

pub const COOKIE: &str = "chalkphone_session";
const IDLE: Duration = Duration::from_secs(12 * 3600);

#[derive(Clone)]
pub struct Session {
    pub parent_id: Uuid,
    pub household_id: Uuid,
    /// None when the household's names are locked (another parent reset their password).
    pub hk: Option<Key>,
    last_seen: Instant,
}

#[derive(Default)]
pub struct SessionStore {
    inner: Mutex<HashMap<[u8; 32], Session>>,
}

fn key_of(cookie: &str) -> [u8; 32] {
    Sha256::digest(cookie.as_bytes()).into()
}

// Verifies: DS-SEC-003 (account-data-protection) [FR-SEC-017] (names readable only in a live session)
impl SessionStore {
    /// Starts a session and returns the cookie value.
    pub fn create(&self, parent_id: Uuid, household_id: Uuid, hk: Option<Key>) -> String {
        let cookie = hex::encode(crypto::random_bytes::<32>());
        let session = Session { parent_id, household_id, hk, last_seen: Instant::now() };
        let mut map = self.inner.lock().unwrap();
        map.retain(|_, s| s.last_seen.elapsed() < IDLE);
        map.insert(key_of(&cookie), session);
        cookie
    }

    pub fn get(&self, cookie: &str) -> Option<Session> {
        let mut map = self.inner.lock().unwrap();
        let key = key_of(cookie);
        match map.get_mut(&key) {
            Some(s) if s.last_seen.elapsed() < IDLE => {
                s.last_seen = Instant::now();
                Some(s.clone())
            }
            Some(_) => {
                map.remove(&key);
                None
            }
            None => None,
        }
    }

    pub fn remove(&self, cookie: &str) {
        self.inner.lock().unwrap().remove(&key_of(cookie));
    }

    /// Ends every session of a household, e.g. after a reset replaced its key.
    pub fn remove_household(&self, household_id: Uuid) {
        self.inner.lock().unwrap().retain(|_, s| s.household_id != household_id);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn create_get_remove() {
        let store = SessionStore::default();
        let (p, h) = (Uuid::new_v4(), Uuid::new_v4());
        let c = store.create(p, h, Some(crypto::new_key()));
        assert_eq!(store.get(&c).map(|s| s.parent_id), Some(p));
        assert!(store.get("nope").is_none());
        store.remove_household(h);
        assert!(store.get(&c).is_none());
    }
}
