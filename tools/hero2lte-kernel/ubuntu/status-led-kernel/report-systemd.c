// SPDX-License-Identifier: GPL-2.0-only
/* Forward systemd faults to the kernel LED module without a polling timer. */
#include <systemd/sd-bus.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SYSTEMD "org.freedesktop.systemd1"
#define MANAGER "/org/freedesktop/systemd1"
#define ROW "ssssssouso"

#ifdef REPORT_TEST
#define FAULT "/run/ss7e-report-test/flag"
static const char *const units[] = { "ss7e-report-test-a.service", "ss7e-report-test-b.service" };
#else
#define FAULT "/sys/module/ss7e_status_led/parameters/systemd_failed"
static const char *const units[] = {
	"systemd-networkd.service", "ss7e-wifi.service", "ss7e-mif-dvfs.service",
	"ss7e-monitor.socket", "ss7e-monitor.service",
	"ss7e-monitor-usb.socket", "ss7e-monitor-usb.service",
};
#endif
#define COUNT (sizeof(units) / sizeof(units[0]))

static int changed(sd_bus_message *msg, void *data, sd_bus_error *error)
{
	*(bool *)data = true;
	return 0;
}

static int watch(sd_bus *bus, bool *dirty)
{
	for (size_t i = 0; i < COUNT; i++) {
		char *path;
		int r = sd_bus_path_encode(MANAGER "/unit", units[i], &path);
		if (r < 0)
			return r;
		r = sd_bus_match_signal(bus, NULL, SYSTEMD, path,
					"org.freedesktop.DBus.Properties",
					"PropertiesChanged", changed, dirty);
		free(path);
		if (r < 0)
			return r;
		/* A failed unit can be unloaded without a final state change. */
		char match[320];
		snprintf(match, sizeof(match),
			 "type='signal',sender='" SYSTEMD "',path='" MANAGER "',"
			 "interface='" SYSTEMD ".Manager',arg0='%s'", units[i]);
		r = sd_bus_add_match(bus, NULL, match, changed, dirty);
		if (r < 0)
			return r;
	}
	return sd_bus_call_method(bus, SYSTEMD, MANAGER, SYSTEMD ".Manager",
				  "Subscribe", NULL, NULL, "");
}

/* Check all watched units together so resolving one cannot hide another. */
static int failed(sd_bus *bus)
{
	sd_bus_message *reply = NULL;
	const char *name;
	int r = sd_bus_call_method(bus, SYSTEMD, MANAGER, SYSTEMD ".Manager",
				   "ListUnitsFiltered", NULL, &reply, "as", 1, "failed");
	if (r < 0)
		return r;
	r = sd_bus_message_enter_container(reply, 'a', "(" ROW ")");
	while (r > 0) {
		r = sd_bus_message_read(reply, "(" ROW ")", &name, NULL, NULL,
					NULL, NULL, NULL, NULL, NULL, NULL, NULL);
		if (r <= 0)
			break;
		for (size_t i = 0; i < COUNT; i++)
			if (!strcmp(name, units[i]))
				goto out;
	}
out:
	sd_bus_message_unref(reply);
	return r;
}

static int run(sd_bus *bus)
{
	bool dirty = true;
	int previous = -1;
	int r = watch(bus, &dirty);

	while (r >= 0) {
		r = sd_bus_process(bus, NULL);
		if (r < 0)
			break;
		if (r > 0)
			continue;
		if (!dirty) {
			r = sd_bus_wait(bus, UINT64_MAX);
			continue;
		}
		dirty = false;
		r = failed(bus);
		if (r < 0)
			break;
		if (r == previous)
			continue;
		int fd = open(FAULT, O_WRONLY | O_CLOEXEC);
		if (fd < 0)
			return -errno;
		ssize_t n = write(fd, r ? "1\n" : "0\n", 2);
		int err = n < 0 ? -errno : -EIO;
		close(fd);
		if (n != 2)
			return err;
		previous = r;
	}
	return r;
}

int main(void)
{
	sd_bus *bus = NULL;
	int r = sd_bus_open_system(&bus);
	if (r >= 0)
		r = sd_bus_set_method_call_timeout(bus, 3000000);
	if (r >= 0)
		r = run(bus);
	sd_bus_unref(bus);
	if (r < 0)
		fprintf(stderr, "LED systemd bridge: %s\n", strerror(-r));
	return r < 0;
}
