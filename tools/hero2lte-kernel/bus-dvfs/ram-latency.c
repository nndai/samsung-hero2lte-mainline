// SPDX-License-Identifier: GPL-2.0-only
/* Dependent pointer chase through one index per 64-byte cache line. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

struct line {
	uint32_t next;
	unsigned char padding[60];
};

static double seconds(void)
{
	struct timespec t;

	if (clock_gettime(CLOCK_MONOTONIC_RAW, &t))
		exit(EXIT_FAILURE);
	return t.tv_sec + t.tv_nsec / 1e9;
}

int main(void)
{
	const size_t kib[] = {64, 512, 4096, 65536};
	const unsigned int steps = 1U << 22;
	uint32_t seed = 0x58390042;

	for (size_t k = 0; k < sizeof(kib) / sizeof(kib[0]); k++) {
		size_t bytes = kib[k] * 1024;
		uint32_t n = bytes / sizeof(struct line);
		struct line *lines = aligned_alloc(64, bytes);
		uint32_t *order = malloc(n * sizeof(*order));

		if (!lines || !order)
			return EXIT_FAILURE;
		for (uint32_t i = 0; i < n; i++)
			order[i] = i;
		for (uint32_t i = n - 1; i > 0; i--) {
			uint32_t j, tmp;

			seed ^= seed << 13;
			seed ^= seed >> 17;
			seed ^= seed << 5;
			j = seed % (i + 1);
			tmp = order[i];
			order[i] = order[j];
			order[j] = tmp;
		}
		for (uint32_t i = 0; i < n; i++)
			lines[order[i]].next = order[(i + 1) % n];
		for (int trial = 0; trial < 3; trial++) {
			uint32_t index = order[0];
			double start = seconds();

			for (unsigned int i = 0; i < steps; i++)
				index = lines[index].next;
			double elapsed = seconds() - start;

			if (index != order[steps % n])
				return EXIT_FAILURE;
			printf("working_set_kib=%zu sample=%d ns_per_load=%.2f\n",
			       kib[k], trial + 1, elapsed * 1e9 / steps);
		}
		free(order);
		free(lines);
	}
	return 0;
}
