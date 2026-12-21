-- Read-only role for the dialplan's func_odbc lookups (data-model §3, asterisk.md §4).
-- No login here: the management service sets the password from DIALPLAN_DB_PASSWORD and enables login.
-- Roles are cluster-wide, so another database on the same cluster may have made it already.
-- Verifies: DS-MGT-002 (data-model) [FR-CAL-002] (the dialplan can read only the allow-list views)
DO $$
BEGIN
    IF NOT EXISTS (SELECT FROM pg_roles WHERE rolname = 'chalkphone_dialplan') THEN
        CREATE ROLE chalkphone_dialplan NOLOGIN;
    END IF;
END $$;

GRANT USAGE ON SCHEMA app TO chalkphone_dialplan;
GRANT SELECT ON app.v_kind, app.v_speed_dial, app.v_hotline, app.v_is_emergency, app.v_can_call, app.v_can_receive
    TO chalkphone_dialplan;
