# Design

**HOW (concrete):** one doc per design item in [DS-registry.json](DS-registry.json). Source code ties in through `Verifies:` annotations that name the DS ID and the FR IDs it realises.

| DS | Doc | Component | Status |
|---|---|---|---|
| DS-PHN-001 | [phone-client/usb-handset.md](phone-client/usb-handset.md) | PhoneClient | implemented |
| DS-PHN-002 | [phone-client/audio-pipeline.md](phone-client/audio-pipeline.md) | PhoneClient | implemented |
| DS-PHN-003 | [phone-client/sip-user-agent.md](phone-client/sip-user-agent.md) | PhoneClient | implemented (UDP; TLS in progress) |
| DS-PHN-004 | [phone-client/call-controls.md](phone-client/call-controls.md) | PhoneClient | implemented |
| DS-PHN-005 | [phone-client/device-setup.md](phone-client/device-setup.md) | PhoneClient, Frontend | specified |
| DS-CAL-001 | [backend/asterisk.md](backend/asterisk.md) §4 | Backend/Asterisk | partial |
| DS-SEC-001 | [backend/asterisk.md](backend/asterisk.md) §3 | Backend/Asterisk | implemented |
| DS-SEC-002 | [backend/tls-and-srtp.md](backend/tls-and-srtp.md) | Backend/Asterisk, PhoneClient | specified |
| DS-SEC-003 | [backend/account-data-protection.md](backend/account-data-protection.md) | Backend/Api, Database | specified |
| DS-MGT-001 | [backend/management-api.md](backend/management-api.md) | Backend/Api | partial |
| DS-MGT-002 | [database/data-model.md](database/data-model.md) | Database | partial |
| DS-MGT-003 | [frontend/web-app.md](frontend/web-app.md) | Frontend | stub |
| DS-OPS-001 | [backend/operations.md](backend/operations.md) | Backend, Database | specified |

Index doc with no DS: [phone-client/firmware-overview.md](phone-client/firmware-overview.md).

**Style:** describe what and how with tables, diagrams and `text` pseudocode. No language‑specific code blocks. Each doc names its tests or says there are none.
