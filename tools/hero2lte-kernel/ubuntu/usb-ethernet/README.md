# Ubuntu dashboard over USB

The native Ubuntu BOOT image uses one USB configuration with CDC ACM for
`ttyGS0` and CDC NCM for `usb0`. Windows 11 has inbox drivers for both.
When Windows first enumerates the composite gadget, it may assign a different
COM number. Identify the serial function in Device Manager before opening it.

Build the kernel with the native configuration. From this directory, pack a
copy of the Ubuntu initramfs with `python3 pack.py BASELINE.cpio.gz OUTPUT.cpio.gz`.
Use that output with the normal BOOT-only packaging and rollback tools.

On Ubuntu with the dashboard already installed, run
`sudo sh install-dashboard.sh`. The USB network advertises a single DHCP
lease at `192.168.77.1/30`, with no default gateway or DNS server. If the
Windows adapter uses manual IPv4, assign that same address without a gateway.
Open `https://192.168.77.2:8443/` with the existing dashboard credentials.
The USB socket uses the same read-only dashboard and TLS certificate as Wi-Fi.
The existing certificate may not include the USB IP address.

With Wi-Fi disconnected, verify the HTTPS response, authentication, and that
the USB serial shell accepts commands. Repeat after unplugging and reconnecting
the USB cable.
