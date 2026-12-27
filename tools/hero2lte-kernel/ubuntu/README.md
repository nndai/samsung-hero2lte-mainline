# Ubuntu 24.04.5 ARM64 trên UFS

## Cài từ cấu hình Debian đã kiểm

Chỉ dùng cho SM-G935F rev 9, G935FXXU8ETI2 có Debian UFS và microSD ext4 như máy thử. Đây là quy trình chuyển từ bản Debian đã có sẵn. Nếu đang chạy Ubuntu thì bỏ qua cài đặt. Sao lưu dữ liệu và BOOT trước. Dừng nếu khác UUID, sơ đồ phân vùng hoặc hash. Không format, không ghi bootloader hay recovery. Console USB cấp shell root trực tiếp, chỉ nối PC tin cậy.

1. Trong WSL dùng bố cục dự án `src/samsung-hero2lte-mainline`, `assets/rom/TWRP_hero2lte-origin-for-kernel4.4.img` và `build/thermal70-phy-73/` chứa bundle, modules, initramfs.cpio.gz, expected-full.img của bản Debian f0e38fcf6. Sao chép thư mục này vào `build/ubuntu-native-trial` mới. Các ảnh, firmware, khóa Wi-Fi và bản sao phân vùng phải cung cấp cục bộ.
2. Tải [Ubuntu Base Noble arm64](https://cdimage.ubuntu.com/ubuntu-base/releases/24.04/release/) thành `ubuntu-base.tar.gz`. Cài qemu-user-static và bật binfmt ARM64. Giữ bố cục nguồn của `prepare-rootfs.sh` để script tìm được `../idle-power/ss7e-oled-idle.py`, `../wifi-event-watch.py` và `wifi-event-recovery.conf`. Chạy `sudo bash prepare-rootfs.sh /path/to/output/modules/lib/modules/7.3.0-hero2lte` trong bản sao. Script kiểm SHA-256, cài systemd, mạng, console và module từ bản build. Dùng gói udev ARM64 từ kho Noble cùng phiên bản libudev1 của rootfs, đặt tên `udev.deb`.
3. Chạy lần lượt `python3 package-trial.py` và `python3 package-ufs.py` với Python có bật assert. Chỉ tiếp tục khi kiểm cả ZIP cài và rollback thành công. Giữ cả hai ZIP rollback trên PC. BOOT Debian ban đầu có SHA-256 `48c703b9db063e183c5a746b3a42951e55febb84d47dea71ae815c219e94f096`.
4. Trong TWRP mount microSD tại `/external_sd` rw. Dùng adb với đúng serial S7 để chép ubuntu-rootfs.tar.gz và stage-twrp.sh vào /tmp, BusyBox ARM64 có tar vào /tmp/ss7e-tools/busybox và cấp quyền thực thi. Chạy `sh /tmp/stage-twrp.sh`. Tạo `/external_sd/ss7e-ubuntu-assets`, chép vào đó các file trực tiếp từ `../debian-wifi/`, `../wifi-link-watch.sh`, `ubuntu-tests/device.py`, `ss7e-ubuntu-provision` và `udev.deb`. Chép thêm stage-ufs.sh vào thư mục này.
5. Cài `ubuntu-sd-BOOT-only.zip` qua TWRP rồi boot System. Trong console USB Ubuntu tạm, mount microSD chỉ đọc bằng `mount -o ro,noload /dev/mmcblk0p1 /mnt`, chạy `bash /mnt/ss7e-ubuntu-assets/stage-ufs.sh`. Chờ UBUNTU_UFS_STAGED. Script lấy wifi.conf từ Debian ngay trên máy. Nếu lỗi, dừng và dùng rollback-sd-BOOT-only.zip ở TWRP. Không dùng kernel TWRP 4.4 để ghi ext4 UFS này.
6. Trở lại TWRP, cài `ubuntu-ufs-BOOT-only.zip` rồi boot System. Kiểm `findmnt /` và chạy `bash /usr/local/sbin/ss7e-ubuntu-provision` qua COM12 với Internet. Kiểm `docker info` và `python .\ss7e.py test boot.ufs ubuntu.services wifi.startup docker.runtime debug.health` từ [bộ test Ubuntu](ubuntu-tests/README.md) trên Windows. Ca `ubuntu.services` kiểm ARM64, tự khởi động mạng và Docker cùng vị trí lưu dữ liệu.

## Cấu hình mặc định


Ubuntu ARM64 nằm ở thư mục `ss7e-ubuntu2404` trong ext4 USERDATA. BOOT dùng kernel 7.3 và device tree đã kiểm của dự án. Initramfs ưu tiên Ubuntu khi marker và kiến trúc hợp lệ, rồi thử Debian UFS và microSD Debian theo đường cũ. Bản Debian gốc vẫn có thư mục và dữ liệu riêng.

### Headless và Wi-Fi

Rootfs dựng bằng `prepare-rootfs.sh` bật sẵn `ss7e-oled-idle.service`.
Console OLED hiện log lúc boot. Sau khi dịch vụ lên, OLED giữ khung đen,
DECON dừng quét và DSIM vào ULPS. Màn hình vẫn giữ nguồn cho đường khôi phục.
Dịch vụ dùng module `hero2lte-idle` từ cùng bản build. Nút nguồn được giữ
trong chế độ headless để tránh vô tình tắt máy. Dùng SSH hoặc console USB để
đọc `journalctl -k` hoặc chạy `sudo systemctl disable --now ss7e-oled-idle`
và khôi phục console. Dùng `sudo systemctl enable --now ss7e-oled-idle`
để bật lại. Chạy ca `oled.headless` để kiểm trạng thái phần cứng.

Wi-Fi dùng `wpa_supplicant` và `ss7e-wifi-recovery`. Ubuntu chạy
`wifi-event-watch.py` qua drop-in `event-watch.conf`. Trình theo dõi nhận
sự kiện lỗi PCIe từ kernel và kiểm tra dự phòng mỗi 10 giây trên DT có
`samsung,hero2lte-wifi-powersave`. Khi đọc được toàn bit 1, nó kiểm tra
lại cách nhau một giây và phục hồi sau ba lần lỗi liên tiếp. DT cũ giữ
chu kỳ một giây. Đặt `SS7E_WIFI_FALLBACK_SEC` để đổi chu kỳ dự phòng.

DT `exynos8890-hero2lte-native-full-bus` bật PM_FAST trên BCM4359 và
cho phép PCIe L1 cùng CLKREQ#. UFS đặt bộ hẹn giờ Auto-Hibern8 ở 20 ms.
Khi các LU nghỉ, Runtime PM mức 0 cho phép host suspend. HCI và UniPro
giữ clock để phần cứng tự quản lý link. Vì thế `rpm_target_link_state`
vẫn báo `ACTIVE`. Khi nghiệm thu cần kiểm tra `runtime_suspended_time`,
bộ đếm reset host và lỗi đường truyền. Lệnh thoát Hibern8 thủ công ở
mức 1 từng làm host reset trên UFS Toshiba của máy này.
Kernel chỉ tắt thêm clock TOP khi đã xác nhận các miền media tắt.
Các đường ACLK dùng cho INT DVFS được giữ nguyên.

Gói `docker.io` từ Ubuntu cài Docker 29.1.3 với cgroup v2 và snapshotter `overlayfs`. Bộ test Ubuntu chấp nhận `overlayfs` và kiểm cả `/var/lib/docker` lẫn `/var/lib/containerd` nằm trên rootfs UFS. [Tài liệu image store của Docker](https://docs.docker.com/engine/storage/containerd/)

## Kiểm thử

Bộ test Debian nằm trong repo Git tại `tools/hero2lte-kernel/test-suite`. Bản dành cho Ubuntu nằm ở `ubuntu-tests` trong thư mục này. Bản này kiểm danh tính Ubuntu Noble, PID 1 và đường rootfs UFS trước khi chạy các bài ghi. Phần đọc COM12 có ca kiểm cho mã điều khiển Bash ở đầu dòng. Khi chạy từ PowerShell trên PC, dùng các lệnh đã lưu.

```powershell
python .\ubuntu-tests\ss7e.py test hardware thermal storage wifi docker --bind 192.168.1.28 --target IP_CUA_S7
python .\ubuntu-tests\ss7e.py test load.combined load.internet cpu.dvfs debug.health --bind 192.168.1.28 --target IP_CUA_S7
```

Kiểm lưu qua reboot bằng `ufs.persistence.prepare` và `docker.volume.prepare` với cờ `--disruptive`, rồi kiểm bằng `ufs.persistence` và `docker.volume.reboot` sau reboot. Các ca đo cold boot, OLED và ngắt điểm phát cần thao tác trên máy. Các ca fallback có đổi marker của Debian thuộc quy trình Debian.

## Quay về Debian

Gói `rollback-ufs-to-debian-BOOT-only.zip` chỉ chấp nhận đúng hash BOOT thử Ubuntu UFS. Sau khi cài gói qua TWRP, BOOT trở về bản Debian đã kiểm trên máy. Gói cài và rollback đều được kiểm trước với công cụ của TWRP.

## Kết quả trên S7 edge

- Lượt `20261217-232706-db6bbd` có 35 ca PASS. Ubuntu và cả hai thư mục dữ liệu Docker nằm trên UFS. Wi‑Fi tự nhận DHCP sau reboot, rồi qua kiểm gửi nhận, DNS, NAT và publish cổng Docker.
- Tải 8 lõi đạt đỉnh 68,93°C. Ca tải HTTPS qua bridge đạt đủ 28.636.440 byte, khớp SHA-256 và có cả tám lượt ghi UFS chồng thời gian tải. Hai lượt tạo và xóa container cùng ca lấy image đều PASS.
- Hash đọc lại BOOT Ubuntu UFS là `eb8f5f0cbd82f923861a84351a0f82f87b07070252fb70a96307248d3e3d1db4`. 13 hash vùng bảo vệ khớp trước và sau khi ghi.
- Hai bước chuẩn bị kiểm dữ liệu UFS và volume qua reboot đã PASS trong lượt `20261217-233509-80ff2e`. Sau khi tắt hẳn và bật lại, lượt `20261217-234659-7a37d1` xác nhận COM12, Ubuntu trên UFS, Wi-Fi tự kết nối, Docker tự bật, tệp UFS và volume Docker còn đúng dữ liệu. Kiểm log kernel cũng PASS.
- Lượt `20261217-234727-12ac95` đạt `wifi.cold`, `oled.visual` và `wifi.ap-cycle`. Sau khi tắt và bật điểm phát, S7 edge tự kết nối lại và nhận DHCP trong cùng phiên boot.

## Ubuntu chạy 24/7

`prepare-rootfs.sh` cài `90-ss7e-server.conf` vào `/etc/systemd/sleep.conf.d/`
để systemd từ chối các chế độ ngủ toàn máy. C2 và runtime PM vẫn hoạt động.
Giữ `CONFIG_SUSPEND=y` vì driver pin và sạc cần `PM_SLEEP`, còn arm64
cần `PM_SLEEP_SMP` để bật kexec. Ghi trực tiếp vào `/sys/power/state`
sẽ bỏ qua systemd và có thể khiến máy không thức lại.

Với rootfs có sẵn, cài cùng tệp cấu hình vào thư mục trên. Kiểm tra bằng
`systemd-analyze cat-config systemd/sleep.conf` và phương thức
`CanSuspend` của `org.freedesktop.login1.Manager`. Không cần cho máy ngủ
để kiểm tra. Thay riêng phân vùng BOOT không cập nhật tệp cấu hình này.

## Nút nguồn và chế độ chờ sạc

- Khi Ubuntu đang chạy, `60-ss7e-power-key.conf` đặt bấm ngắn thành bỏ qua và giữ khoảng 5 giây thành tắt máy qua systemd.
- Khi S-Boot báo `charger`, initramfs đợi giữ nút khoảng 5 giây rồi thả trước khi mở root Ubuntu. Khi cả ba nguồn báo offline và pin báo xả trong khoảng 8 giây, chương trình yêu cầu tắt nguồn.
- Trên bản `77ad34841`, journal ghi hai lượt đợi nút khoảng 17 và 164 giây trước khi Ubuntu boot. Journal cũng ghi nhận bấm ngắn không tắt máy và nhấn giữ bắt đầu tắt máy.
- Chưa xác minh kết quả rút cáp trong chế độ chờ sạc hoặc nguyên nhân TWRP quay lại recovery sau khi chọn Power Off.

## Dashboard

See the [Ubuntu dashboard](dashboard/README.md) for the separate build and install steps.
