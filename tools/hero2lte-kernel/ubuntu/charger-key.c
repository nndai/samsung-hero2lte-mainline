// SPDX-License-Identifier: GPL-2.0-only
/* Wait for the physical power key before opening the Ubuntu filesystem. */
#include <fcntl.h>
#include <glob.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

enum {
	POWER_KEY_POLL_NS = 100000000,
	POWER_KEY_HOLD_TICKS = 50,
};

static int key_device(void)
{
	glob_t paths = {0};
	int fd = -1;

	if (glob("/dev/input/event*", 0, NULL, &paths))
		goto out;
	for (size_t i = 0; i < paths.gl_pathc; i++) {
		char name[64] = {0};

		fd = open(paths.gl_pathv[i], O_RDONLY | O_CLOEXEC);
		if (fd >= 0 && ioctl(fd, EVIOCGNAME(sizeof(name)), name) >= 0 &&
		    !strcmp(name, "gpio-keys"))
			break;
		if (fd >= 0)
			close(fd);
		fd = -1;
	}
out:
	globfree(&paths);
	return fd;
}

static int disconnected(void)
{
	static const char *const supplies[] = {"ac", "usb", "wireless"};
	char path[96], status[32];
	FILE *f;
	int online;

	for (size_t i = 0; i < sizeof(supplies) / sizeof(supplies[0]); i++) {
		snprintf(path, sizeof(path), "/sys/class/power_supply/%s/online",
			 supplies[i]);
		f = fopen(path, "r");
		if (!f)
			return 0;
		online = fscanf(f, "%d", &online) == 1 ? online : -1;
		fclose(f);
		if (online)
			return 0;
	}
	f = fopen("/sys/class/power_supply/battery/status", "r");
	if (!f)
		return 0;
	online = fgets(status, sizeof(status), f) && !strcmp(status, "Discharging\n");
	fclose(f);
	return online;
}

int main(void)
{
	const struct timespec tick = { .tv_nsec = POWER_KEY_POLL_NS };
	unsigned int held = 0, unplugged = 0;
	int fd = -1;

	for (unsigned int i = 0; ; i++) {
		unsigned char keys[(KEY_MAX + 8) / 8] = {0};
		int pressed = 0;

		if (fd < 0)
			fd = key_device();
		if (fd >= 0) {
			if (ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) < 0) {
				close(fd);
				fd = -1;
			} else {
				pressed = keys[KEY_POWER / 8] & (1U << (KEY_POWER % 8));
				if (!pressed && held >= POWER_KEY_HOLD_TICKS) {
					close(fd);
					return 0;
				}
			}
		}
		held = pressed ? held + (held < POWER_KEY_HOLD_TICKS) : 0;
		if (i % 10 == 0) {
			unplugged = disconnected() ? unplugged + 1 : 0;
			if (unplugged >= 8) {
				sync();
				reboot(RB_POWER_OFF);
				unplugged = 0;
			}
		}
		nanosleep(&tick, NULL);
	}
}
