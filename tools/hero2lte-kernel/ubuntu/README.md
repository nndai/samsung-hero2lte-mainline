# Ubuntu 24.04 ARM64 trên UFS

Profile dual boot dùng SM-G935F rev 9, bootloader G935FXXU8EVG3 và TWRP 3.7.
Android EVG3 giữ `USERDATA` 10 GiB trên `sda18`. Ubuntu dùng ext4 trực tiếp
trên `sda19` (`UBUNTU`, khoảng 15,15 GiB), với root ở `ss7e-ubuntu2404`.
Bản BOOT Ubuntu #29 đi cùng DTB native full-bus. PWM quạt cần BOOT/DTB thử riêng.

## Chuyển hệ trong TWRP

Chọn **Keep Read Only** cho SYSTEM. Mount Cache và mở thư mục
`/cache/ss7e-dualboot` ở màn hình Install. Cài `Android-EVG3-NoRung-LDO34.zip`
hoặc `Ubuntu-7.3-29-UFS.zip`, rồi chọn **Reboot → System**. Hai ZIP ghi
phân vùng BOOT và đối chiếu SHA-256 sau khi ghi. Bố cục GPT và hai vùng dữ liệu
được giữ nguyên. Installer Android còn xác minh metadata đầu SYSTEM EVG3
trước khi ghi BOOT. Nếu báo lỗi SYSTEM, ở lại TWRP để chẩn đoán.

Sao lưu hai ZIP và `SHA256SUMS` trên PC. Cache có thể bị Android hoặc Recovery
dọn. Từ Ubuntu đang chạy, dùng `sudo systemctl reboot --reboot-argument=recovery`.

Dựng lại đúng cặp ZIP từ cặp #28 đã xác minh và BOOT ZIP #29 gốc bằng
`package-dualboot.py PREVIOUS_PAIR_DIR UBUNTU_29_BOOT_ZIP OUTPUT_DIR`.
Script kiểm hash payload và tạo danh sách checksum cho cả cặp.

## Build rootfs trên Ubuntu host

Chuẩn bị bản Ubuntu Base 24.04.5 ARM64 và module tree `7.3.0-hero2lte` từ
cấu hình build của #29. Trên host x86-64 cần QEMU user ARM64 và binfmt_misc
đăng ký `qemu-aarch64` với cờ `F`. Trên host ARM64 dùng trực tiếp ARM64 chroot.
Host cần `kmod`, `systemd`, GNU tar và quyền root để mount chroot và giữ UID/GID.

Thư mục đầu vào `COMPONENTS` có các thành phần đã xác minh tương ứng với BOOT
đã chọn. Nếu dùng lại `rootfs-inputs` của #29, hãy bổ sung binary ARM64 `wifi-control`
từ `make -C dashboard/native` và cập nhật `dist-native` của Web Monitor.
Để chọn đủ bốn chế độ Wi-Fi cần kernel #39 trở lên.

- `lib/modules/7.3.0-hero2lte/extra/ss7e_status_led.ko`
- `usr/local/lib/ss7e/mif-dvfs/{hero_bus.ko,mif-service.sh,SHA256SUMS}`
- `opt/ss7e-monitor/{monitor,docker-list,wifi-control,dist-native/}`
- `usr/local/libexec/ss7e-led-report-systemd`

Build bộ báo lỗi LED từ thư mục `ubuntu` bằng trình biên dịch ARM64 và
libsystemd của Ubuntu Noble. Đặt `SYSROOT` trỏ tới thư mục chứa `usr/include`
và `usr/lib/aarch64-linux-gnu` của hệ đích khi biên dịch chéo.

```bash
status-led-kernel/build-reporter.sh /path/to/rootfs-inputs/usr/local/libexec/ss7e-led-report-systemd
```

`ss7e-wifi.service` chạy wpa_supplicant cho wlp1s0. Tắt tự khởi động
`wpa_supplicant.service` toàn hệ thống để tránh tạo tiến trình dư.
Python 3 vẫn dùng được cho bài kiểm thử 12 giờ.

Từ gốc checkout kernel, chạy:

```bash
sudo tools/hero2lte-kernel/ubuntu/prepare-rootfs.sh \
  /path/to/ubuntu-base-24.04.5-base-arm64.tar.gz \
  /path/to/modules/lib/modules/7.3.0-hero2lte \
  /path/to/rootfs-inputs \
  /path/to/new-rootfs-output
```

Đầu ra gồm `ubuntu-rootfs.tar.gz`, danh sách phiên bản gói APT `packages.tsv`
và `SHA256SUMS`. APT lấy phiên bản đang có trong kho Noble tại thời điểm build.
Firmware và trình khởi tạo Wi-Fi nằm trong initramfs của cặp BOOT #29.
Để build lại dashboard từ source, xem [dashboard](dashboard/README.md).

Rootfs dùng LED kernel với bridge systemd theo sự kiện và MIF tự động. Kernel
xử lý khôi phục PCIe Wi-Fi, với shell fallback dành cho BOOT cũ. Web Monitor
native khởi động qua socket HTTPS trên Wi-Fi và USB. Docker khởi động theo
socket. SSH dùng public key. Sau khi cài mới, chép public key vào
`/home/ss7e/.ssh/authorized_keys` của rootfs và cấp quyền cho user `ss7e`,
hoặc cấu hình qua USB console. USB console cấp shell root cho thiết bị kết nối
trực tiếp. Đặt cấu hình Wi-Fi tại `/etc/ss7e/wifi.conf` với mode 0600.
Lần truy cập Web Monitor đầu tiên tạo thông tin đăng nhập riêng trên máy.
Đọc bằng `sudo cat /etc/ss7e-monitor/login`.

Rootfs tar dành cho một thư mục staging `ss7e-ubuntu2404` trên ext4 Ubuntu.
Sao lưu rootfs hiện hành trước khi thay. Hai ZIP chuyển hệ dùng rootfs hiện có.
Giữ các script chuyển từ Debian và gói rollback cũ để tham chiếu lịch sử.

Cấu hình server chặn suspend ở systemd, giữ CPUIdle C2 và runtime PM. Kernel
xử lý giữ nút nguồn 10 giây khi Ubuntu đang chạy. Xem
[bộ test Ubuntu](ubuntu-tests/README.md) để kiểm tra sau khi cài.

## Giới hạn sạc khi chạy Ubuntu trên kernel #43

Khi Ubuntu khởi động, systemd-tmpfiles áp dụng hai ngưỡng trong
`/etc/tmpfiles.d/ss7e-charge-limit.conf`. Mặc định dừng nạp pin khi mức
pin từ 80% trở lên và cho phép sạc lại khi còn 70% hoặc thấp hơn. Giữa
hai ngưỡng, driver giữ trạng thái trước đó trong phiên chạy. Sau khi khởi
động lại giữa hai ngưỡng, máy có thể sạc đến ngưỡng trên. Mạch cấp nguồn
từ cáp vẫn bật khi dừng nạp. Máy không chủ động xả pin về 80%.

Đọc và thay đổi tạm thời qua SSH trên máy Ubuntu.

```sh
cat /sys/class/power_supply/battery/charge_limit
echo '70 80' | sudo tee /sys/class/power_supply/battery/charge_limit
# Bỏ giới hạn, cho phép Samsung tự quản lý sạc
echo '0 0' | sudo tee /sys/class/power_supply/battery/charge_limit
```

Muốn lưu qua reboot, sửa cặp số cuối dòng trong file cấu hình rồi chạy
`sudo systemd-tmpfiles --create /etc/tmpfiles.d/ss7e-charge-limit.conf`.
Dùng hai số nguyên thỏa 1 ≤ ngưỡng dưới < ngưỡng trên ≤ 100 hoặc 0 0.
Slate Mode, bảo vệ nhiệt, điện áp và các điều kiện sạc của Samsung vẫn
có quyền chặn sạc. Giới hạn do Ubuntu nạp không áp dụng cho Android và
chế độ sạc khi tắt nguồn.
