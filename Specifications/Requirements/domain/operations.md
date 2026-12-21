# Operations

> **Related:** [Security and Privacy](security-and-privacy.md)
>
> **Deployment:** [Architecture/deployment.md](../../Architecture/deployment.md)

This specification defines what keeps the ChalkPhone service running and recoverable: backups, rebuilds and alerts. It is the authoritative reference for deployment scripts and the operator runbook.

---

## 1. Backups

**[FR-OPS-001]** The service's database is backed up every night. At least 14 nightly backups are kept.

**[FR-OPS-002]** A backup has been restored into a fresh database at least once, and calls work against the restored data.

---

## 2. Rebuild

**[FR-OPS-003]** For an internet‑facing server, one provisioning script builds a working server from a bare Debian image.

**[FR-OPS-004]** Moving the server to a new host needs no firmware reflash and no change on any device beyond DNS.

---

## 3. Monitoring

**[FR-OPS-005]** On an internet‑facing server, the operator is alerted within 15 minutes when a phone that was registered stops being registered.

## 4. Cross-References

| Topic | Specification |
|---|---|
| Backup and rebuild design | [Design/backend/operations.md](../../Design/backend/operations.md) |
| Server address held on the device | [Phone Device FR-PHN-018](phone-device.md#6-connectivity) |
