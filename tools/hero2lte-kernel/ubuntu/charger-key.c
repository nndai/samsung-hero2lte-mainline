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
	POWER_KEY_HOLD_SECONDS = 5,
};

static int led_write(const char *name, const char *field, const char *value)
{
	char path[120];
	int fd, ok;

	snprintf(path, sizeof(path), "/sys/class/leds/%s/%s", name, field);
	fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ok = write(fd, value, strlen(value)) == (ssize_t)strlen(value);
	close(fd);
	return ok;
}

static void backlight_off(void)
{
	const char *led = "white:status:touchkeys";

	led_write(led, "trigger", "none\n");
	led_write(led, "brightness", "0\n");
}

static int rgb(unsigned int red, unsigned int green, unsigned int blue)
{
	const char *const names[] = {"red:status", "green:status", "blue:status"};
	const unsigned int levels[] = {red, green, blue};
	int ready = 1;

	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		char value[16];

		snprintf(value, sizeof(value), "%u\n", levels[i]);
		ready &= led_write(names[i], "brightness", value);
	}
	return ready;
}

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

int main(int argc, char **argv)
{
	const struct timespec tick = { .tv_nsec = POWER_KEY_POLL_NS };
	struct timespec pressed_since = {0};
	unsigned int unplugged = 0;
	int holding = 0;
	int fd = -1;
	int orange = 0;

	backlight_off();
	if (argc == 2 && !strcmp(argv[1], "--boot-led")) {
		rgb(0, 0, 21);
		return 0;
	}

	for (unsigned int i = 0; ; i++) {
		unsigned char keys[(KEY_MAX + 8) / 8] = {0};
		int pressed = 0;

		if (!orange)
			orange = rgb(10, 2, 0);
		if (fd < 0)
			fd = key_device();
		if (fd >= 0) {
			if (ioctl(fd, EVIOCGKEY(sizeof(keys)), keys) < 0) {
				close(fd);
				fd = -1;
			} else {
				pressed = keys[KEY_POWER / 8] & (1U << (KEY_POWER % 8));
			}
		}
		if (pressed) {
			struct timespec now;

			if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
				return 1;
			if (!holding) {
				pressed_since = now;
				holding = 1;
			} else if (now.tv_sec - pressed_since.tv_sec > POWER_KEY_HOLD_SECONDS ||
				   (now.tv_sec - pressed_since.tv_sec == POWER_KEY_HOLD_SECONDS &&
				    now.tv_nsec >= pressed_since.tv_nsec)) {
				close(fd);
				backlight_off();
				rgb(0, 0, 21);
				return 0;
			}
		} else {
			holding = 0;
		}
		if (i % 10 == 0) {
			unplugged = disconnected() ? unplugged + 1 : 0;
			if (unplugged >= 8) {
				rgb(0, 0, 0);
				sync();
				reboot(RB_POWER_OFF);
				unplugged = 0;
				orange = 0;
			}
		}
		nanosleep(&tick, NULL);
	}
}
