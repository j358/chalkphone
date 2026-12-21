-- Removing a link, however it goes (the API, an account or household removal, or by hand), deletes both
-- households' grants for the pair and clears speed dials and hotlines across it (data-model.md).
-- Verifies: DS-MGT-002 (data-model) [FR-MGT-017] (an unlinked pair keeps no grants, speed dials or hotlines)
CREATE FUNCTION app.clear_unlinked_pair() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
    DELETE FROM app.grants
     WHERE (owner_number = OLD.a_number AND other_number = OLD.b_number)
        OR (owner_number = OLD.b_number AND other_number = OLD.a_number);
    DELETE FROM app.speed_dials
     WHERE (phone_number = OLD.a_number AND target_number = OLD.b_number)
        OR (phone_number = OLD.b_number AND target_number = OLD.a_number);
    UPDATE app.accounts SET hotline = NULL
     WHERE (number = OLD.a_number AND hotline = OLD.b_number)
        OR (number = OLD.b_number AND hotline = OLD.a_number);
    RETURN NULL;
END $$;

CREATE TRIGGER links_clear_pair AFTER DELETE ON app.links
    FOR EACH ROW EXECUTE FUNCTION app.clear_unlinked_pair();

-- Share links are looked up by the account they offer when it's removed, and swept when they expire.
CREATE INDEX ON app.share_links (offered_number);
CREATE INDEX ON app.share_links (expires_at) WHERE accepted_by_household IS NULL;
