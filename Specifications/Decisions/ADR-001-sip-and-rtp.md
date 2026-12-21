# ADR-001: SIP and RTP for Signalling and Media

## Status
Accepted (2026-10-03)

## Context
The phones need call signalling and audio to a self‑hosted service. Parents call from their mobiles, and we may want off‑the‑shelf hardware later. Options: SIP + RTP, WebRTC, a custom protocol over WebSocket/MQTT.

## Decision
Use **SIP for signalling and RTP for media**, the open telephony standard.

## Consequences
- Off‑the‑shelf devices work too: ATAs with analog phones, desk phones, and mobile SIP apps (Linphone, Groundwire) for parents.
- Mature servers exist (Asterisk, FreeSWITCH, Kamailio), see [ADR-002](ADR-002-asterisk-pjsip-realtime.md).
- The phone needs a SIP user agent, see [ADR-004](ADR-004-custom-sip-user-agent.md).
- NAT traversal and encryption need care on the internet, see [ADR-007](ADR-007-internet-facing-mutual-tls.md).
- iOS SIP apps need push to ring in the background. Linphone's push only works with its own servers; a push‑capable app (e.g. Groundwire) is needed for parents on iPhone (confirmed 2026‑10‑03).
