# ChalkPhone: Agent Instructions

## What this repo is

ChalkPhone: kids' phones (ESP32‑S3 + USB handset), an Asterisk SIP service (self‑hosted, or one hosted server for many households), and a parent web app. It started as KidPhone; see [Specifications/00-context.md](Specifications/00-context.md).

## Process: light Spec-Driven Development

Read [Specifications/Quality/README.md](Specifications/Quality/README.md) before changing behaviour. In short:

1. **Spec first.** New or changed behaviour starts as `**[FR-XXX-NNN]**` statements in `Specifications/Requirements/domain/*.md`, with matching entries in `FR-registry.json`.
2. **Decisions get an ADR** in `Specifications/Decisions/` before the code, when there were real alternatives.
3. **Design** in `Specifications/Design/`, bound to FRs through `DS-registry.json`. No language‑specific code in design docs.
4. **Code** carries `Verifies: DS-XXX-NNN (label) [FR-XXX-NNN]` annotations (`//`, `#`, `;` or `--` to suit the file). Tests carry `Tests:`.
5. **Status** `implemented` only when the code is annotated; `trace.py --check` enforces it.
6. **Run** `python Specifications/Quality/trace.py --check` before committing; `--generate-trace` to refresh `Specifications/TRACE.md` (never hand‑edit it).

Changes to `Specifications/` or this file need the owner's review. Don't merge spec or process changes on agent review alone.

## Rules that bite here

- **Persisted identifiers stay `kidphone`:** the compose project name, DB name and user, dialplan context, the `~/kidphone` deploy directory, and the firmware NVS namespace. Renaming any of them breaks the live stack or loses device data ([ADR-010](Specifications/Decisions/ADR-010-rename-to-chalkphone.md)). Everything else is ChalkPhone.
- **Personal data stays unreadable:** never store, log or print a parent's email or any household's names in plaintext; routing data only ([ADR-012](Specifications/Decisions/ADR-012-minimal-account-data.md)).
- **Secrets never enter git:** `secrets.h`, `.env`, `provisioning/` (its XML and QR codes contain SIP passwords). Check `git status` before committing.
- **No deployment specifics in tracked files.** The repo may go public. Host names, IPs, usernames, paths, subnets and router details stay with the operator, outside this repo (a gitignored `Plans/` at most), never in `Specifications/`, `Source/` or READMEs. Specs describe what a server needs, not where ours runs or when. Code takes addresses from `menuconfig`, `.env` or the environment.
- **Deployed config:** stop and ask before changing anything that deploys to the live server, and before running commands on it. State the effect on the running stack.
- **Firmware audio needs the optimised build.** Don't drop `CONFIG_COMPILER_OPTIMIZATION_PERF`.
- **Handset quirks are real:** never send HID `GET_REPORT`; read the report descriptor before expecting button reports; no USB hubs ([handsets.md](Specifications/Architecture/hardware/handsets.md)).
- **Label claims** as verified (you ran it), reasoned (you read the code) or unverified. Hardware behaviour can't be verified without the device. Say so.

## Layout

```text
Specifications/   00-context, Requirements/, Architecture/, Design/, Decisions/, Quality/, TRACE.md
Source/           PhoneClient/ (ESP-IDF), Backend/ (Asterisk, compose, scripts, Api/), Database/, Frontend/
Tests/            cross-component tests
Tools/            serial capture, hardware spikes, drawings/ (Help page pictures from the case)
Hardware/         Case/ (the printed case's STL parts)
```

## Git

- The shell starts at the repo root; don't prefix git commands with `cd`.
- Commit messages inline: `git commit -m "..."`.
