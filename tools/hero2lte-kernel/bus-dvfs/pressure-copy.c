// SPDX-License-Identifier: GPL-2.0-only
/* Four simultaneous independent streams on the little cluster. */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define BYTES (16U << 20)
#define THREADS 4

static pthread_barrier_t barrier;
static double rate[THREADS];

static double now(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts))
		exit(EXIT_FAILURE);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void *stream(void *arg)
{
	uintptr_t cpu = (uintptr_t)arg;
	unsigned char *src, *dst;
	unsigned int copies = 0;
	double start, elapsed;
	cpu_set_t mask;

	CPU_ZERO(&mask);
	CPU_SET(cpu, &mask);
	if (sched_setaffinity(0, sizeof(mask), &mask))
		exit(EXIT_FAILURE);
	src = malloc(BYTES);
	dst = malloc(BYTES);
	if (!src || !dst)
		exit(EXIT_FAILURE);
	memset(src, cpu + 1, BYTES);
	memcpy(dst, src, BYTES);
	asm volatile("" ::: "memory");
	pthread_barrier_wait(&barrier);
	start = now();
	do {
		memcpy(dst, src, BYTES);
		asm volatile("" ::: "memory");
		copies++;
		elapsed = now() - start;
	} while (elapsed < 0.55);
	rate[cpu] = BYTES * 1e-6 * copies / elapsed;
	if (memcmp(src, dst, BYTES))
		exit(EXIT_FAILURE);
	free(src);
	free(dst);
	return NULL;
}

int main(void)
{
	pthread_t threads[THREADS];
	double sum = 0;

	if (pthread_barrier_init(&barrier, NULL, THREADS))
		return EXIT_FAILURE;
	for (uintptr_t i = 0; i < THREADS; i++)
		if (pthread_create(&threads[i], NULL, stream, (void *)i))
			return EXIT_FAILURE;
	for (unsigned int i = 0; i < THREADS; i++) {
		if (pthread_join(threads[i], NULL))
			return EXIT_FAILURE;
		sum += rate[i];
	}
	pthread_barrier_destroy(&barrier);
	printf("A53 copy %.1f MB/s\n", sum);
	return EXIT_SUCCESS;
}
