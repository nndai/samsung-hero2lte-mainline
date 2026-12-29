# Galaxy S7 edge kernel status LED

The module drives the front RGB LED on hero2lte with an ext4 Ubuntu root.
An ext4 error or a failed monitored systemd unit takes priority over low
battery. Below 20%, red uses the same double pulse as green, even while charging.
At 20% or above the network state selects the color.
Green pulses for 250 ms twice, with a 250 ms gap and a 2.5 s pause between
pairs, when Wi-Fi has a global IPv4 address and TCP port 8443 is listening
on that interface. Otherwise the module uses the same pulse pattern in blue.
A steady red LED marks shutdown or restart. Holding the gpio-keys power
key for ten seconds requests an orderly poweroff. Only the front RGB LED is registered for status.

The module responds to battery, network and ext4 events. A delayed kernel
work item checks the listener every three seconds while Wi-Fi has an
eligible address. The systemd bridge waits for D-Bus events from the monitored
units and writes the aggregate fault flag only when it changes.

Build with the matching kernel build directory and cross compiler. The
module uses ext4 internals and must be rebuilt against the target kernel.

~~~bash
make -C "$KERNEL_SOURCE" O="$KERNEL_BUILD" ARCH=arm64 \
  CROSS_COMPILE=aarch64-linux-gnu- M="$PWD" modules
~~~

Build the userspace bridge with the target libsystemd headers and library.
Run `./build-reporter.sh "$COMPONENTS/usr/local/libexec/ss7e-led-report-systemd"`
with an ARM64 compiler. The rootfs installer copies it to the same absolute
path on the device. The bridge uses sd-bus signals and checks the failed
unit list at startup and on changes to the seven watched units.

Install ss7e_status_led.ko under /lib/modules/$(uname -r)/extra, run depmod,
and list ss7e_status_led in a file under /etc/modules-load.d.
Enable ss7e-led-systemd-events.service.
Install and enable ss7e-led-shutdown.service to start red at the systemd
shutdown transaction. The kernel reboot notifier provides the final transition.
Set HandlePowerKeyLongPress=ignore in logind so the kernel owns the hold timer.

For an existing BOOT image with the charger key gate, build charger-key.c as
a static little-endian ARM64 binary and give it to package-charger-led.py.
The generated ZIP updates the initramfs to set blue during startup and an
orange mix of red and green during charger mode. It includes a separate
BOOT rollback ZIP based on the verified starting image.
