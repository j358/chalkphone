-- A household's name for a linked account goes with the link: once unlinked there is nothing left to name
-- (account-data-protection §4). Replaces the function behind the links_clear_pair trigger.
-- Verifies: DS-MGT-002 (data-model) [FR-MGT-017] (no name outlives the link it was for)
CREATE OR REPLACE FUNCTION app.clear_unlinked_pair() RETURNS trigger LANGUAGE plpgsql AS $$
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
    -- Each side's name for the other, unless another link still makes it visible to that household.
    DELETE FROM app.account_names n
     USING app.accounts mine
     WHERE n.number IN (OLD.a_number, OLD.b_number)
       AND mine.number IN (OLD.a_number, OLD.b_number) AND mine.number <> n.number
       AND n.household_id = mine.household_id
       AND NOT EXISTS (SELECT 1 FROM app.accounts o WHERE o.number = n.number AND o.household_id = n.household_id)
       AND NOT EXISTS (SELECT 1 FROM app.links l
                         JOIN app.accounts m ON m.number IN (l.a_number, l.b_number) AND m.household_id = n.household_id
                        WHERE n.number IN (l.a_number, l.b_number) AND m.number <> n.number);
    RETURN NULL;
END $$;

-- Names left over from links removed before this migration.
DELETE FROM app.account_names n
 WHERE NOT EXISTS (SELECT 1 FROM app.accounts o WHERE o.number = n.number AND o.household_id = n.household_id)
   AND NOT EXISTS (SELECT 1 FROM app.links l
                     JOIN app.accounts m ON m.number IN (l.a_number, l.b_number) AND m.household_id = n.household_id
                    WHERE n.number IN (l.a_number, l.b_number) AND m.number <> n.number);
