# Bộ test Galaxy S7 edge chạy Ubuntu 24.04

[Danh sách từng ca, tiêu chí đạt và lệnh chạy lại](TEST-CASES.md)

Mã test nằm trong Git. Windows giữ một phiên COM12 cho cả lượt chạy và chỉ gửi mã ca kiểm qua JSON. Ubuntu chạy chương trình `device.py` đã cài. Log nằm trên PC, mỗi lượt một thư mục, ghi trực tiếp trong lúc chạy.

## Cài trên PC và điện thoại

Cần Python 3.11 trở lên trên Windows, gói `pyserial`, cáp USB có dữ liệu và shell root Ubuntu trên COM12. Cần Python đầy đủ trên Ubuntu, cùng các gói của ca tương ứng như `busybox-static`, Docker và bộ lệnh hệ thống. Nếu thiếu Python đầy đủ, cài gói `python3` từ Ubuntu trước. Lệnh `install` đưa agent qua mạng LAN, kiểm SHA-256 rồi cài vào `/usr/local/lib/ss7e-test/device.py`. Thực hiện một lần cho mỗi bản agent hoặc mỗi rootfs thử. Dùng `--port` nếu Windows đổi số COM.

Mở PowerShell trong thư mục này. Thay địa chỉ IP theo máy đang dùng.

```powershell
python -m pip install pyserial
python .\ss7e.py install --bind 192.168.1.28 --target 192.168.1.83
python .\ss7e.py list
python .\ss7e.py test quick
python .\ss7e.py test wifi.single --bind 192.168.1.28 --target 192.168.1.83
python .\ss7e.py test storage wifi docker stress --bind 192.168.1.28 --target 192.168.1.83
```

Cho phép TCP từ IP S7 edge tới Python trên mạng thử nếu firewall PC hỏi. Fixture có URL ngẫu nhiên và kiểm đúng IP của điện thoại.

## Phạm vi

| Nhóm | Ca kiểm |
| --- | --- |
| hardware | Ubuntu systemd trên UFS, 8 lõi, RAM, DVFS và nhiệt, framebuffer và console OLED, pstore, dấu panic và lỗi UFS |
| thermal | Ngưỡng hạ xung, 90 giây tải 8 lõi, nhiệt độ ổn định và khôi phục giới hạn xung khi nguội |
| storage | Ghi, flush và đối chiếu SHA-256 trên USERDATA và SS7E_DATA, đọc cấu hình TRIM |
| wifi | Kết nối, DHCP, route, BCM4359, dịch vụ retry, gửi đồng thời nhiều mức ưu tiên, tải đơn và song song có kiểm hash, tải xuống UFS và giải nén offline |
| docker | Module đúng phiên bản gồm `xt_nat`, overlay2, cgroup v2, CPU quota, swap zram thực tế, OOM, volume, DNS, NAT, publish cổng 18080 từ PC |
| stress | Tạo/gỡ container với network none và bridge, kéo image, 8 worker tải cùng mạng và UFS, ghi tải/xung từng lõi và nhiệt |
| physical | Nhìn OLED, cold boot Wi-Fi, tắt/bật điểm phát trên cùng boot, quan sát tự phục hồi PCIe, microSD fallback qua USB, đọc lại tệp UFS qua reboot |

`test all` liệt kê và thử toàn bộ ca. Một số ca cần hai môi trường boot hoặc thao tác tay. Chạy riêng những ca đó rồi dùng `qualify` để tổng hợp theo SHA-256 của BOOT và SHA-256 của agent. Lệnh trả mã khác 0 khi còn FAIL, ERROR hoặc ca thiếu. Muốn giới hạn bộ lượt dùng để kết luận, truyền tên các thư mục lượt chạy theo thứ tự cũ đến mới sau `qualify`. Dùng thư mục `--out` mới cho mỗi bản cần chốt.

```powershell
python .\ss7e.py test oled.visual --interactive
python .\ss7e.py test wifi.ap-cycle --interactive
python .\ss7e.py test wifi.cold --interactive --before-boot BOOT-ID-CU
python .\ss7e.py qualify
```

Lấy boot ID cũ trong `device-start.json`, tắt máy hoàn toàn rồi bật bằng nút nguồn cho ca `wifi.cold`. Để kiểm UFS qua reboot, chạy `test ufs.persistence.prepare --disruptive`, reboot thường, rồi chạy `test ufs.persistence`. Với volume Docker, chạy `test docker.volume.prepare --disruptive`, reboot rồi chạy `test docker.volume.reboot`.

Không dùng boot.sd.prepare hoặc boot.sd.restore của Debian khi Ubuntu đang được ưu tiên. Ca boot.sd chỉ dùng khi đã boot từ microSD.

## Đọc log

Mặc định `ss7e-test-results` trong thư mục hiện tại. Dùng `--out` để lưu ở nơi khác. Các tệp chính gồm `summary.json`, log JSON từng ca, `serial.log`, `device-logs.json` và `http.log` nếu có tải LAN. `--recovery-serial` giới hạn việc thu hồi qua ADB vào đúng S7 edge ở TWRP. Có thể chạy thu hồi sau khi vào TWRP nếu lúc reset USB chưa nhận.

```powershell
python .\ss7e.py collect --recovery-serial MA-ADB-CUA-S7
```

Ca kiểm ghi marker đầu và cuối qua pmsg. Với reset cứng, kết quả phụ thuộc RAM lưu pstore và phần dữ liệu đã tới PC. Lượt gián đoạn là ERROR trong báo cáo. PASS áp dụng cho tải, điều kiện và bản đã ghi trong báo cáo. Suspend, cảm ứng, camera, sensor hub và AFC nằm ngoài bộ kiểm này.


### Tái hiện reset dưới tải

`test wifi.single wifi.parallel wifi.ufs` tách tải LAN vào RAM, tải song song và tải tệp nén xuống UFS rồi giải nén offline. Chọn `--mib 32` khi cần tăng cỡ tệp. `test docker.churn.none docker.churn.bridge docker.pull` tách vòng đời container khỏi lần kéo image. Để thử đúng image từng gây reset, dùng `test docker.pull --image python:3.12` hoặc `--image postgres:16`. Ca kéo image yêu cầu tải lớp mới. Image đã có sẵn có thể cho kết quả SKIP. Suite giữ nguyên các image có sẵn.

`wifi.pcie-recovery` kiểm bằng chứng endpoint BCM4359 bị mất rồi phục hồi trên cùng boot. Ca này là SKIP cho tới khi journal ghi nhận một sự kiện thật. `ufs.trim` chỉ đọc khả năng discard và lịch fstrim, đủ để phát hiện cấu hình thiếu mà không gửi lệnh TRIM trong bài tải.

Trong lúc test, agent đẩy các dòng kernel liên quan tới Wi-Fi/PCIe, UFS, watchdog và panic qua COM12 để PC ghi ngay vào `serial.log`. `device-logs.json` bổ sung các dòng dmesg, journal, pstore và bootstatus còn truy cập được.

## Xung tự động và LED RGB trên Ubuntu ext4

Chạy `sudo python3 dvfs-rgb.py --expect-mif` trên điện thoại sau khi dịch vụ
MIF đã hết 40 giây giữ xung ban đầu. Bài thử giữ governor CPU schedutil,
lấy mẫu lúc ít tải, khi tải CPU, khi tải CPU cùng ghi và đối chiếu SHA-256
trên UFS, rồi khi tải đã dừng. Bài thử kiểm tra lần đọc đồng nhất của
nguồn xung và mux trên bốn kênh MIF. Log ghi mức xung quan sát được và
số lần chuyển do driver báo. Tệp thử UFS được tạo trong `/var/tmp`.

Ba kênh RGB được bật lần lượt trong giới hạn hiện tại của driver. Bài thử
đọc lại độ sáng qua MAX77854 và trả cả ba kênh về mức ban đầu. Việc đọc
thanh ghi xác nhận đường điều khiển điện tử. Quan sát màu sáng cần kiểm
tra trực tiếp trên máy.

## Kiểm tra tiết kiệm điện trên UFS

Chạy từ thư mục này trên PC với SSH đã cấu hình cho S7 Edge, Wi-Fi
đã kết nối và debugfs đã mount trên Ubuntu. Dùng DT full-bus có
Power Save, UFS runtime PM và tắt clock media.

```sh
ssh ss7e 'sudo -n python3 -u -' < idle-power.py
```

Bài kiểm tra xác nhận Wi-Fi, PCIe, DVFS, UFS và clock media. Mặc định
chạy tám vòng và kiểm tra bộ đếm lỗi sau từng lần thức. Thêm
`--cycles 20` sau `python3 -u -` để thử lâu hơn.
Mỗi vòng ghi 4 MiB vào cùng một tệp tạm trong
`/var/tmp`, chờ host UFS nghỉ, đọc qua `O_DIRECT` rồi so SHA-256.
Tệp tự đóng khi thoát. Dừng các tải I/O khác để UFS có thể nghỉ trong
thời hạn 20 giây mỗi vòng. Thời gian đọc gồm cả lúc host thức dậy.
Đo công suất pin riêng sau khi bài thử kết thúc.

## Kiểm tra DMA của UFS trên bản full-bus từ #31

Chạy lúc máy rảnh, giữ thiết lập hàng đợi mặc định và mount tracefs,
debugfs. Lệnh sau dùng tệp tạm trên ext4 của sda19 và 16 MiB tmpfs.

```sh
ssh ss7e 'sudo -n bash -s' < ufs-dma.sh
```

Bài thử kiểm tra mỗi yêu cầu tối đa 512 KiB, mỗi đoạn DMA tối đa 4 KiB
và scheduler mặc định `none`. Nó đối chiếu SHA-256 giữa ghi trực tiếp,
đọc qua cache và chiều ngược lại. Một phiên trace riêng đếm các lần ánh
xạ UFS vào vùng RAM cao và các lần phải dùng SWIOTLB. Mã thoát 2 nghĩa
là kernel chưa cấp vùng đệm thử ở RAM cao, cần đo lại. Mã 0 yêu cầu
có ánh xạ RAM cao, không có lần sao chép qua SWIOTLB và không có lỗi
trên UFS hay ext4. Tất cả tệp tạm và phiên trace được dọn khi thoát.

## Kiểm tra hoàn tất lệnh UFS trên #36

Dùng fio hỗ trợ io_uring và libaio, có ít nhất 256 MiB trống trên
/var/tmp. Chạy khi UFS không có lỗi và debugfs đã mount.

```sh
ssh ss7e 'sudo -n bash -s' < ufs-completion.sh
```

Hai tác vụ dùng chung bộ điều khiển UFS, mỗi tác vụ ghi ngẫu nhiên
32 MiB vào tệp riêng rồi đọc và kiểm CRC32C. Một tác vụ dùng ngắt,
tác vụ còn lại yêu cầu IOPOLL. Script kiểm tra bộ đếm lỗi UFS và ext4
trước và sau, rồi xóa thư mục tạm. Cờ hipri yêu cầu polling ở tầng
io_uring. Để xác nhận đường đi trong driver, cần theo dõi thêm bằng trace.
