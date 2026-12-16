/*
 * Test for the hardware sample rate selection heuristic used in resampling
 * mode (-Q) of airspy_tcp. Exercises the same rate_select.c that the main
 * program links against.
 *
 * Build & run (from the project root):  make test
 */
#include <stdio.h>
#include <stdint.h>

#include "../rate_select.h"

static int failures = 0;

static void check(uint32_t client, uint32_t want)
{
	uint32_t got = rate_select_pick(client);
	printf("  client %7u -> %7u (want %7u) %s\n",
		client, got, want, got == want ? "OK" : "MISMATCH");
	if (got != want)
		failures++;
}

int main(void)
{
	/* typical airspy: 3M and 6M, plus the undocumented 4096000 */
	const uint32_t rates1[] = {3000000, 6000000};
	/* with a low rate too */
	const uint32_t rates2[] = {250000, 3000000, 6000000};

	rate_select_build(rates1, 2);
	printf("candidates [3M, 4.096M, 6M]:\n");
	/* the examples from the feature spec */
	check(2048000, 4096000);	/* 4.096M/2.048M = 2/1, round */
	check(2000000, 3000000);	/* 3M/2M = 3/2, round */
	check(4000000, 6000000);	/* 6M/4M = 3/2, round */
	/* further cases */
	check(1024000, 4096000);	/* 3M/1.024M = 375/128 not simple -> 4/1 */
	check( 500000, 3000000);	/* 6/1 not "simple" -> fallback 3M */
	check(2400000, 3000000);	/* 3M/2.4M = 5/4, round */
	check(8000000,       0);	/* above every hw rate -> 0, caller errors */

	rate_select_build(rates2, 3);
	printf("candidates [250k, 3M, 4.096M, 6M]:\n");
	check( 250000,  250000);	/* exact match, 1/1 */
	check( 200000,  250000);	/* below the smallest candidate */
	check(8000000,       0);

	/* edge case: no supported rates, only the undocumented 4096000 */
	rate_select_build(NULL, 0);
	printf("candidates [4.096M] (empty device list):\n");
	check(2048000, 4096000);
	check(4096000, 4096000);
	check(8000000,       0);

	printf("%s\n", failures ? "FAILURES" : "all passed");
	return failures ? 1 : 0;
}