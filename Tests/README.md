# Tests

Cross‑component tests live here; component unit tests live next to their code. Mark each test with a `Tests:` annotation:

```text
// Tests: DS-PHN-002 (audio-pipeline) [FR-CAL-019] (G.722 encode matches reference vectors)
```

| Tier | Location | Status |
|---|---|---|
| Unit | Next to the code (`Source/PhoneClient/test/`, `cargo test` in `Source/Backend/Api`, `Source/Frontend`) | Backend/Api: pure unit tests, plus service tests against Postgres when `TEST_DATABASE_URL` is set ([Api README](../Source/Backend/Api/README.md)) |
| Integration | `Tests/integration/`: compose stack + scripted SIP clients against seeded rows | [internet-mode](integration/internet-mode/README.md): mutual TLS, SRTP, no 5060, turning accounts off |
| System | Manual, real phone + Linphone | Calls, setup, allow‑lists |

Few cross-component tests exist yet. [TRACE.md](../Specifications/TRACE.md) lists every implemented FR without one. Good first candidates are in each design doc's *Tests* section.
