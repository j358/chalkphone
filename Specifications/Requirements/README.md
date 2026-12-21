# Requirements

**WHAT** ChalkPhone must do: observable behaviour, not mechanism. Mechanism goes in [Design/](../Design/); rationale in [Decisions/](../Decisions/).

| File | Content |
|---|---|
| [FR-registry.json](FR-registry.json) | Every FR: title, label, domain file, architecture components, design items, tests, status |
| [domain/calling.md](domain/calling.md) | `FR-CAL`: who can call whom, call progress, codecs |
| [domain/phone-device.md](domain/phone-device.md) | `FR-PHN`: handset, buttons, keypad, sound, light, connectivity |
| [domain/management.md](domain/management.md) | `FR-MGT`: the parent web app |
| [domain/security-and-privacy.md](domain/security-and-privacy.md) | `FR-SEC`: accounts, exposure, encryption, provisioning secrets |
| [domain/operations.md](domain/operations.md) | `FR-OPS`: backups, rebuild, monitoring |
| [_template/](_template/) | Domain spec template with the authoring checklist |

## Writing an FR

- Tag the normative sentence: `**[FR-XXX-NNN]** The phone ...`. One concrete, testable claim per tag, in the active voice.
- Numbers carry units and limits. Unknowns stay visible inline: *(TBD: reason; decide when building X)*.
- Add the registry entry in the same change; `trace.py --check` enforces both directions (checks A and B).
- Never delete an FR: set `status: withdrawn` and prefix the title with `[WITHDRAWN]`.
- Numbers within a domain are never reused.
