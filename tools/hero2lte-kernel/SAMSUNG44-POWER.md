# Hero2lte · Pin và sạc có dây Samsung 4.4

Nhánh thử `hero2lte/samsung44-power` xuất phát từ `b46dfec27`. Cấu hình
thường và DTB `native` không bật driver này. Chưa xác nhận trên điện thoại.
Không dùng chung với module `hero_power` hoặc daemon ghi thanh ghi I²C.

## Nguồn và phạm vi

- [Samsung 4.4 trên 8890q](https://github.com/8890q/android_kernel_samsung_universal8890/tree/57af758d2bf2298690bfba532d461ca79d55afc9)
  cung cấp mã ở `drivers/power/supply/hero2lte/`. Hai commit nhập
  `f605a87a5`, `12cce6868` giữ các đường dẫn con theo cây gốc.
- Xem `git diff 12cce6868 205eb3633 -- drivers/power/supply` để kiểm
  từng thay đổi tương thích. MFD MAX77854 quản lý IRQ và các địa chỉ I²C.
  MUIC nhận cáp và thương lượng AFC. MAX77854 fuel gauge đọc pin.
  sec-battery chọn dòng, theo dõi nhiệt, tuổi pin và chống phồng.
  Driver charger thực hiện điều khiển dòng và AICL.
- `dac6ca30a` dùng lại phần ADC của `d6b68b14d` với C_TIME(6).
  DTS riêng ghép chân IRQ GPA1-6, I²C 1, ADC 1/3 và bảng từ
  `exynos8890-hero2lte_battery.dtsi`, `exynos8890-herolte_common.dtsi`
  cùng cấu hình EUR open 08. Không cần chép blob để thực hiện bước build này.
- API chuyển đổi gồm wakeup_source, alarmtimer, timespec64, GPIO, I²C,
  power_supply và notifier. Mã cáp và sức khỏe riêng của Samsung chỉ dùng nội bộ.
  Dòng pin xuất cho Linux theo µA, điện áp theo µV, nhiệt độ theo 0,1 °C.
  Thuộc tính nhà máy cho pin và MUIC giới hạn đọc. Không ghi PARAM.
- Bảng có 40 mục. Mục AFC 24 đặt giới hạn đầu vào 1675 mA và dòng pin
  2600 mA. Đây là cấu hình, không phải số đo. Hai mã QC riêng 40 và 41
  không có dòng trong bảng này. Không thêm mức sạc tùy ý.
- Bản này chưa tích hợp P9220, cập nhật firmware sạc không dây, dịch vụ
  Android, giao diện sạc lúc tắt máy hay sửa TWRP. Việc hiển thị % khi tắt
  nguồn thuộc một đường khởi động khác.

## Build và kiểm tra ngoại tuyến

Chạy tại gốc Git với thư mục build riêng. Cần cross compiler ARM64, Python 3,
fdtget và bản Git 4.4 ở `../kernel-rom44`. Không dùng thư mục của bản phát hành.

```bash
export ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
out=$(realpath -m ../../build/power44)
make O="$out" defconfig hero2lte.config
scripts/kconfig/merge_config.sh -m -O "$out" "$out/.config" tools/hero2lte-kernel/native.config
scripts/config --file "$out/.config" -e HERO2LTE_SAMSUNG_POWER
make O="$out" olddefconfig
grep -Fx CONFIG_HERO2LTE_SAMSUNG_POWER=y "$out/.config" || exit 1
make O="$out" -j8 Image exynos/exynos8890-hero2lte-native-power.dtb
python3 tools/hero2lte-kernel/test-suite/power44.py \
  "$out/arch/arm64/boot/dts/exynos/exynos8890-hero2lte-native-power.dtb" \
  --donor ../kernel-rom44
```

Bài kiểm so sánh bảng DTB, kênh ADC, chân ngắt, byte AFC và 12 thân hàm gốc.
Nó không mô phỏng IC và không chứng minh các nhánh điều khiển đã chạy.
Kiểm tra ADC lúc probe chỉ bắt lỗi đọc hoặc giá trị sát hai đầu thang.
Mã IRQ gốc vẫn có nhánh panic khi lặp ngắt MUIC rỗng. Cần rà đường này
trước khi thử cắm/rút trên phần cứng.

## Trước khi dùng làm bản chính

- [ ] Kiểm tra bản BOOT dự phòng, DTBH theo máy, module trùng kernel và
  tránh driver khác cùng điều khiển MAX77854.
- [ ] Kiểm tra ID chip, IRQ, địa chỉ 0x66/0x25/0x69/0x36, log probe, ADC
  nhiệt pin và IC đối chiếu với 4.4. Xác nhận dung lượng, dấu dòng và đơn vị.
- [ ] Kiểm tra cáp dữ liệu 5 V, COM12, nhận USB/CDP, rút cáp và cắm lại.
- [ ] Chỉ sau đó kiểm tra AFC với nguồn tương thích, đo V/A thực, kiểm tra
  hạ áp, giảm dòng, phục hồi, mất cảm biến và giữ log. Không cố làm nóng pin.
- [ ] Kiểm tra lại Ubuntu UFS, Wi-Fi, microSD dự phòng và reboot.
