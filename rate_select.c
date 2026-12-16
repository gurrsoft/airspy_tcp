/*
 * Hardware sample rate selection for airspy_tcp resampling mode (-Q).
 * See rate_select.h for the selection rule.
 */

#include <stdlib.h>

#include "rate_select.h"

/* The undocumented Airspy rate, added to the candidates */
#define RATE_UNDOCUMENTED 4096000u

/* A ratio is "simple" if numerator and denominator are both <= this after
 * reduction (e.g. 2/1, 3/2, 5/4 - but not 375/256). */
#define RATE_SIMPLE_MAX 8u

static uint32_t *candidates = NULL;
static int n_candidates = 0;

static unsigned gcd_u(unsigned a, unsigned b)
{
	while (b) {
		unsigned t = a % b;
		a = b;
		b = t;
	}
	return a;
}

void rate_select_build(const uint32_t *supported_rates, int count)
{
	uint32_t *c, i, j, t;

	free(candidates);
	candidates = NULL;
	n_candidates = 0;

	/* Even with no device-supported rates the undocumented 4096000 is a
	   candidate, so a caller passing count <= 0 still gets a usable list. */
	if (count < 0)
		count = 0;

	c = (uint32_t *)malloc(((size_t)count + 1) * sizeof(uint32_t));
	if (c == NULL)
		return;

	for (i = 0; i < (uint32_t)count; i++)
		c[i] = supported_rates[i];
	c[count] = RATE_UNDOCUMENTED;

	// insertion sort, ascending
	for (i = 1; i <= (uint32_t)count; i++) {
		j = i;
		while (j > 0 && c[j - 1] > c[j]) {
			t = c[j - 1];
			c[j - 1] = c[j];
			c[j] = t;
			j--;
		}
	}

	// drop duplicates
	n_candidates = 1;
	for (i = 1; i <= (uint32_t)count; i++) {
		if (c[i] != c[i - 1])
			c[n_candidates++] = c[i];
	}

	candidates = c;
}

uint32_t rate_select_pick(uint32_t client_rate)
{
	uint32_t fallback = 0;
	int i;

	for (i = 0; i < n_candidates; i++) {
		uint32_t r = candidates[i];
		unsigned g, num, den;

		if (r < client_rate)
			continue;

		if (fallback == 0)
			fallback = r;

		g = gcd_u(r, client_rate);
		num = r / g;
		den = client_rate / g;

		if (num <= RATE_SIMPLE_MAX && den <= RATE_SIMPLE_MAX)
			return r;	// simplest (and smallest) qualifying rate wins
	}

	return fallback;
}