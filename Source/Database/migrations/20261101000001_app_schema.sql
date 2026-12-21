-- ChalkPhone app schema. Design: Specifications/Design/database/data-model.md (DS-MGT-002).
-- Asterisk owns `public` (its realtime tables, created by dbmigrate); this file never touches their layout.
-- Editable until S3 passes: the live database starts from zero (2026-11-01).

CREATE SCHEMA app;

-- Verifies: DS-MGT-001 (management-api) [FR-SEC-014] (households hold no name or address)
CREATE TABLE app.households (
    id         uuid PRIMARY KEY,
    created_at timestamptz NOT NULL DEFAULT now()
);

-- Verifies: DS-MGT-002 (data-model) [FR-MGT-022] (operator logins, separate from parents)
CREATE TABLE app.admins (
    id            uuid PRIMARY KEY,
    username      text NOT NULL UNIQUE CHECK (username ~ '^[a-z0-9][a-z0-9._-]{1,31}$'),
    password_hash text NOT NULL,
    created_at    timestamptz NOT NULL DEFAULT now()
);

-- No plaintext email: only HMAC-SHA256(pepper, normalised email). Password columns are NULL until first login.
CREATE TABLE app.parents (
    id            uuid PRIMARY KEY,
    household_id  uuid NOT NULL REFERENCES app.households ON DELETE CASCADE,
    email_lookup  bytea NOT NULL UNIQUE CHECK (length(email_lookup) = 32),
    password_hash text,
    kek_salt      bytea,
    wrapped_hk    bytea,
    name_ct       bytea,
    created_at    timestamptz NOT NULL DEFAULT now(),
    CHECK ((password_hash IS NULL) = (kek_salt IS NULL))
);
CREATE INDEX ON app.parents (household_id);

-- Every number ever issued. Accounts come and go; numbers stay here, so they are never reused.
-- Verifies: DS-MGT-002 (data-model) [FR-MGT-012] (server-wide numbers, never reused)
CREATE TABLE app.numbers (
    number    text PRIMARY KEY CHECK (number ~ '^[1-9][0-9]{3,6}$'),
    issued_at timestamptz NOT NULL DEFAULT now()
);

CREATE TABLE app.accounts (
    number       text PRIMARY KEY REFERENCES app.numbers,
    household_id uuid NOT NULL REFERENCES app.households ON DELETE CASCADE,
    kind         text NOT NULL CHECK (kind IN ('phone', 'contact')),
    hotline      text REFERENCES app.accounts ON DELETE SET NULL,
    enabled      boolean NOT NULL DEFAULT true,
    created_at   timestamptz NOT NULL DEFAULT now(),
    CHECK (hotline IS NULL OR kind = 'phone'),
    CHECK (hotline IS DISTINCT FROM number)
);
CREATE INDEX ON app.accounts (household_id);

-- Each household's own name for any account it can see, encrypted with its household key.
CREATE TABLE app.account_names (
    household_id uuid NOT NULL REFERENCES app.households ON DELETE CASCADE,
    number       text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    name_ct      bytea,
    PRIMARY KEY (household_id, number)
);

-- One row per cross-household pair, a_number < b_number.
CREATE TABLE app.links (
    id         bigint GENERATED ALWAYS AS IDENTITY PRIMARY KEY,
    a_number   text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    b_number   text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    created_at timestamptz NOT NULL DEFAULT now(),
    CHECK (a_number < b_number),
    UNIQUE (a_number, b_number)
);

-- One half of an allow-list pair, owned by owner_number's household.
-- Verifies: DS-MGT-002 (data-model) [FR-MGT-007] (each household sets only its own side)
CREATE TABLE app.grants (
    owner_number text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    other_number text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    can_call     boolean NOT NULL DEFAULT false,
    can_receive  boolean NOT NULL DEFAULT false,
    PRIMARY KEY (owner_number, other_number),
    CHECK (owner_number <> other_number)
);

-- Verifies: DS-MGT-002 (data-model) [FR-CAL-022] (per-server emergency list)
CREATE TABLE app.emergency_numbers (
    code text PRIMARY KEY CHECK (code ~ '^[0-9]{1,7}$')
);
INSERT INTO app.emergency_numbers (code) VALUES ('000'), ('111'), ('112'), ('911'), ('999');

-- Emergency codes are refused by the service when assigning (a CHECK can't read another table).
CREATE TABLE app.speed_dials (
    phone_number  text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    code          text NOT NULL CHECK (code ~ '^[0-9]{1,3}$'),
    target_number text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    PRIMARY KEY (phone_number, code),
    CHECK (phone_number <> target_number)
);

CREATE TABLE app.share_links (
    token_hash            bytea PRIMARY KEY CHECK (length(token_hash) = 32),
    offered_number        text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    offered_can_call      boolean NOT NULL,
    offered_can_receive   boolean NOT NULL,
    expires_at            timestamptz NOT NULL,
    accepted_by_household uuid REFERENCES app.households ON DELETE CASCADE,
    link_id               bigint REFERENCES app.links ON DELETE CASCADE
);

CREATE TABLE app.parent_invites (
    token_hash   bytea PRIMARY KEY CHECK (length(token_hash) = 32),
    household_id uuid NOT NULL REFERENCES app.households ON DELETE CASCADE,
    wrapped_hk   bytea NOT NULL,
    expires_at   timestamptz NOT NULL
);

-- First-login and reset tokens, issued by an admin (ADR-014).
CREATE TABLE app.setup_tokens (
    token_hash       bytea PRIMARY KEY CHECK (length(token_hash) = 32),
    parent_id        uuid NOT NULL REFERENCES app.parents ON DELETE CASCADE,
    purpose          text NOT NULL CHECK (purpose IN ('first_login', 'reset')),
    expires_at       timestamptz NOT NULL,
    created_by_admin uuid REFERENCES app.admins ON DELETE SET NULL
);

-- Removing an account (directly, or by cascade from its household) removes its Asterisk realtime rows in the
-- same transaction, so it stops registering and calling on its next request.
-- Verifies: DS-MGT-002 (data-model) [FR-MGT-005, FR-MGT-023] (account and realtime rows go together)
CREATE FUNCTION app.drop_realtime_rows() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    DELETE FROM public.ps_endpoints WHERE id = OLD.number;
    DELETE FROM public.ps_auths     WHERE id = OLD.number;
    DELETE FROM public.ps_aors      WHERE id = OLD.number;
    RETURN OLD;
END $$;
CREATE TRIGGER accounts_drop_realtime AFTER DELETE ON app.accounts
    FOR EACH ROW EXECUTE FUNCTION app.drop_realtime_rows();

-- Dialplan views (data-model §3). A missing row means "no".
-- Cross-household grants count only while the pair is linked, as defence in depth behind the service.
CREATE VIEW app.v_pair_visible AS
    SELECT a.number AS x, b.number AS y
      FROM app.accounts a JOIN app.accounts b ON a.household_id = b.household_id AND a.number <> b.number
     WHERE a.enabled AND b.enabled
    UNION
    SELECT l.a_number, l.b_number FROM app.links l
      JOIN app.accounts a ON a.number = l.a_number AND a.enabled
      JOIN app.accounts b ON b.number = l.b_number AND b.enabled
    UNION
    SELECT l.b_number, l.a_number FROM app.links l
      JOIN app.accounts a ON a.number = l.a_number AND a.enabled
      JOIN app.accounts b ON b.number = l.b_number AND b.enabled;

-- Verifies: DS-MGT-002 (data-model) [FR-CAL-002, FR-CAL-021] (both sides must allow; fail closed)
CREATE VIEW app.v_can_call AS
    SELECT g.owner_number AS caller, g.other_number AS callee
      FROM app.grants g JOIN app.v_pair_visible p ON p.x = g.owner_number AND p.y = g.other_number
     WHERE g.can_call;

CREATE VIEW app.v_can_receive AS
    SELECT g.owner_number AS callee, g.other_number AS caller
      FROM app.grants g JOIN app.v_pair_visible p ON p.x = g.owner_number AND p.y = g.other_number
     WHERE g.can_receive;

CREATE VIEW app.v_speed_dial AS
    SELECT phone_number AS phone, code, target_number AS target FROM app.speed_dials;

CREATE VIEW app.v_is_emergency AS
    SELECT code FROM app.emergency_numbers;

CREATE VIEW app.v_hotline AS
    SELECT number AS phone, hotline AS target FROM app.accounts WHERE kind = 'phone' AND hotline IS NOT NULL;

CREATE VIEW app.v_kind AS
    SELECT number, kind FROM app.accounts WHERE enabled;
