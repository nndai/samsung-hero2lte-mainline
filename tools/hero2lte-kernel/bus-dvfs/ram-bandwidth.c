// SPDX-License-Identifier: GPL-2.0-only
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BYTES (128UL * 1024 * 1024)
#define WORDS (BYTES / sizeof(uint64_t))
#define PASSES 8

static double seconds(void)
{
	struct timespec t;

	if (clock_gettime(CLOCK_MONOTONIC_RAW, &t))
		exit(EXIT_FAILURE);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void barrier(void)
{
	asm volatile("" ::: "memory");
}

int main(void)
{
	uint64_t *a = aligned_alloc(4096, BYTES);
	uint64_t *b = aligned_alloc(4096, BYTES);
	uint64_t sum = 0;
	double t, rd, wr, cp;

	if (!a || !b)
		return EXIT_FAILURE;
	memset(a, 0, BYTES);
	memset(b, 0, BYTES);
	barrier();

	t = seconds();
	for (unsigned int p = 0; p < PASSES; p++) {
		for (size_t i = 0; i < WORDS; i++)
			a[i] = i + p;
		barrier();
	}
	wr = seconds() - t;

	t = seconds();
	for (unsigned int p = 0; p < PASSES; p++) {
		for (size_t i = 0; i < WORDS; i++)
			sum += a[i];
		barrier();
	}
	rd = seconds() - t;

	t = seconds();
	for (unsigned int p = 0; p < PASSES; p++) {
		memcpy(b, a, BYTES);
		barrier();
	}
	cp = seconds() - t;
	if (sum != PASSES * (WORDS * (WORDS - 1) / 2 + WORDS * (PASSES - 1)) ||
	    memcmp(a, b, BYTES))
		return EXIT_FAILURE;
	printf("{\"read_mib_s\":%.2f,\"write_mib_s\":%.2f,\"copy_mib_s\":%.2f}\n",
	       1024 / rd, 1024 / wr, 1024 / cp);
	free(b);
	free(a);
	return EXIT_SUCCESS;
}
