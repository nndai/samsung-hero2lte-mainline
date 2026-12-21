// SPDX-License-Identifier: GPL-2.0-only
/* S7 edge Samsung 4.4 recovery, with the S2MPS16 verified at 9-a066. */
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <stdint.h>
#include <stdio.h>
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

static int freq(void)
{
	FILE *f = fopen(MIF_CUR, "r");
	int khz = -1;

	if (f) {
		if (fscanf(f, "%d", &khz) != 1)
			khz = -1;
		fclose(f);
	}
	return khz;
}

int main(void)
{
	static const int32_t stages[] = {1539000, 1352000, 1539000, 1352000, 1539000};
	int qos, mif, current, count;

	setvbuf(stdout, NULL, _IOLBF, 0);
	mif = open("/dev/i2c-9", O_RDWR | O_CLOEXEC);
	if (mif < 0)
		goto failed;
	if (read_pmic(mif, 0) != 0x02)
		goto failed;
	current = freq();
	if (current <= 0 || current > 1539000)
		goto failed;
	count = read_pmic(mif, 0xff);
	if (count < 0)
		goto failed;
	printf("PMIC ID=02 baseline_khz=%d Vth=%02x\n", current, count);
	qos = open("/dev/bus_throughput", O_RDWR | O_CLOEXEC);
	if (qos < 0)
		goto failed;
	for (size_t i = 0; i < sizeof(stages) / sizeof(stages[0]); i++) {
		if (write(qos, &stages[i], sizeof(stages[i])) != sizeof(stages[i]))
			goto failed;
		for (count = 0; count < 50; count++) {
			current = freq();
			if (current == stages[i])
				break;
			usleep(20000);
		}
		if (current != stages[i]) {
			fprintf(stderr, "requested %d kHz, observed %d kHz\n", stages[i], current);
			goto failed;
		}
		for (int sample = 0; sample < 6; sample++) {
			int value = read_pmic(mif, 0xff);

			if (value < 0 || freq() != current)
				goto failed;
			printf("phase=%zu MIF=%d Vth=%02x sample=%d\n", i, current, value, sample + 1);
			usleep(10000);
		}
	}
	close(qos);
	close(mif);
	puts("PASS Vth sampled through Samsung devfreq");
	return 0;
failed:
	perror("Vth test stopped");
	return 1;
}
