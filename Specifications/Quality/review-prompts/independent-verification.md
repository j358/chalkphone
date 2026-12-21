# Independent Verification Review

Give this to a reviewer (agent or human) who didn't write the change. The question is whether the code does what the requirement **means**, not just what it literally says.

## Steps

For each changed file:

1. Find its `Verifies:` annotations, e.g. `// Verifies: DS-PHN-004 (call-controls) [FR-CAL-010]`.
2. Look up each FR in `Specifications/Requirements/FR-registry.json`, then read its tagged sentence in the `domain` file it names.
3. Read the code.
4. Give a verdict:
   - **YES**: the code meets the FR's intent.
   - **PARTIAL**: it meets part of it; say what's missing.
   - **NO**: it doesn't; say where it falls short.

Also flag any FR the change clearly touches but doesn't annotate.

## Out of scope

Style, naming, performance and test quality. Don't suggest improvements beyond what the spec requires.

## Output

| File | FR | Verdict | Notes |
|---|---|---|---|
| `Source/PhoneClient/main/buttons.c` | FR-CAL-010 | YES | Long press fires at 1 s and dials the last party |
| `Source/Backend/Asterisk/conf/extensions.conf` | FR-CAL-004 | PARTIAL | Blocks the call but hangs up without the 3 s rejection tone |
