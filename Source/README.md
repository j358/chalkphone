# Source

| Component | Folder | Status | Design |
|---|---|---|---|
| **PhoneClient** | [PhoneClient/](PhoneClient/) | Working: registration, incoming and outgoing calls (G.722), redial, keypad, setup over USB serial | [Design/phone-client/](../Specifications/Design/phone-client/) |
| **Backend/Asterisk** | [Backend/Asterisk/](Backend/Asterisk/) | Working: realtime accounts, allow‑list dialplan, SIP over TLS (test and mutual modes) | [asterisk.md](../Specifications/Design/backend/asterisk.md) |
| **Backend/Api** | [Backend/Api/](Backend/Api/) | Partial: accounts, allow‑lists, share links, names, phone credentials | [management-api.md](../Specifications/Design/backend/management-api.md) |
| **Database** | [Database/](Database/) | Asterisk realtime tables and the `app` schema | [data-model.md](../Specifications/Design/database/data-model.md) |
| **Frontend** | [Frontend/](Frontend/) | Partial: sign in, phones and contacts, allow‑lists, links, names, phone setup | [web-app.md](../Specifications/Design/frontend/web-app.md) |

Every function or config block that realises a requirement carries a `Verifies:` annotation naming its DS and FR IDs ([Quality/README.md](../Specifications/Quality/README.md#conventions)). Check with `python Specifications/Quality/trace.py --check`.
