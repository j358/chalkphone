//! Hashing, key wrapping and secret generation (Design/backend/account-data-protection.md).
//! Nothing here logs; callers must not log inputs either.

use std::sync::OnceLock;

use argon2::password_hash::{PasswordHash, PasswordHasher, PasswordVerifier, SaltString};
use argon2::Argon2;
use chacha20poly1305::aead::{Aead, KeyInit, Payload};
use chacha20poly1305::{XChaCha20Poly1305, XNonce};
use data_encoding::BASE32_NOPAD;
use hmac::{Hmac, Mac};
use md5::{Digest as _, Md5};
use rand::rngs::OsRng;
use rand::RngCore;
use sha2::Sha256;
use zeroize::Zeroizing;

pub type Key = Zeroizing<[u8; 32]>;

pub fn random_bytes<const N: usize>() -> [u8; N] {
    let mut b = [0u8; N];
    OsRng.fill_bytes(&mut b);
    b
}

pub fn normalise_email(email: &str) -> String {
    email.trim().to_lowercase()
}

// Verifies: DS-SEC-003 (account-data-protection) [FR-SEC-015] (keyed hash only; the pepper is not in the database)
pub fn email_lookup(pepper: &[u8; 32], email: &str) -> [u8; 32] {
    let mut mac = <Hmac<Sha256> as Mac>::new_from_slice(pepper).expect("HMAC takes any key length");
    mac.update(normalise_email(email).as_bytes());
    mac.finalize().into_bytes().into()
}

/// A single-use token: 128 random bits, shown once as base32, stored only as its SHA-256.
pub struct Token {
    pub code: String,
    pub hash: [u8; 32],
}

pub fn new_token() -> Token {
    let raw: [u8; 16] = random_bytes();
    Token { code: BASE32_NOPAD.encode(&raw).to_lowercase(), hash: Sha256::digest(raw).into() }
}

/// Hash of a token as typed or taken from a link. Case, spaces and dashes are ignored.
pub fn token_hash(code: &str) -> Option<[u8; 32]> {
    let cleaned: String =
        code.chars().filter(|c| !c.is_whitespace() && *c != '-').collect::<String>().to_uppercase();
    let raw = BASE32_NOPAD.decode(cleaned.as_bytes()).ok()?;
    (raw.len() == 16).then(|| Sha256::digest(&raw).into())
}

// Verifies: DS-MGT-001 (management-api) [FR-SEC-003] (argon2id password hashes)
pub fn hash_password(password: &str) -> String {
    let salt = SaltString::generate(&mut OsRng);
    Argon2::default().hash_password(password.as_bytes(), &salt).expect("argon2 with default params").to_string()
}

pub fn verify_password(hash: &str, password: &str) -> bool {
    PasswordHash::new(hash).is_ok_and(|h| Argon2::default().verify_password(password.as_bytes(), &h).is_ok())
}

/// Spend the same time as a real check when there is no parent to check against.
pub fn verify_dummy(password: &str) {
    static DUMMY: OnceLock<String> = OnceLock::new();
    let hash = DUMMY.get_or_init(|| hash_password(&hex::encode(random_bytes::<16>())));
    let _ = verify_password(hash, password);
}

pub fn derive_kek(password: &str, salt: &[u8]) -> Key {
    let mut out = Zeroizing::new([0u8; 32]);
    Argon2::default().hash_password_into(password.as_bytes(), salt, out.as_mut()).expect("argon2 output length");
    out
}

pub fn new_key() -> Key {
    Zeroizing::new(random_bytes())
}

/// XChaCha20-Poly1305 with a random nonce; output is nonce ‖ ciphertext.
pub fn seal(key: &[u8; 32], plaintext: &[u8], aad: &[u8]) -> Vec<u8> {
    let nonce: [u8; 24] = random_bytes();
    let ct = XChaCha20Poly1305::new(key.into())
        .encrypt(XNonce::from_slice(&nonce), Payload { msg: plaintext, aad })
        .expect("encryption of in-memory data");
    [nonce.as_slice(), &ct].concat()
}

pub fn open(key: &[u8; 32], sealed: &[u8], aad: &[u8]) -> Option<Zeroizing<Vec<u8>>> {
    if sealed.len() < 24 {
        return None;
    }
    let (nonce, ct) = sealed.split_at(24);
    XChaCha20Poly1305::new(key.into())
        .decrypt(XNonce::from_slice(nonce), Payload { msg: ct, aad })
        .ok()
        .map(Zeroizing::new)
}

// Verifies: DS-SEC-003 (account-data-protection) [FR-SEC-016, FR-SEC-017] (household key stored only wrapped per parent)
pub fn wrap_key(kek: &[u8; 32], key: &[u8; 32], parent_id: &uuid::Uuid) -> Vec<u8> {
    seal(kek, key, parent_id.as_bytes())
}

pub fn unwrap_key(kek: &[u8; 32], wrapped: &[u8], parent_id: &uuid::Uuid) -> Option<Key> {
    let plain = open(kek, wrapped, parent_id.as_bytes())?;
    let arr: [u8; 32] = plain.as_slice().try_into().ok()?;
    Some(Zeroizing::new(arr))
}

// Verifies: DS-MGT-001 (management-api) [FR-SEC-001] (128 random bits per SIP account)
pub fn sip_password() -> Zeroizing<String> {
    Zeroizing::new(hex::encode(random_bytes::<16>()))
}

/// Asterisk `auth_type=md5` credential: MD5(username:realm:password), lower-case hex.
pub fn md5_cred(username: &str, realm: &str, password: &str) -> String {
    hex::encode(Md5::digest(format!("{username}:{realm}:{password}")))
}

#[cfg(test)]
mod tests {
    use super::*;

    // Tests: DS-SEC-003 (account-data-protection) [FR-SEC-015] (lookup ignores case and surrounding space)
    #[test]
    fn email_lookup_normalises() {
        let pepper = [7u8; 32];
        assert_eq!(email_lookup(&pepper, "  Kid.Parent@Example.org "), email_lookup(&pepper, "kid.parent@example.org"));
        assert_ne!(email_lookup(&pepper, "a@example.org"), email_lookup(&[8u8; 32], "a@example.org"));
    }

    #[test]
    fn token_round_trip_tolerates_typing() {
        let t = new_token();
        assert_eq!(t.code.len(), 26);
        assert_eq!(token_hash(&t.code), Some(t.hash));
        let typed = format!("{}-{} {}", t.code[..8].to_uppercase(), &t.code[8..16], &t.code[16..]);
        assert_eq!(token_hash(&typed), Some(t.hash));
        assert_eq!(token_hash("not a token"), None);
        assert_eq!(token_hash(&t.code[..20]), None);
    }

    #[test]
    fn password_hash_verifies() {
        let h = hash_password("correct horse");
        assert!(h.starts_with("$argon2id$"));
        assert!(verify_password(&h, "correct horse"));
        assert!(!verify_password(&h, "wrong horse"));
        assert!(!verify_password("garbage", "correct horse"));
    }

    // Tests: DS-SEC-003 (account-data-protection) [FR-SEC-016] (wrapped key opens only with its KEK and parent)
    #[test]
    fn key_wrap_binds_kek_and_parent() {
        let salt = random_bytes::<16>();
        let kek = derive_kek("pw one", &salt);
        let hk = new_key();
        let parent = uuid::Uuid::new_v4();
        let wrapped = wrap_key(&kek, &hk, &parent);
        assert_eq!(unwrap_key(&kek, &wrapped, &parent).as_deref(), Some(&*hk));
        assert!(unwrap_key(&derive_kek("pw two", &salt), &wrapped, &parent).is_none());
        assert!(unwrap_key(&kek, &wrapped, &uuid::Uuid::new_v4()).is_none());
    }

    #[test]
    fn md5_cred_matches_reference() {
        // printf '1234:asterisk:secret' | md5sum
        assert_eq!(md5_cred("1234", "asterisk", "secret"), "9aca083afc2d4343949b265131e8fefa");
        assert_eq!(sip_password().len(), 32);
    }
}
