/*
 * Hardware sample rate selection for airspy_tcp resampling mode (-Q).
 *
 * Given the rates supported by the device (plus the undocumented 4096000),
 * pick the hardware rate that keeps the resampling ratio "simple":
 * the smallest candidate >= the client-requested rate whose ratio to it is
 * a fraction with small numerator and denominator (both <= 8 after
 * reduction, e.g. 2/1 or 3/2, but not 375/256). Falls back to the smallest
 * candidate >= the client rate; returns 0 if none qualifies.
 *
 * Examples (candidates 3000000, 4096000, 6000000):
 *   client 2048000 -> 4096000 (2/1)
 *   client 2000000 -> 3000000 (3/2)
 *   client 4000000 -> 6000000 (3/2)
 */

#ifndef __RATE_SELECT_H
#define __RATE_SELECT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Build the sorted, deduplicated candidate list from the device's supported
 * rates. The undocumented 4096000 rate is added automatically. Call once
 * after the supported rates are known (e.g. after airspy_get_samplerates). */
void rate_select_build(const uint32_t *supported_rates, int count);

/* Pick the hardware rate for a client-requested rate. Returns 0 if no
 * candidate is >= client_rate. */
uint32_t rate_select_pick(uint32_t client_rate);

#ifdef __cplusplus
}
#endif

#endif /* __RATE_SELECT_H */