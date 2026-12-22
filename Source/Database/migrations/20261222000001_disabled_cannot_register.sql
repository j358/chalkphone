-- Disabling an account refuses its registration as well as its calls (tls-and-srtp §5, FR-SEC-004).
-- Asterisk refuses every REGISTER for an AOR whose max_contacts is 0, reading it per request (realtime, no
-- cache). Calls are already refused both ways: the dialplan views skip disabled accounts (data-model §3).
-- Re-enabling restores max_contacts 1, as the management service writes it; no new credentials are needed.
-- Verifies: DS-SEC-002 (tls-front-door) [FR-SEC-004] (a disabled account can't register; re-enabling restores it)
CREATE FUNCTION app.aor_follows_enabled() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    UPDATE public.ps_aors SET max_contacts = CASE WHEN NEW.enabled THEN 1 ELSE 0 END WHERE id = NEW.number;
    RETURN NULL;
END $$;

CREATE TRIGGER accounts_enabled_aor AFTER UPDATE OF enabled ON app.accounts
    FOR EACH ROW WHEN (OLD.enabled IS DISTINCT FROM NEW.enabled) EXECUTE FUNCTION app.aor_follows_enabled();

UPDATE public.ps_aors SET max_contacts = 0 WHERE id IN (SELECT number FROM app.accounts WHERE NOT enabled);
