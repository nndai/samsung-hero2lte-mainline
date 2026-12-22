// SPDX-License-Identifier: GPL-2.0-only
/* S7 edge Samsung 4.4 recovery, with the S2MPS16 verified at 9-a066. */
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MIF_CUR "/sys/class/devfreq/17000010.devfreq_mif/cur_freq"

static int read_pmic(int fd, uint8_t reg)
{
	uint8_t value;
	/* Match Samsung 4.4 regmap-i2c.c and the Exynos batcher. */
	struct i2c_msg msg = {
		.addr = (0x66 << 8) | reg, .flags = I2C_M_TEN | I2C_M_RD,
		.len = 1, .buf = &value,
	};
	struct i2c_rdwr_ioctl_data transfer = { .msgs = &msg, .nmsgs = 1 };

	return ioctl(fd, I2C_RDWR, &transfer) == 1 ? value : -1;
}

static int snapshot_bus3(int fd)
{
	static const struct {
		uint8_t addr;
		const char *name;
	} regs[] = {
		{ 0x1a, "buck1_ctrl" }, { 0x1b, "buck1_vsel" },
		{ 0x21, "buck4_vsel" }, { 0x24, "buck6_ctrl" },
		{ 0x28, "buck7_vsel" }, { 0x29, "buck8_ctrl" },
		{ 0x34, "ramp" }, { 0x37, "ldo9_dvs" },
		{ 0x41, "ldo8" }, { 0x42, "ldo9" }, { 0x44, "ldo11" },
	};

	for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		int value = read_pmic(fd, regs[i].addr);

		if (value < 0)
			return -1;
		printf("%s=%02x%c", regs[i].name, value,
		       i + 1 == sizeof(regs) / sizeof(regs[0]) ? '\n' : ' ');
	}
	return 0;
}

static int read_freq(const char *path)
{
	FILE *f = fopen(path, "r");
	int khz = -1;

	if (f) {
		if (fscanf(f, "%d", &khz) != 1)
			khz = -1;
		fclose(f);
	}
	return khz;
}

int main(int argc, char **argv)
{
	static const int32_t vth[] = {1539000, 1352000, 1539000, 1352000, 1539000};
	static const int32_t bus3[] = {845000, 676000, 845000, 676000, 845000};
	const int32_t *stages = vth;
	size_t nstages = sizeof(vth) / sizeof(vth[0]);
	int qos, mif, current, count;

	if (argc == 2 && !strcmp(argv[1], "--bus3")) {
		stages = bus3;
		nstages = sizeof(bus3) / sizeof(bus3[0]);
	} else if (argc != 1) {
		fprintf(stderr, "usage: %s [--bus3]\n", argv[0]);
		return 2;
	}

	setvbuf(stdout, NULL, _IOLBF, 0);
	mif = open("/dev/i2c-9", O_RDWR | O_CLOEXEC);
	if (mif < 0)
		goto failed;
	if (read_pmic(mif, 0) != 0x02)
		goto failed;
	current = read_freq(MIF_CUR);
	if (current <= 0 || current > 1539000)
		goto failed;
	count = read_pmic(mif, 0xff);
	if (count < 0)
		goto failed;
	printf("PMIC ID=02 baseline_khz=%d Vth=%02x\n", current, count);
	qos = open("/dev/bus_throughput", O_RDWR | O_CLOEXEC);
	if (qos < 0)
		goto failed;
	for (size_t i = 0; i < nstages; i++) {
		printf("request=%d\n", stages[i]);
		if (write(qos, &stages[i], sizeof(stages[i])) != sizeof(stages[i]))
			goto failed;
		for (count = 0; count < 50; count++) {
			current = read_freq(MIF_CUR);
			if (current == stages[i])
				break;
			usleep(20000);
		}
		if (current != stages[i]) {
			fprintf(stderr, "requested %d kHz, observed %d kHz\n", stages[i], current);
			goto failed;
		}
		if (stages == bus3) {
			printf("INT=%d kHz\n",
			       read_freq("/sys/class/devfreq/17000020.devfreq_int/cur_freq"));
			if (snapshot_bus3(mif))
				goto failed;
		}
		for (int sample = 0; sample < 6; sample++) {
			int value = read_pmic(mif, 0xff);

			if (value < 0 || read_freq(MIF_CUR) != current)
				goto failed;
			printf("phase=%zu MIF=%d Vth=%02x sample=%d\n", i, current, value, sample + 1);
			usleep(10000);
		}
	}
	close(qos);
	close(mif);
	puts(stages == vth ? "PASS Vth sampled through Samsung devfreq" :
			    "PASS 845/676 MHz transitions through Samsung devfreq");
	return 0;
failed:
	perror("Vth test stopped");
	return 1;
}
