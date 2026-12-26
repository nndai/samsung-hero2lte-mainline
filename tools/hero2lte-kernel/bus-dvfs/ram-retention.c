// SPDX-License-Identifier: GPL-2.0-only
/*
 * Keep a region populated while the serial controller changes MIF.
 * Each input line triggers a full read of the same region.
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define WORDS (128UL * 1024 * 1024 / sizeof(uint64_t))

static uint64_t pattern(uint64_t i)
{
	uint64_t x = i + UINT64_C(0x9e3779b97f4a7c15);

	x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
	return x ^ (x >> 31);
}

int main(void)
{
	uint64_t *buffer = aligned_alloc(4096, WORDS * sizeof(*buffer));
	char line[32];

	if (!buffer)
		return EXIT_FAILURE;

	for (size_t i = 0; i < WORDS; i++)
		buffer[i] = pattern(i);
	for (;;) {
		puts("MIF_RETENTION_OK");
		if (fflush(stdout))
			return EXIT_FAILURE;
		if (!fgets(line, sizeof(line), stdin) || line[0] == 'q')
			break;
		if (line[0] != 'c')
			return EXIT_FAILURE;
		for (size_t i = 0; i < WORDS; i++) {
			uint64_t observed = ((volatile uint64_t *)buffer)[i];

			if (observed != pattern(i)) {
				fprintf(stderr, "RAM mismatch at index %zu: %016" PRIx64 "\n",
					i, observed);
				free(buffer);
				return EXIT_FAILURE;
			}
		}
	}
	free(buffer);
	return EXIT_SUCCESS;
}
