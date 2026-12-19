# Danh sách kiểm thử S7 edge

[Cài đặt, tham số và thư mục lưu log](README.md) · [Chương trình trên PC](ss7e.py) · [Chương trình trên Debian](device.py)

Chạy từ PowerShell trong thư mục này. Đổi IP theo LAN đang dùng. Lệnh `list` in tên nhóm và mã ca từ phiên bản đang chạy.

```powershell
python .\ss7e.py list
python .\ss7e.py test cpu.thermal
python .\ss7e.py test thermal
python .\ss7e.py test load.internet cpu.dvfs debug.health
python .\ss7e.py test wifi.tx-burst debug.health --bind 192.168.1.28 --target 192.168.1.83
python .\ss7e.py test all --bind 192.168.1.28 --target 192.168.1.83
python .\ss7e.py qualify
```

## Các ca tự động

Trong bảng, LAN cần cả `--bind` (PC) và `--target` (điện thoại). `quick` chạy nhóm hardware cùng `wifi.boot`, `swap.zram`, `docker.runtime`. Khi có `debug.health` trong danh sách, PC luôn chạy ca đó cuối cùng.

| Nhóm | Mã ca | Điều kiện đạt và dữ liệu ghi lại |
| --- | --- | --- |
| hardware | `usb.ready` | Mở COM12, khởi chạy agent và nhận phản hồi có boot ID. Dùng `--usb-wait 45` khi chạy ngay sau reboot. Các lỗi mở cổng và ghi dòng trống trong lúc chờ nằm trong `usb-startup.json` |
| hardware | `boot.ufs` | Đúng hero2lte, Debian 13, systemd PID 1, root USERDATA đúng marker, các thiết bị khối được bảo vệ ở trạng thái chỉ đọc |
| hardware | `usb.gadget` | Kiểm UDC đã configured và dịch vụ serial đang active. Ghi mốc dịch vụ bắt đầu theo uptime thiết bị để đối chiếu với log PC |
| hardware | `boot.clkout` | Có journal từ đầu boot và không gặp lỗi ghép driver exynos-clkout với PMU, từng báo -22 |
| hardware | `cpu.info` | CPU0–7 online, MemTotal nằm trong dải 3–4 triệu KiB, hai cụm dùng schedutil và đọc được cả hai cảm biến nhiệt |
| hardware, thermal | `cpu.policy` | Governor step_wise, A53 có 5 bước, M1 có 3 bước, nhận bảng 7.3 ban đầu hoặc bảng 70°C, hysteresis 3°C, critical 105°C |
| hardware | `oled.console` | tty0, framebuffer 1440×2560, font TER16x32, DECON có frame và cấu hình cảm ứng đúng phạm vi |
| hardware | `debug.pstore` | pmsg, ramoops tối thiểu 16 KiB, pstore đã mount và không có bản ghi panic đang chờ đọc |
| hardware, thermal, stress | `debug.health` | Kiểm toàn bộ dmesg còn lưu từ khi boot, bắt panic, Oops, lockup, lỗi I/O, DVFS, RCU và chỉ số Wi-Fi TCM/DMA |
| thermal | `cpu.thermal` | 8 worker trong 90 giây, kiểm tải, nhiệt, giảm xung và hồi xung theo quy tắc bên dưới |
| thermal | `cpu.dvfs` | Báo FAIL nếu dmesg còn lưu có lỗi DVFS hoặc cpufreq từ đầu boot. Ghi số lỗi và các dòng đầu để đối chiếu cụm CPU và xung đích |
| Chạy riêng | `cpu.dvfs-cycle` | Dùng `--disruptive`. Thử đúng cặp OPP Mongoose 1.456 ↔ 1.040 MHz qua CPUFreq, tối đa 24 vòng. Dừng khi giới hạn nhiệt thấp hơn xung đích. Khôi phục governor sau ca kiểm |
| storage | `ufs.write` | Ghi tệp tạm 4 MiB, fsync, yêu cầu bỏ cache, đọc và so SHA-256 trên UFS đúng UUID |
| storage | `sd.write` | Chỉ mount SS7E_DATA đúng UUID và nhãn khi đang rảnh, kiểm tệp 4 MiB và unmount |
| storage | `ufs.trim` | Đọc khả năng discard. Khi thiết bị có hỗ trợ, yêu cầu fstrim.timer được bật. Ca này không gửi UNMAP |
| wifi | `wifi.boot` | Hai dịch vụ hoạt động, đã liên kết AP, có DHCP IPv4, default route và PCI ID BCM4359 |
| wifi | `wifi.startup` | Kiểm kết nối sau boot và ghi nhận dịch vụ có phải thử lại PCIe hay không |
| wifi | `wifi.first-link` | Dựa trên journal từ lần probe đầu. Báo FAIL khi lần đầu bị timeout LTSSM, kể cả khi dịch vụ đã cứu được kết nối |
| wifi | `wifi.tx-burst` | LAN. 16 lượt gửi 64 KiB với 8 giá trị ưu tiên IP, PC đối chiếu SHA-256. Không phát sinh cảnh báo ring mới, vẫn cùng IP và endpoint |
| wifi | `wifi.single` | LAN. Tải một tệp vào RAM và kiểm kích thước, SHA-256 |
| wifi | `wifi.parallel` | LAN. Bốn lượt tải đồng thời, từng lượt phải khớp kích thước và SHA-256. `--mib` tính cho mỗi luồng |
| wifi | `wifi.ufs` | LAN. Tải tệp gzip xuống UFS, fsync, kiểm hash tệp rồi giải nén offline và so hash dữ liệu gốc |
| docker | `docker.runtime` | overlay2, cgroup v2 systemd, modules.dep, vermagic và nạp xt_nat, container arm64 chạy với network none |
| docker | `swap.zram` | zram0 làm swap, LZ4, dung lượng logic tối đa 512 MiB, giới hạn RAM vật lý tối đa 256 MiB, không có hibernation ra đĩa |
| docker | `docker.limits` | Quota 0,5 CPU có throttling, RAM 64 MiB, swap 96 MiB, có trang thực sự dùng swap |
| docker | `docker.oom` | Container vượt 64 MiB RAM và 16 MiB swap trả mã 137 với OOMKilled=true |
| docker | `docker.volume` | Container thứ hai đọc đúng chuỗi do container đầu ghi vào volume, sau đó xóa volume thử |
| docker | `docker.nat` | LAN. Container qua bridge tải dữ liệu từ PC, hash khớp |
| docker | `docker.internet` | DNS trong container phân giải deb.debian.org, tải Release.gpg qua HTTP thành công |
| docker | `docker.publish` | PC nhận đúng mã ngẫu nhiên qua IP Wi-Fi tại cổng 18080. Cần `--target` và cổng đang trống |
| stress | `docker.churn.none` | 30 vòng tạo và tự xóa container cách ly mạng |
| stress | `docker.churn.bridge` | 30 vòng tạo và tự xóa container trên bridge |
| stress | `docker.pull` | Có digest và image mới được tải. Mặc định alpine:3.20. Dùng `--image python:3.12` để kiểm lại loại tải từng gây reset. Image đã cache trả SKIP |
| stress | `load.combined` | LAN. Một container 8 worker đạt ít nhất 650% CPU ở một lần lấy mẫu, 4 luồng bridge khớp hash, 8 lần ghi và kiểm 8 MiB trên UFS |
| stress | `load.internet` | Tải HTTPS qua Docker bridge trong lúc 8 worker chạy CPU và ghi UFS. Kiểm tệp 28.636.440 byte theo SHA-256 công bố, xác nhận có lượt ghi UFS chồng thời gian tải, và kiểm tải CPU đạt ít nhất 650% |

## Ca qua nhiều lượt hoặc cần người quan sát

| Mã ca thuộc physical | Thao tác và điều kiện đạt |
| --- | --- |
| `oled.visual` | `--interactive`. Xác nhận trực tiếp có chữ log trên OLED |
| `wifi.cold` | Tắt hẳn và bật máy. Dùng `--interactive --before-boot UUID` với boot ID cũ. Kiểm boot ID mới và Wi-Fi |
| `wifi.ap-cycle` | `--interactive`. Tắt rồi bật lại cùng AP theo lời nhắc. Mất kết nối thật, tự có lại DHCP trong 60 giây sau khi AP sẵn sàng trên cùng boot |
| `wifi.pcie-recovery` | Journal cùng boot ghi nhận mất endpoint và đọc lại đúng ID sau rebind, Wi-Fi và DHCP hoạt động. SKIP khi chưa có sự kiện |
| `boot.sd` | COM12 trả lời, root overlay và có log switch_root sang MMC2. Đọc quy trình fallback trong README trước khi đổi marker |
| `ufs.persistence` | Sau `ufs.persistence.prepare` và reboot, boot ID đổi, hash tệp 1 MiB khớp, dọn tệp thử |
| `docker.volume.reboot` | Sau `docker.volume.prepare` và reboot, đọc đúng chuỗi từ volume rồi xóa volume thử |

Các lệnh chuẩn bị `ufs.persistence.prepare`, `docker.volume.prepare`, `boot.sd.prepare`, `boot.sd.restore` yêu cầu `--disruptive` và phải gọi riêng. Hai lệnh cuối đổi tên và khôi phục tệp chọn root UFS. `recovery --disruptive --expect-boot SHA256` kiểm SHA-256 toàn BOOT đang dùng trước khi gửi yêu cầu reboot về TWRP. Kiểm trạng thái recovery qua ADB sau đó.

## Đọc kết quả nhiệt và Wi-Fi

### Nguồn phần cứng của bản thử 70°C

| Phần | Mã tham chiếu và thay đổi |
| --- | --- |
| Nhiệt CPU | `exynos8890-herolte_common.dtsi` của Samsung 4.4 tại `57af758d`. Giữ các mức giới hạn xung của hai cụm, áp dụng sớm hơn với bước đầu ở 60°C để đạt mục tiêu 70°C. DTS 7.3 gắn các mức này vào CPU cooling và giữ hysteresis 3°C. |
| Hàng đợi TX Wi‑Fi | `dhd_bus_flow_ring_create_response()` trong `bcmdhd4361/dhd_pcie.c` của 4.4 đợi phản hồi tạo ring trước khi đưa gói vào phần cứng. Bản 7.3 áp dụng cùng trình tự qua `brcmf_flowring_open()` và giữ bộ kiểm tra chỉ số ring. |
| Khởi tạo PCIe | `exynos_pcie_resumed_phydown()` và `exynos_phy_all_pwrdn()` của 4.4. Bản thử dùng lại thứ tự hiệu chỉnh rồi đưa PHY về nghỉ, cùng mặt nạ và giá trị thanh ghi. Phần tích hợp dùng GPIO descriptor, regmap và DesignWare của 7.3. |
| Firmware Wi‑Fi | Giữ blob BCM4359 C0+, NVRAM Murata và CLM trích từ ROM Lineage24 hiện có. `tools/hero2lte-ram/wifi-firmware.sh` lưu ánh xạ tên và SHA-256 của bộ firmware. |

### Cách đọc số đo

`wifi.boot` và `wifi.startup` đợi tối đa khoảng 75 giây cho PCIe và DHCP sau khi USB có mặt. Trường `startup_attempts` ghi từng lần chưa sẵn sàng. Chạy `test wifi.startup wifi.first-link wifi.tx-burst debug.health` với tham số LAN để kiểm cả quá trình.

Ca `cpu.thermal` lấy mẫu khoảng 0,5 giây một lần. Mỗi lõi cần bận trung bình tối thiểu 85% trong 60 giây cuối. Ở mỗi mẫu lấy nhiệt độ cao hơn giữa M1 và A53, rồi tính phân vị 95 của phút cuối. Riêng bảng 70°C yêu cầu phân vị này ≤70°C. Đỉnh cả lượt và đỉnh phút cuối được báo riêng để thấy các lần vượt ngắn. Nếu cụm chạm bậc hạ xung đầu tiên, ca kiểm yêu cầu có giảm trần xung và tăng lại trong giai đoạn nguội tối đa 30 giây. Chương trình tự dừng tải ở 85°C. Đây là điều kiện dừng của bài thử.

`wifi.tx-burst` chỉ xét cảnh báo mới trong lúc gửi. `debug.health` vẫn báo cả lỗi cũ cùng boot. Để thử tạo ring mới, ưu tiên chạy `wifi.tx-burst` ngay sau khi DHCP hoạt động, trước các bài tải khác. Các lượt sau có thể sử dụng lại ring đang mở.

`collect` gọi `debug.collect` để lấy dmesg, journal, pstore và bootstatus trên Debian. Khi đang ở TWRP, dùng `collect --recovery-serial SERIAL` để thu bằng ADB. Log từng lượt được ghi vào PC. Giữ thư mục đó khi máy reset. `qualify` ghép các kết quả cùng SHA-256 BOOT và agent, lấy kết quả gần nhất đã thực thi cho mỗi ca. FAIL, ERROR hoặc thiếu ca đều chặn kết luận đạt.

Nếu pstore có dấu `HERO73_WDT`, kết quả thu log TWRP ghi riêng `boot_decisions`. Giá trị `interrupted-probe` với `bootstatus=0` cho biết initramfs phát hiện dấu probe dang dở và chọn recovery. Trường này không xác định nguyên nhân lần boot trước bị gián đoạn.

Các ca hồi quy phía PC chạy bằng `python -B -m unittest discover` trong thư mục test-suite. Chúng kiểm lỗi COM chưa xuất hiện, timeout khi ghi và cách đọc dấu recovery.

Ca `load.internet` dùng `curlimages/curl:8.12.1` và tải image trước khi bắt đầu đo nếu máy chưa có. Ca kiểm không cần địa chỉ IP của PC. Dữ liệu tải và tệp ghi thử nằm trong vùng tạm trên USERDATA, được dọn khi ca kết thúc bình thường. Log chứa tiến độ byte, mã HTTP, lỗi curl, SHA-256, tải từng lõi và nhiệt độ. Tệp thử là bản ARM64 của Node.js 22.14.0. [SHA-256 công bố bởi Node.js](https://nodejs.org/dist/v22.14.0/SHASUMS256.txt)

Lượt máy thật `20261217-104252-5e6364` tải đủ tệp qua HTTP 200 trong 14,27 giây theo curl và khớp SHA-256. Cả tám lượt ghi và đọc lại trên UFS đều chồng thời gian tải, tổng cộng 64 MiB. Mức tải đỉnh của container CPU là 798,21% và nhiệt độ đỉnh là 67,86°C. `cpu.dvfs` và `debug.health` đều đạt sau bài tải.

Khi đối chiếu lỗi COM12 sau reboot, `usb-startup.json` lưu lần mở cổng hoặc ghi dòng trống thất bại. `usb-phases.json` lưu thời gian ghi thành công, nhận tín hiệu agent sẵn sàng và nhận phản hồi có boot ID. Cổng xuất hiện trên Windows và agent phản hồi là hai mốc riêng.

## Kết quả đối chiếu ngày 17/12/2026

- Trước bản sửa TX, `wifi.tx-burst` tái hiện `invalid TCM index 0x0 (depth 0)`. Sau khi sửa, máy hoàn thành 16 lượt TX và `debug.health` đạt.
- Trước bản sửa PHY, PCIe lần đầu báo `LTSSM 0x2`, sau đó dịch vụ thử lại và nhận DHCP. Với BOOT từ commit `f0e38fcf6`, ca `wifi.first-link` đạt ở 8,24 giây và ca `boot.clkout` hết lỗi -22. Kết quả này đến từ một lượt reboot qua TWRP.
- Ca `cpu.thermal` trên cùng BOOT đạt 68,93°C, cả tám lõi bận 100% trong phút cuối. Sau tải, giới hạn xung đã tăng lại ở cả hai cụm. Ca đọc lại tệp UFS và volume Docker qua reboot cũng đạt.
- Lượt đầy đủ nằm trong thư mục log `20261217-000616-ac9e1e`. Một lượt mở COM12 ngay sau reboot trước đó bị timeout ghi trong `20261217-000600-5e217d`.
- Lượt `20261217-100539-59b636` trên cùng BOOT phát hiện lỗi chuyển xung Mongoose lúc 20,727 giây. Đích là 1.040 MHz, ảnh trạng thái sau lỗi còn báo 1.456 MHz. `cpu.dvfs` đánh dấu FAIL và ghi số lần báo lỗi. Số lần báo lỗi bao gồm các yêu cầu bị từ chối sau khi driver đã đánh dấu cụm gặp lỗi.

## Đối chiếu lỗi DVFS và COM12

- Samsung 4.4 dùng `dfs_set_rate_switch()` trong `pwrcal-dfs.c` để lấy mức chuyển phù hợp với giá trị lớn hơn giữa xung cũ và xung đích. `dfsbig_switches` trong `S5E8890-dfs.c` chọn 1.056 MHz cho cặp 1.456 → 1.040 MHz. Samsung đặt mux và bộ chia của nguồn tạm, bật đường clock, chỉnh các bộ chia cần thiết trước khi chuyển nguồn, đổi PLL, rồi chuyển về PLL và hạ bộ chia. Bản port dùng mức tạm cố định 528 MHz cho Mongoose. Lượt `20261217-102049-d9001f` chạy đủ 24 vòng của cặp xung này qua governor userspace mà không lỗi. Khác biệt thuật toán chọn clock tạm chưa giải thích được lần lỗi dưới schedutil.
- Lượt `20261217-102131-d7e323` ghi năm lần COM12 chưa mở được và hai lần mở được nhưng ghi dòng trống timeout. Lệnh khởi động agent chỉ được gửi sau lần ghi thành công ở giây 15,03. Agent trả lời ở giây 17,14 tính từ lúc PC bắt đầu thử. Kernel xếp hàng nhận ACM khi đường USB đã kết nối và tty phía gadget đã mở. Kết quả khoanh lỗi vào giai đoạn vận chuyển USB, trước agent. Cần dấu thời gian từ tty phía thiết bị để phân biệt thời điểm mở tty với lỗi đường USB phía Windows.
- Lượt `20261217-102237-451114` lặp lại hai timeout và qua 24 vòng đổi xung nữa. Ở lượt `20261217-102435-270551`, phép đối chiếu uptime đặt mốc tiến trình console bắt đầu ở khoảng giây 11,93 theo PC. Timeout thứ nhất kết thúc ở giây 9,05, trước khi tiến trình console bắt đầu. Timeout thứ hai kết thúc ở giây 14,05 sau khi tiến trình đã được chạy. Thời điểm tiến trình mở tty chưa được đo trực tiếp. Ghi thành công ở giây 15,05 và agent phản hồi ở giây 17,12.

## Samsung 4.4 wired power (offline)

`power44.py DTB --donor PATH_TO_44` checks the compiled power DTB and 12 donor functions. See [SAMSUNG44-POWER.md](../SAMSUNG44-POWER.md). This standalone test does not access the phone.

### A53 C2 idle trial

The trial DTB is exynos8890-hero2lte-native-power-a53-idle.dtb. Build it
with CPU_IDLE and ARM_PSCI_CPUIDLE enabled on top of the Samsung wired
power profile. The regular wired power DTB is unchanged.

Run a53_idle.py with the compiled trial DTB and the build .config.
It checks the Samsung 4.4 A53 C2 timing, all eight CPU DT nodes, timer
broadcast and the existing wired power DT properties. The donor is
Samsung 57af758d, exynos8890.dtsi and exynos-pmu.c. The port only uses
the local CPU PMU path. It leaves cluster and system idle out of the trial.

On the device, verify eight WFI states and C2 disabled on all A53s first.
Enable C2 on one A53 at a time using its cpuidle state disable attribute.
Check C2 time, usage and rejected entries, verify the core can run load
again, and capture boot ID and the journal before testing the next CPU.
Verify USB, Wi-Fi and UFS still respond. If stable, repeat with all four
A53s and check temperatures under matching charger, charge state, OLED,
network and ambient conditions. Keep C2 volatile until qualified.

The opt-in case runs the first per-core check and resets each C2 switch in
a finally block. Run from the host with the current test agent installed.

    python ss7e.py test cpu.idle-a53 --disruptive --usb-wait 30
