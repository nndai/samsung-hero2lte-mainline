// SPDX-License-Identifier: GPL-2.0
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static int link_l1(bool on);
static int put_field(int i, unsigned int value);
static int clear_enable(int i);
static int check_field(int i, unsigned int value);
#include "../../../drivers/pci/controller/dwc/hero2lte-l1ss-sequence.h"

static unsigned int reg[NFIELDS];
static bool l1;
static int step, fault;

static int link_l1(bool on)
{
	if (++step == fault)
		return -EIO;
	if (on)
		assert((reg[RC1] & 15) == (reg[EP1] & 15));
	l1 = on;
	return 0;
}

static int check_field(int i, unsigned int value)
{
	return ++step == fault || reg[i] != value ? -EIO : 0;
}

static int put_field(int i, unsigned int value)
{
	assert(!l1);
	if (i < RC1)
		assert(!((reg[EP1] | reg[RC1]) & 15));
	if (i == EP1 && (value & 15))
		assert((reg[RC1] & 15) == (value & 15));
	if (i == RC1 && !(value & 15))
		assert(!(reg[EP1] & 15));
	if (++step == fault)
		return -EIO;
	reg[i] = value;
	return check_field(i, value);
}

static int clear_enable(int i)
{
	return put_field(i, reg[i] & ~15);
}

int main(void)
{
	int p, n, count = 0;

	memcpy(reg, baseline, sizeof(reg));
	l1 = true;
	for (p = TIMING; p <= BUSY; p++) {
		int bits = p == SHALLOW ? 10 : p == DEEP ? 15 : 0;

		step = fault = 0;
		assert(!program(p));
		n = step;
		assert(l1 == (p != BUSY));
		assert(reg[TIMER] == 0xea && reg[LATENCY] == 0x10031003);
		assert(reg[RC1] == 0x2a00u + bits && reg[EP1] == (unsigned int)bits);
		assert(reg[RC2] == 0x69 && reg[EP2] == 0x69);
		assert(!program(BASE));
		for (fault = 1; fault <= n; fault++) {
			step = 0;
			assert(program(p) == -EIO);
			assert(!program(BASE));
			assert(l1 && !memcmp(reg, baseline, sizeof(reg)));
			count++;
		}
	}
	fault = 0;
	assert(!program(DEEP) && !program(BUSY) && !program(DEEP));
	assert(!program(BASE) && l1 && !memcmp(reg, baseline, sizeof(reg)));
	printf("PASS rollback at %d fault points, 4 profiles and traffic switch\n", count);
}
