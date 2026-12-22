/*
 * Measurement spikes for test builds, all off by default (menuconfig -> ChalkPhone -> Spikes).
 *
 * Heap log: every 10 s, the internal RAM free, the lowest it has been since boot, and the largest free
 * block, tagged idle or in a call.
 * TLS spike: holds one TLS session open to a test host with esp-tls / mbedTLS, as phase 2's SIP over TLS
 * will, logging the RAM it costs; reconnects after the server closes it. Answers how much room TLS
 * needs with PSRAM off (sip-user-agent.md, phase 2 item 7).
 */
#pragma once

#include <stdbool.h>

void spike_start(bool (*in_call)(void));
void spike_network(bool up);
