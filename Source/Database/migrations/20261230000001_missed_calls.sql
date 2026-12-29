-- Missed calls (ADR-019, data-model §2): the latest missed caller per phone, routing data only (two numbers and a
-- time, ADR-012). The dialplan writes it through the functions below; the web service turns each change into the
-- phone's message-waiting state and deletes rows older than 7 days.
-- Verifies: DS-MGT-002 (data-model) [FR-CAL-025, FR-CAL-028] (one missed caller per phone, cleared by a callback, kept 7 days)
CREATE TABLE app.missed_calls (
    phone_number  text PRIMARY KEY REFERENCES app.accounts ON DELETE CASCADE,
    caller_number text NOT NULL REFERENCES app.accounts ON DELETE CASCADE,
    at            timestamptz NOT NULL DEFAULT now()
);

-- Every change wakes the web service with the phone's number.
CREATE FUNCTION app.missed_calls_notify() RETURNS trigger
    LANGUAGE plpgsql AS $$
BEGIN
    PERFORM pg_notify('missed', COALESCE(NEW.phone_number, OLD.phone_number));
    RETURN NULL;
END $$;

CREATE TRIGGER missed_calls_notify AFTER INSERT OR UPDATE OR DELETE ON app.missed_calls
    FOR EACH ROW EXECUTE FUNCTION app.missed_calls_notify();

-- The dialplan's only writes. Each returns '1' so func_odbc reads a row back.
-- A newer missed call replaces the older one; only a phone can have a missed call.
CREATE FUNCTION app.note_missed(phone text, caller text) RETURNS text
    LANGUAGE sql SECURITY DEFINER SET search_path = app, pg_temp AS $$
    INSERT INTO app.missed_calls (phone_number, caller_number)
    SELECT p.number, c.number FROM app.accounts p, app.accounts c
     WHERE p.number = phone AND p.kind = 'phone' AND c.number = caller AND c.number <> p.number
    ON CONFLICT (phone_number) DO UPDATE SET caller_number = EXCLUDED.caller_number, at = now();
    SELECT '1';
$$;

-- An answered call between the phone and that party clears it.
CREATE FUNCTION app.clear_missed(phone text, party text) RETURNS text
    LANGUAGE sql SECURITY DEFINER SET search_path = app, pg_temp AS $$
    DELETE FROM app.missed_calls WHERE phone_number = phone AND caller_number = party;
    SELECT '1';
$$;

-- Dialling `missed`: returns the caller and clears it at once, answered or not (FR-CAL-028). Nothing older than
-- 7 days is returned.
CREATE FUNCTION app.take_missed(phone text) RETURNS text
    LANGUAGE sql SECURITY DEFINER SET search_path = app, pg_temp AS $$
    DELETE FROM app.missed_calls WHERE phone_number = phone
    RETURNING CASE WHEN at > now() - interval '7 days' THEN caller_number END;
$$;

REVOKE ALL ON FUNCTION app.note_missed(text, text), app.clear_missed(text, text), app.take_missed(text) FROM PUBLIC;

DO $$
BEGIN
    IF NOT EXISTS (SELECT FROM pg_roles WHERE rolname = 'chalkphone_dialplan') THEN
        CREATE ROLE chalkphone_dialplan NOLOGIN;
    END IF;
END $$;
GRANT EXECUTE ON FUNCTION app.note_missed(text, text), app.clear_missed(text, text), app.take_missed(text)
    TO chalkphone_dialplan;
