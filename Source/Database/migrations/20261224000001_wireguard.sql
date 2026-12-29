-- Contacts' apps over WireGuard (wireguard.md §2, §3, §5).

-- The server's public key, published by the wireguard service, which alone holds the private key.
CREATE TABLE app.wg_server (
    id          boolean PRIMARY KEY DEFAULT true CHECK (id),
    public_key  text NOT NULL CHECK (public_key ~ '^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw048]=$'),
    updated_at  timestamptz NOT NULL DEFAULT now()
);

-- One tunnel per contact account. Only the public key is kept; the private key went out once (FR-SEC-023).
-- Verifies: DS-SEC-004 (wireguard) [FR-SEC-023] (the contact's private key has no column)
CREATE TABLE app.wg_peers (
    number          text PRIMARY KEY REFERENCES app.accounts ON DELETE CASCADE,
    public_key      text NOT NULL UNIQUE CHECK (public_key ~ '^[A-Za-z0-9+/]{42}[AEIMQUYcgkosw048]=$'),
    address         inet NOT NULL UNIQUE CHECK (family(address) = 4 AND masklen(address) = 32),
    created_at      timestamptz NOT NULL DEFAULT now(),
    last_handshake  timestamptz
);

-- What the wireguard service applies: enabled accounts' peers only, so turning a contact off closes its tunnel
-- at the next sync (FR-SEC-023).
CREATE VIEW app.v_wg_peers AS
    SELECT p.public_key, host(p.address) AS address
      FROM app.wg_peers p JOIN app.accounts a ON a.number = p.number
     WHERE a.enabled;

-- The wireguard service's only writes, through functions that check what they are given.
CREATE FUNCTION app.wg_set_server_key(key text) RETURNS void
    LANGUAGE sql SECURITY DEFINER SET search_path = app, pg_temp AS $$
    INSERT INTO app.wg_server (id, public_key) VALUES (true, key)
    ON CONFLICT (id) DO UPDATE SET public_key = EXCLUDED.public_key, updated_at = now()
     WHERE app.wg_server.public_key IS DISTINCT FROM EXCLUDED.public_key;
$$;

CREATE FUNCTION app.wg_set_handshake(key text, at timestamptz) RETURNS void
    LANGUAGE sql SECURITY DEFINER SET search_path = app, pg_temp AS $$
    UPDATE app.wg_peers SET last_handshake = at
     WHERE public_key = key AND last_handshake IS DISTINCT FROM at AND at <= now() + interval '1 minute';
$$;

REVOKE ALL ON FUNCTION app.wg_set_server_key(text), app.wg_set_handshake(text, timestamptz) FROM PUBLIC;

-- Linphone's one-time settings links (wireguard.md §5): the token's SHA-256 only (FR-SEC-012).
CREATE TABLE app.provisioning_tokens (
    token_hash  bytea PRIMARY KEY CHECK (length(token_hash) = 32),
    number      text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    expires_at  timestamptz NOT NULL,
    used_at     timestamptz
);
CREATE INDEX ON app.provisioning_tokens (number);

-- The wireguard service's role: reads the peer view, calls the two functions, nothing else. No login here: the
-- management service sets its password from WG_DB_PASSWORD at start, as for the dialplan's role.
DO $$
BEGIN
    IF NOT EXISTS (SELECT FROM pg_roles WHERE rolname = 'chalkphone_wg') THEN
        CREATE ROLE chalkphone_wg NOLOGIN;
    END IF;
END $$;
GRANT USAGE ON SCHEMA app TO chalkphone_wg;
GRANT SELECT ON app.v_wg_peers TO chalkphone_wg;
GRANT EXECUTE ON FUNCTION app.wg_set_server_key(text), app.wg_set_handshake(text, timestamptz) TO chalkphone_wg;
