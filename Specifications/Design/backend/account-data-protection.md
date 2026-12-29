# Account Data Protection (DS-SEC-003)

> **Realises:** [FR-SEC-015 to FR-SEC-017](../../Requirements/domain/security-and-privacy.md#5-personal-data), [FR-MGT-016, FR-MGT-018 to FR-MGT-022, FR-MGT-027, FR-MGT-028](../../Requirements/domain/management.md)
>
> **Decision basis:** [ADR-012 Minimal account data](../../Decisions/ADR-012-minimal-account-data.md), [ADR-014 Admin‑managed households](../../Decisions/ADR-014-admin-managed-households.md)
>
> **Status:** partial. Built: email lookup hash, household key and its wrapping, reset, and names for accounts (own and linked) including share‑link names. Still to come: parents' names, password and email change (§2, §3), and key sharing when adding a parent.

How the management API keeps parents' email addresses and households' names unreadable at rest, while Asterisk still routes on plaintext numbers.

## 1. What is readable

| Data | At rest | Why |
|---|---|---|
| Numbers, household membership, links, allow‑lists, speed dials, hotlines | Plaintext | Asterisk routes on them |
| SIP passwords | `md5` digest credentials in `ps_auths`: `md5_cred = MD5(username:realm:password)`; the plaintext is never stored | Asterisk authenticates with them. The realm is fixed per server: changing it invalidates every credential |
| Parent password | argon2id hash | [FR-SEC-003](../../Requirements/domain/security-and-privacy.md#1-accounts) |
| Parent email | Keyed hash only | §2 |
| Every name (phones, contacts, linked accounts, parents) | Encrypted with the household key | §3 |

## 2. Email lookup hash

```text
normalise(email)   = trim, lower-case (whole address)
email_lookup       = HMAC-SHA256(pepper, normalise(email))      -- unique index
```

- **Pepper:** 32 random bytes in a file (`EMAIL_PEPPER_FILE`, mode 600) in the deploy directory, never in the database, `.env` or the repo. A new server generates it on first boot; the operator keeps one copy offline (a password manager). **It is restored together with the database:** a restored database with a new pepper matches no parent, and every parent needs a new first‑login link. Rotation is deferred.
- **Sign‑in:** compute `email_lookup`, find the parent, verify argon2id. Unknown email and wrong password give the same error and take the same time.
- **First‑login and reset tokens ([FR-MGT-021](../../Requirements/domain/management.md#1-sign-in), [FR-MGT-022](../../Requirements/domain/management.md#11-server-admin)):** an admin types the parent's email; the server computes `email_lookup` (a new parent row for first login, a match for reset) and makes a single‑use token of 128 random bits, stored hashed, valid 72 h for first login and 24 h for reset. It is shown once, as `https://<server>/welcome/<token>` and as the same token in base32 to type. Nothing is mailed; the typed address is not stored or logged.
- **Email change, signed in ([FR-MGT-028](../../Requirements/domain/management.md#1-sign-in)):** the parent sends their password and the new address (the page has them type it twice; the server gets it once). The server verifies the password as at sign‑in, computes the new `email_lookup` and replaces the old one in the same row, in one statement, so the unique index decides a clash. A clash answers `409 email_taken`. That tells a signed‑in parent the address has a login here; it is accepted, because ChalkPhone sends no email to prove ownership, and it is limited as wrong passwords are (management-api §5). Nothing else changes: the household key is wrapped under the password, not the email. The new address is not stored or logged, and the page can't show the old one.

## 3. Household key

```text
household creation:   HK = random 256-bit key
per parent login:     KEK = argon2id(password, kek_salt)        -- kek_salt ≠ password-hash salt
                      wrapped_hk = AEAD-encrypt(KEK, HK)        -- stored on the parent row
each name:            name_ct = AEAD-encrypt(HK, name, aad = household id ‖ row id ‖ column)
                      -- account_names: household id (16 bytes) ‖ number ‖ "|account_names.name_ct"
```

- **AEAD:** XChaCha20‑Poly1305 (random 192‑bit nonce per value). The associated data binds each ciphertext to its row, so ciphertexts can't be swapped between rows.
- **Sign‑in:** derive KEK, unwrap HK, keep HK in the **server‑side session store in memory only**, keyed by session ID; never in the database or the cookie. A server restart ends all sessions ([FR-SEC-017](../../Requirements/domain/security-and-privacy.md#5-personal-data)).
- **First login:** the parent row has no `wrapped_hk` yet. Setting the password makes HK for the household and wraps it. Until then the household has no HK and no names.
- **Password change (signed in, [FR-MGT-027](../../Requirements/domain/management.md#1-sign-in)):** the parent sends the current password and the new one (at least 10 characters; the page has them type it twice). The server verifies the current password as at sign‑in, then in one transaction writes the new argon2id hash, a new `kek_salt`, and `wrapped_hk` rewrapped under the new KEK from the HK in this session. Names are untouched. A session without HK (names locked after another parent's reset) leaves `wrapped_hk` empty; the names stay locked until a key share. The HK comes from the session, not from unwrapping with the old password, so a stale `wrapped_hk` can't overwrite a newer key.
- **Other sessions:** a password or email change ends every other session of that parent, dropping their copies of HK; the session that made the change continues. A reset ends them all.
- **Password reset ([FR-MGT-020](../../Requirements/domain/management.md#6-names)):** when the parent uses an admin's reset token, in one transaction, make a new HK, set every `name_ct` of the household to NULL, wrap the new HK for the resetting parent, and clear the other parents' `wrapped_hk`. Those parents get the new HK through a key‑share link from the resetting parent, the same mechanism as adding a parent. Until then they can still sign in, but their session has no HK: the app shows numbers only, refuses to set names, and says the names are locked until another parent shares the key. Keeping names through a reset stays deferred ([Security and Privacy §6](../../Requirements/domain/security-and-privacy.md#6-deferred)).
- **Adding a parent ([FR-MGT-002](../../Requirements/domain/management.md#1-sign-in)):** the inviting parent's session makes an invite secret `S` (256 bits) and stores `AEAD-encrypt(KDF(S), HK)` with the invite. `S` travels only in the link's `#fragment`. On accepting, the browser posts `S` with the new password; the server unwraps HK, wraps it under the new parent's KEK and deletes the invite.

## 4. Names in share links

- The link is `https://<server>/share/<token>#n=<name>`. The token (128 random bits, stored hashed) identifies the offer; the fragment never reaches the server ([FR-MGT-016](../../Requirements/domain/management.md#5-links-between-households)).
- On opening, the app keeps the name in the tab's `sessionStorage` (so it survives signing in first) and removes the fragment from the address bar. On accepting, the browser sends the name, kept or edited, with the accept request. The server encrypts it with the acceptor's HK like any other name, in the same transaction as the link; a session without HK links unnamed. The offering parent types the suggestion; the app never pre‑fills it with the household's own name.
- **Unlinking drops the names across the link.** Removing a link deletes each household's name for the other side's account, unless another link still shows it to that household.
- **Reopening an accepted link ([FR-MGT-018](../../Requirements/domain/management.md#5-links-between-households)):** the token stays resolvable for the household that accepted it with no time limit, so a signed‑in parent can reapply the fragment's name. Once the link is removed there is no account left to name. Anyone else gets "link expired".

## 5. Tests

- Unit (`crypto.rs`): lookup hash normalisation; key wrap and unwrap bound to the parent.
- Database (`db_tests.rs`): no plaintext email in the parent row; a reset clears names and keeps allow‑lists; a name is stored encrypted, a ciphertext copied to another row doesn't decrypt there, and only an account the household can see can be named; a share link's name is set on accepting and dropped on unlinking.
- Still to add: a whole‑database dump with seeded strings, grepped for plaintext.
