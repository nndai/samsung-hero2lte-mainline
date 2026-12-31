# Ubuntu 24.04 ARM64 trên UFS

Profile dual boot dùng SM-G935F rev 9, bootloader G935FXXU8EVG3 và TWRP 3.7.
Android EVG3 giữ `USERDATA` 10 GiB trên `sda18`. Ubuntu dùng ext4 trực tiếp
trên `sda19` (`UBUNTU`, khoảng 15,15 GiB), với root ở `ss7e-ubuntu2404`.
Bản BOOT Ubuntu #45 dùng DTB native full-bus. PWM quạt cần BOOT/DTB thử riêng.

## Bản thử #46 sau khi CPU7 mất phản hồi

Bộ `deliverables/ubuntu46/` gồm hai ZIP tương thích với BOOT #46. Dùng
cả cặp trong cùng thư mục. BOOT Android giữ nguyên, trình cài Android
nhận thêm BOOT #46. Giữ cặp #45 bên dưới làm mốc so sánh.

Trên Mongoose M1, #46 dùng lại `TLBI VMALLE1` cục bộ khi về EL0.
Panic #45 ghi nhận CPU7 không trả lời NMI, chưa xác định được lệnh gây
kẹt. Việc đổi cách xóa TLB là biện pháp phòng ngừa.

Khi đóng gói BOOT từ ramdisk #45, chạy
`python3 ramdisk.py --enable-ufs-replay ramdisk45.gz ramdisk46.gz`
trước khi ghép ảnh và tính lại mã băm. Sau khi kiểm tra GPT và UUID,
lần mount thử sda19 dùng `ro` để ext4 có thể phát lại journal trước
khi dọn inode mồ côi. Việc khôi phục journal có thể ghi metadata
ngay cả khi mount chỉ đọc. Giữ nguyên tùy chọn thẻ SD và các bước
kiểm tra thư mục gốc. Nếu ext4 báo lỗi, kiểm tra ngoại tuyến trong
recovery trước khi chạy thử tải hoặc khởi động MIF DVFS.

## Chuyển hệ trong TWRP

**Dữ liệu Android mã hóa và BOOT tắt rung.** Trên máy thử, dữ liệu tạo
sau khi reset bằng Recovery Samsung mở được với BOOT gốc. Khi đổi sang
BOOT tắt rung, SYSTEM vẫn mount thành công nhưng `Cryptfs` báo
`Verifying fail via icd` khi mở `/data`. Đổi lại BOOT gốc đã mở được
dữ liệu cũ. Nếu cần giữ dữ liệu, không format và không khôi phục SYSTEM
chỉ dựa vào thông báo lỗi toàn vẹn trên màn hình.

Trong lần cài mới đã được phép xóa dữ liệu Android, máy dùng BOOT
`6c95eb7a…` ngay từ lần khởi tạo USERDATA mới. TWRP giữ SYSTEM và UBUNTU
chỉ đọc. Android dùng ext4 10 GiB trên sda18, chừa 16 KiB cuối cho mã hóa.
Máy đã vào màn hình thiết lập và nhận cảm ứng. Việc tạo lại USERDATA xóa
dữ liệu Android, không phải bước chuyển hệ thông thường. Chưa kiểm tra
lại vòng chuyển hệ với dữ liệu mới này.

Cặp ZIP #45 nằm ở `deliverables/hero2lte-1.0-guard/ss7e-dualboot/` trên PC.
Chạy `sha256sum -c SHA256SUMS` trong thư mục đó. Giữ một bản trên PC vì
Recovery Samsung có thể dọn Cache. Trong TWRP chọn **Keep Read Only**,
mở **Install** tại `/cache/ss7e-dualboot/`, chọn một trong hai ZIP rồi
**Reboot → System**. Từ Ubuntu dùng `sudo systemctl reboot --reboot-argument=recovery`.

* `Android-EVG3-NoRung-LDO34.zip` tắt rung và giữ nguồn 3,3 V dùng chung với
  cảm ứng. Chờ hoàn tất bước đọc toàn bộ SYSTEM trước khi ghi BOOT.
* `Ubuntu-7.3-45-UFS.zip` giữ nguyên Ubuntu và cấu hình trên sda19.

Hai ZIP chỉ ghi BOOT và đọc lại để kiểm tra. Cả hai yêu cầu đúng bố cục GPT
và BOOT đầu vào được hỗ trợ. Máy cần cho phép boot ảnh tùy chỉnh.

### Bảo vệ SYSTEM EVG3

Dựng lại bộ cài và Recovery từ thư mục workspace trên PC:

```sh
python3 src/samsung-hero2lte-mainline/tools/hero2lte-kernel/ubuntu/package-evg3-guard.py \
  assets/rom/TWRP_hero2lte-origin-for-kernel4.4.img \
  deliverables/hero2lte-1.0 deliverables/hero2lte-1.0-guard
```

`TWRP-hero2lte-system-ro.img` dành riêng cho RECOVERY của máy này.
Khi vào TWRP, script kiểm tra tên, kích thước và khóa sda14 chỉ đọc trước
khi chạy giao diện. Nếu khóa thất bại, TWRP sẽ không khởi chạy. Kiểm tra
`adb shell blockdev --getro /dev/block/sda14` phải trả về `1`.
Quyền root trong recovery vẫn có thể gỡ khóa. Không bật ghi SYSTEM.

Recovery gốc Samsung có thể tạo lại liên kết CSC NEE và cập nhật dm-verity.
Hai SHA-256 trong trình cài tương ứng với bản EVG3 đã sao lưu và bản đã
được Recovery Samsung xác minh sau khi áp dụng CSC trên chính máy này.
Nếu gặp SYSTEM khác, giữ TWRP mở. Lưu log Recovery và đối chiếu toàn bộ
SYSTEM với bản sao đã xác minh trước khi quyết định sửa. Không tự động
chấp nhận hash lạ hoặc chép riêng metadata ext4 lên cây dm-verity khác.

Các script `stage-ufs.sh`, `stage-twrp.sh` và `ubuntu-init` phục vụ bố cục
cũ. Không dùng chúng để tạo lại phân vùng hoặc initramfs của #45.

### Tái tạo bộ #29 cũ

Dựng lại đúng cặp ZIP từ cặp #28 đã xác minh và BOOT ZIP #29 gốc bằng
`package-dualboot.py PREVIOUS_PAIR_DIR UBUNTU_29_BOOT_ZIP OUTPUT_DIR`.
Script kiểm hash payload và tạo danh sách checksum cho cả cặp.

## Build rootfs trên Ubuntu host

Chuẩn bị bản Ubuntu Base 24.04.5 ARM64 và module tree `7.3.0-hero2lte` khớp
với cấu hình và bản BOOT định dùng. Trên host x86-64 cần QEMU user ARM64 và binfmt_misc
đăng ký `qemu-aarch64` với cờ `F`. Trên host ARM64 dùng trực tiếp ARM64 chroot.
Host cần `kmod`, `systemd`, GNU tar và quyền root để mount chroot và giữ UID/GID.

Thư mục đầu vào `COMPONENTS` có các thành phần đã xác minh tương ứng với BOOT
đã chọn. Nếu dùng lại `rootfs-inputs` của #29, hãy cập nhật các binary ARM64 `monitor`, `docker-list`, `wifi-control`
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

Từ #47, giới hạn phần trăm pin không ép dòng vào AFC xuống 440 mA.
Khi đàm phán xong, máy dùng cấu hình dòng của loại sạc đã nhận diện.
Với AFC 9 V, mức 1.675 mA tương ứng khoảng 15 W ở đầu vào. Nguồn,
cáp, nhiệt độ và tải của máy ảnh hưởng đến công suất thực. Web Monitor
hiển thị công suất ở pin sau khi máy đã tiêu thụ điện.

Trên #49, AFC 9 V dùng cảm biến mạch sạc `chg_temp` để điều khiển
riêng dòng vào và nạp pin. Trên 50°C, dòng nạp pin bị giới hạn tối đa
1.000 mA và chỉ bỏ giới hạn khi dưới 49,5°C. Từ 65°C dừng nạp pin,
giữ BUCK cấp nguồn cho main. Khi xuống 60°C hoặc thấp hơn, chỉ cho
nạp lại nếu cả giới hạn phần trăm và bảo vệ Samsung đều cho phép.
Từ 70°C giảm giới hạn dòng vào xuống 1.100 mA, khi xuống 65°C hoặc
thấp hơn khôi phục mức theo cáp. Phần mềm dùng chu kỳ kiểm tra 2 giây
khi AFC nóng từ 50°C trong lúc máy thức. Bảo vệ nhiệt kết hợp của pin
và mạch sạc có thể giảm dòng vào sớm hơn. Các ngưỡng thử nghiệm này
chưa được xác nhận an toàn cho vận hành liên tục.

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
