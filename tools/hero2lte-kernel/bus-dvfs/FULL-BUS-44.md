# DVFS INT và RAM trên SM-G935F rev 9

Nhánh `hero2lte/full-int-mif-44` dựa trên `1e22975a5` của cây 7.3. Đợt đầu chỉ kiểm tra trên PC. Xem kết quả trên SM-G935F ở cuối tài liệu.

## Nguồn đối chiếu

- Samsung 4.4 tại `57af758d2bf2298690bfba532d461ca79d55afc9`, `arch/arm64/boot/dts/exynos8890.dtsi`. Dùng thứ tự OPP, giới hạn bo mạch, thời gian giữ xung khi boot và thông số bù lạnh.
- `drivers/devfreq/exynos/{exynos-devfreq8890,exynos8890_bus_int,exynos8890_bus_mif}.c`, `drivers/cpufreq/exynos-mp-cpufreq.c`, `drivers/thermal/cpu_cooling.c` và `drivers/regulator/s2mps16.c` trong 4.4. Dùng quy tắc chặn theo yêu cầu CPU, thứ tự đổi xung và điện áp, ngưỡng Vth, SRAM và trình tự reboot.
- `drivers/soc/samsung/pwrcal/S5E8890/` trong 4.4. Giữ mã DRAM và PSCDC đã chuyển trong `samsung-dram.h`, `samsung-pscdc.h`. Tầng tương thích dùng Common Clock Framework, regulator, devfreq, thông báo đổi xung và khóa của Linux 7.3.
- ECT của G935FXXU8ETI2 được đọc ngoại tuyến để đối chiếu với `dvfs-all-levels.json` đã thu từ máy. Khi chạy, kernel dùng ECT và ASV của chip. Không đưa sboot, dữ liệu fuse hay khóa riêng vào Git hoặc ZIP.

## INT

Mức OPP là mã cho một nhóm 29 cặp mux và divider. Cột BUS0/1 là xung thực. Điện áp là giá trị ASV khi ấm của máy thử, đơn vị mV.

| OPP danh định (MHz) | BUS0/1 (MHz) | FSYS (MHz) | BUCK4 (mV) |
|---:|---:|---:|---:|
| 690 | 528 | 200 | 825 |
| 680 | 528 | 200 | 768,75 |
| 670 | 528 | 200 | 768,75 |
| 660 | 468 | 200 | 731,25 |
| 650 | 468 | 200 | 731,25 |
| 640 | 400 | 200 | 706,25 |
| 630 | 400 | 200 | 706,25 |
| 620 | 400 | 200 | 706,25 |
| 610 | 400 | 200 | 706,25 |
| 600 | 400 | 200 | 706,25 |
| 468 | 400 | 200 | 700 |
| 400 | 400 | 132 | 700 |
| 336 | 336 | 132 | 675 |
| 255 | 264 | 132 | 650 |
| 200 | 200 | 132 | 650 |

ECT vô hiệu hóa 168 và 127. Giao diện đầy đủ trả mã OPP theo Hz ở `/sys/class/devfreq/hero-int/cur_freq`. Xung BUS0 được lấy riêng ở `/sys/devices/hero-int/bus0_hz`. DT cũ vẫn dùng hai giá trị BUS0 400 và 528 MHz. Bộ điều tốc theo yêu cầu tối thiểu và tải UFS/Wi-Fi, nên khi dùng thực tế có thể bỏ qua các nấc chỉ cần cho khách hàng camera hoặc multimedia.

Giữ xung boot 40 giây. Giữ yêu cầu INT ít nhất 255 khi có UFS. Khi chưa có khách MIF, giữ ít nhất 400 theo RAM 1794. Tăng điện áp SRAM trước khi tăng BUCK4, giảm sau khi hạ BUCK4. LDO8 lấy giá trị lớn nhất giữa INT, CAM và ngưỡng ASV rồi cộng delta của chip. Với máy này, ngưỡng là 800 mV và delta 50 mV. Mạch TMU hiện có báo lạnh dưới 15°C. Khi một cụm lạnh hoặc chưa có mẫu hợp lệ, cộng 25 mV theo quy tắc giới hạn của Samsung cho cấu hình đầy đủ. Không có vòng đọc nhiệt riêng. Không sửa ngưỡng hạ xung CPU.

## MIF

| MIF danh định (MHz) | Nguồn (MHz) | BUCK1 (mV) | INT tối thiểu | Trần A53 / M1 (MHz) |
|---:|---|---:|---:|---:|
| 1794 | MIF 3588 | 925 | 400 | Theo chính sách CPU |
| 1716 | MIF 3432 | 925 | 336 | 1586 / 1976 |
| 1539 | MIF 3078,4 | 900 | 336 | 1586 / 1976 |
| 1352 | MIF 2704 | 862,5 | 255 | 1586 / 1872 |
| 1144 | MIF 2288 | 781,25 | 255 | 1586 / 1768 |
| 1014 | MIF 2028 | 743,75 | 200 | 1586 / 1664 |
| 845 | MIF 1690 | 725 | 200 | 1170 / 1456 |
| 676 | BUS3 1352 | 675 | 200 | 858 / 1248 |
| 546 | BUS3 1092 | 675 | 200 | 650 / 1144 |
| 421 | BUS3 841,75 | 600 | 200 | 546 / 936 |

Dữ liệu giữ cả 286 và 208 để đọc và đối chiếu. Mức nhỏ nhất của bo mạch theo 4.4 là 421. Mức 208 còn bị tắt trong ECT. Hai mức này không được gửi tới PMIC. Không tăng trần CPU đang có.

### Ubuntu trên UFS với bảy mức PLL

Khi có cả `samsung,hero2lte-full-bus-dvfs` và `samsung,hero2lte-mif-pll-minlock`, module `hero_bus.ko` dùng giới hạn CPU trong bảng trên cho chế độ Ubuntu PLL. Cần cập nhật cả module trong `/usr/local/lib/ss7e/mif-dvfs` và checksum khi nâng BOOT từ bản cũ. Module mới vẫn dùng giới hạn thử nghiệm với DT cũ.

Ví dụ, khi A53 ở 442 MHz và M1 ở 1.560 MHz, mức yêu cầu là 1.014 MHz. Giới hạn cũ 1.456 MHz cho M1 ở các hàng thấp từng buộc RAM lên 1.716 MHz. Khi cả hai cụm về xung thấp nhất, ECT yêu cầu 421 MHz nhưng chế độ PLL dừng ở 845 MHz. Đọc `khz` trong `/sys/module/hero_bus/parameters/mif_auto` để biết mức đã áp dụng. Trường `floor` chỉ là yêu cầu. Vẫn chuyển từng nấc và kiểm tra điện áp, Vth, nguồn xung và timing.

HSI2C15 nối S2MPS16 chạy Fast mode 400 kHz. Samsung 4.4 còn có HS 3 MHz với batcher và APM riêng. Khi đổi mức INT mà cả hai điện áp đều dưới hoặc bằng ngưỡng ASV, driver giữ nguyên LDO8 và kiểm tra lại điện áp sau chuyển. Đường khôi phục và bù lạnh vẫn đặt cả hai nguồn.

- MIF theo mức lớn hơn giữa hai yêu cầu MINLOCK. Tăng trước khi CPU tăng và giảm sau khi CPU giảm. Chỉ đi từng bước liền kề khi đổi thật.
- Các mức INT 670, 660 và 650 có dùng BUS3. Khóa chung chặn việc đổi tần số BUS3 khi một trong các mức này đang dùng nó. Phải thấy cả bốn kênh RAM trên BUS0 tạm trước khi lập trình lại PLL.
- Theo `_clk_pll141xx_set_pms`, ghi bit 5 và xóa bit 26 trong lần ghi PMS, đặt bộ đếm khóa bằng P nhân 150. 4.4 chỉ đợi PLL khóa. Log cũ ở 676 có `CON0=0xa09c0300` và `lock=450`, bit 5 đọc lại bằng 0. Bản mới kiểm thêm tần số từ M/P/S, nguồn, mux, khóa và các kênh. Chưa có bằng chứng bản mới chuyển qua được trên máy.
- Chuyển ở 421 dùng mức 546 cộng 56,25 mV cho pha CMOS, tương ứng 731,25 mV khi ấm. Kiểm BUCK1 qua cả API regulator và thanh ghi. Khi dùng tự động, quản lý thêm bù lạnh. Quét thủ công chặn hạ xung khi TMU báo lạnh.
- Giữ điều kiện hẹp cho trường hợp Vth không phản hồi ở 1352 lên 1539. Phải ghi thành công, có trạng thái ban đầu phù hợp, đúng chiều, đúng pha và BUCK1, BUCK7, LDO9 hợp lệ. Không có phép đo độc lập nào khẳng định ngưỡng analog thực.
- Chưa triển khai bộ điều khiển điện áp vòng kín qua firmware APM. Không thay đổi suspend, cpuidle, TLB hoặc lệnh SWRESET. Không suy ra hoạt động giống hệt firmware Samsung ở mọi tình huống.

## Kiểm tra gộp

`verify_bus44.py` thực hiện kiểm tra nguồn, chạy mã C bằng bộ thanh ghi giả, build kernel và module ARM64, rồi thử ZIP cài và ZIP quay lui cho cả bốn cấu hình. Dùng `--help` để xem các đầu vào. Dùng thư mục kết quả mới cho mỗi lần chạy. Ba cây build bên dưới thư mục work là `mif-bus3-ram`, `mif-seven-ro`, `int-7.3`. Mỗi cây cần thư mục `linux` đã cấu hình và các nguồn shim đã ghim. BusyBox lấy từ `mif-bus3-pms/mif-initramfs.cpio.gz`.

- Mô phỏng 15 × 14 chuyển INT, cả bình thường lẫn lạnh. Kiểm tra lỗi divider, mux, quay về xung boot, xung sàn và xung đột BUS3.
- Chạy lại mã PSCDC của driver với 5 bảng timing 14 × 38, hai trạng thái nhiệt và hai kiểu dữ liệu huấn luyện tổng hợp. Có 10 × 9 cặp chuyển cho mỗi tổ hợp. Kiểm chặn PHY bận. Bộ mô phỏng không xác nhận tín hiệu điện, tốc độ hay tính toàn vẹn vật lý của RAM.
- Trình thử TWRP dùng lệnh thật trích từ ảnh recovery và tệp giả lập BOOT. Mỗi ZIP có 9 kiểm tra, kể cả sai mã máy, sai bootloader, payload hỏng, sai phân vùng và dữ liệu đọc lại sai.

## Kết quả gộp trên PC

Mã driver `49f0dd533`, bản kiểm tra và nguồn đóng gói `f4f45c6a9`. Đã build ARM64 `7.3.0-hero2lte`, module, dashboard native và giao diện web. Đã qua 420 chuyển INT, 1.800 chuyển MIF mô phỏng, kiểm tra 29 cặp mux và divider với CCF và 72 kiểm tra ZIP. RAM và UFS thật chưa chạy. Hai bản Ubuntu giữ nguyên ramdisk. Cả bốn bản giữ DTBH Samsung có SHA-256 `cb747e2fb5bedd09fc3a1489c3ceabf2e57e6251a7d97413ddccd34d1b7a30a3`.

SHA-256 dự kiến sau khi ghi đủ BOOT, gồm phần đuôi phân vùng được giữ nguyên

```text
696873446920fed2ed5c8435078e1607be4855a13e90c2042284d6f95cfc802c  ram/expected-full.img
b67c533d4f7f32bd96828851470b9132e78edd05ba092806f70baba620bfce98  ufs-ro/expected-full.img
f23cd7ac14455a057f1640e717be278c59d420f29e11320b2ac568e76669f3bf  fixed/expected-full.img
a56c216664fcfb98b26b2ca129d199866f5d8badca44f76b8a102e11a2d6b876  full/expected-full.img
```

## Khi có người ở cạnh máy

Bốn gói đều yêu cầu BOOT đầu vào có SHA-256 `0439f686dee93d22bc864942b0b5fcc1b71cb4f1b33e32fbeb27467413d2b750`. Xác minh lại trực tiếp trước khi nạp. Mỗi gói quay lui chỉ áp dụng sau khi cài đúng gói trong cùng thư mục. Không nạp liên tiếp các ZIP cài từ cùng một mốc gốc. Không ghi PIT, bootloader, recovery hay USERDATA trong trình cài.

| Thư mục | Công dụng |
|---|---|
| `fixed` | Ubuntu đối chứng, không khởi động INT devfreq hoặc dịch vụ MIF. Đối chiếu lỗi reboot với cùng Image và ramdisk. |
| `ram` | Không có UFS và microSD. Bộ thử `sh /probe/mif-cycle.sh 4 auto-full` đi qua cả INT và MIF, giữ mẫu RAM qua các bước và kiểm lại. |
| `ufs-ro` | Kernel chỉ đọc UFS. Bộ thử `sh /probe/mif-cycle.sh 4 auto-full 1` thêm SHA-256 các mẫu từ sda14 và sda18. |
| `full` | Ubuntu dùng UFS, chỉ dùng sau khi cả hai lượt biệt lập đạt và kiểm tra kết quả filesystem. Dùng module và dịch vụ đi kèm. |

Hai bộ thử biệt lập kết thúc bằng yêu cầu về Recovery. Lỗi kẹt khi vào Recovery chưa xác định được nguyên nhân. Giữ sẵn BOOT quay lui và thu pstore ngay nếu có reset. Nếu bất kỳ bước nào lỗi, dừng trước khi mở ghi UFS.

Dịch vụ Ubuntu nằm tại `/usr/local/lib/ss7e/mif-dvfs` cùng `hero_bus.ko` và `SHA256SUMS`. Unit nằm ở `/etc/systemd/system/ss7e-mif-dvfs.service`. Sao lưu dịch vụ và module cũ khi triển khai. Cùng `uname -r` chưa đảm bảo module khớp ABI. Phải khôi phục chúng nếu quay lại kernel trước.

Trên DT mới, dịch vụ chỉ bật BUS3 khi có `/etc/ss7e-mif-bus3` chứa `hero2lte-421-1794`. Tệp mẫu đi kèm gói full. Thiếu tệp thì giữ 845–1794. Yêu cầu reboot về 421 của Samsung là tùy chọn riêng, chỉ kích hoạt khi có thêm `/etc/ss7e-mif-reboot421` chứa `hero2lte-reboot-421`. Khi đó hạ trần CPU và xác minh đồng hồ trước khi đổi MIF. Nếu chưa bật tùy chọn, dừng tự động sẽ trả RAM về 1794 MHz. Chưa bật tùy chọn này trên máy.

## Lỗi mux ISP0 khi thử trên thiết bị

Hai lượt RAM trên `f4f45c6a9` tái hiện lỗi 690 → 680 MHz tại
`ACLK_ISP0_ISP0_528`. Ở mốc lỗi, RAM đã hạ đến 845 MHz, trước các
nấc dùng BUS3. Thanh ghi nguồn cũ là `00202000`, trạng thái chọn
BUS2 là `00004000`, còn BUS2 PLL có `CON0=01500d00` với bit bật
và bit khoá đều bằng 0. Sau lệnh chuyển BUS1, mux đọc lại
`CON=04201000`, `STAT=00000000`. Quá trình phục hồi trả mux về
BUS2 và thử nghiệm kết thúc qua watchdog. Hai lượt này chạy từ RAM
và không có thiết bị khối UFS hay microSD.

Bản `f11156f87` giữ BUS2 PLL bằng Common Clock Framework cho DT bật
DVFS bus đầy đủ. Đây là cách áp dụng chính sách giữ BUS2 của Samsung
4.4 vào cấu hình AP hiện tại, vốn chưa có đường bàn giao PLL cho modem.
Chi phí điện ở trạng thái rảnh cần đo riêng. Bộ ghi sự kiện ISP0 chỉ
đọc thanh ghi và có thể nạp vào RAM để kiểm chứng. Dùng
`capture-mif-serial.py --profile auto-full --trace-int` với module
`int-trace/int_trace.ko` đã build từ đúng cây kernel đang thử.

Trên `f11156f87`, cả 15 mức INT qua được lượt xuống và lên. RAM qua
1.794 → 845 MHz và kiểm giữ mẫu. Lỗi tiếp theo tái hiện ở 845 → 676 MHz,
lần đầu chuyển nguồn RAM từ MIF_PLL sang BUS3. PSCDC pha 1 hoàn tất.
BUS3 báo 1.352 MHz, `CON0=a09c0300` và bộ đếm khóa 450. Kiểm trước
pha 2 cho thấy cả bốn kênh đã chọn bank 0 và đủ 10 thanh ghi timing
khớp ECT. Pstore dừng tại lệnh pha 2 với `sci=400 smc=338`. Việc
kiểm các thanh ghi timing chưa xác minh được tín hiệu BUS3 sau khi
chuyển mux hay toàn bộ trạng thái PHY. Chưa xác định nguyên nhân làm
pha 2 không hoàn tất. Các mức 676, 546 và 421 MHz chưa đạt bài kiểm
giữ dữ liệu trên thiết bị. Bản thử vẫn ở trên BOOT theo yêu cầu, chưa
nạp bản Ubuntu mở ghi với cấu hình này.

## Rà mã đường 845 → 676 MHz

Đối chiếu tĩnh với Samsung 4.4 `57af758d2`. Chưa build hoặc chạy
bài test sau các thay đổi dưới đây.

- `S5E8890-cmu.c`, `_pwrcal_private_mux_set_src()`. Thanh ghi TOP
  `MIF_CLK_CTRL3` điều khiển đồng thời bốn mux `MIFx_BUS_PLL_USER`.
  Nguồn 1 thực tế là đường `TOP_GATE_SCLK_BUS_PLL_MIF` theo định nghĩa
  từng kênh. Mô tả TOP tổng hợp của 4.4 dùng một parent tượng trưng
  và hàm riêng giải quyết trạng thái phần cứng. Trong CCF 7.3 mô tả
  parent được dùng trực tiếp, nên phải trỏ đến đúng gate. Sau khi
  chọn nguồn, chờ trạng thái one-hot của cả bốn kênh ở offset `0x0604`,
  như đường riêng của Samsung. Giá trị chọn vẫn đi qua CCF.
- `S5E8890-dfs.c`, `pscdc_trasition()` và
  `disable_cppll_sharing_bus012_enable()`. PSCDC ghi mux CCORE trực
  tiếp qua FIFO. Với cấu hình DVFS đầy đủ, giữ BUS0/1/2 hoạt động khi
  AP sở hữu các PLL. Không đổi chính sách của DT cũ hay giữ BUS3
  bằng cơ chế này. Trước khi đổi PMS của BUS3, kiểm tra mux CCORE
  đã ổn định và đang chọn nguồn độc lập với BUS3. Ở pha 2, kiểm tra
  các cổng xung CCORE và kiểm tra PLL/mux BUS1 khi ECT chọn BUS1.
- Hai pha PSCDC, các giá trị FIFO từ Samsung, thứ tự đổi điện áp và
  bảng DREX giữ nguyên. Lượt trước đã đọc đúng timing DREX cả bốn
  kênh nhưng dừng ở pha 2. Sai lệch đã sửa có thể ảnh hưởng lần chuyển
  nguồn đó. Dữ liệu hiện có chưa xác nhận đây là nguyên nhân duy nhất.

Lượt xác minh phần cứng tiếp theo dùng một gói RAM với bộ thử
`auto-full` đã có. Cần qua cả hai chiều tại ranh giới 845/676 MHz
và kiểm dữ liệu giữ trong RAM trước khi chuyển sang bản đọc UFS.

## Xung điều khiển PSCDC

Bản `451863771` tái hiện reset ở pha 2 của 845 → 676 MHz.
Pstore xác nhận PLL BUS1 và mux thượng nguồn CCORE đã sẵn sàng.
Timing DREX khớp ở các kênh có bản ghi còn đọc được. Log không có
mốc hoàn tất pha 2. Hai giá trị `sci=400` và `smc=338` là tham số
lệnh, không phải số đo xung đang nuôi khối điều khiển PSCDC.

Đối chiếu `pscdc_trans()` và `pscdc_trasition()` trong
`S5E8890-dfs.c` của Samsung 4.4. Thứ tự và các từ lệnh FIFO khớp.
Đọc bảng `PLL/BUS3_PLL` trong ECT G935FXXU8ETI2 theo bố cục của
`ect_parse_pll()`. Sáu hàng khớp bảng CCF đang dùng, gồm M/P/S
156/3/0 cho 1.352 MHz. Giữ nguyên các giá trị đó.

`disable_cppll_sharing_bus012_enable()` đặt xung ACLK_PSCDC về
parent 1 (SCLK_BUS1 = 800 MHz / 2), divider 1 khi trả về AP.
Trên 7.3, giữ gate điều khiển PSCDC trong DT đầy đủ, dùng CCF
áp lại cấu hình AP nếu cần và xác nhận bằng register readback.
Chặn việc chỉnh BUS3 khi xung điều khiển chưa độc lập với BUS3.
Khâu này có thể giải thích lỗi nếu trạng thái boot khác 4.4,
nhưng log trước đó không ghi mux ACLK_PSCDC nên chưa chứng minh
được máy thực tế đang lấy xung điều khiển từ nguồn nào.

Trên bản đang chạy `451863771`, CCF báo ACLK_PSCDC 400 MHz và gate
đang bật sau boot. Điều này làm yếu giả thuyết sai tần số ngay từ
đầu. Bản sửa bảo đảm đường xung bằng readback trong lúc chuyển MIF,
thay vì suy từ số xung trong báo cáo khởi động.

Samsung giữ ngắt cục bộ tắt qua thao tác ghi CTRL0 và đợi hai bit
bận hạ trong `cal_dfs_set_rate()` và `cal_dfs_set_rate_switch()`.
Bản port giữ điều kiện này trong đúng cửa sổ PSCDC điều khiển xung.
Không bọc CCF và regulator trong vùng tắt ngắt. Bản 7.3 giữ giới hạn
chờ để phát hiện lỗi. Chưa build, thử hoặc flash các thay đổi này.

## Lượt thử trên máy với xung điều khiển PSCDC đã sửa

Bản RAM `295c836d2` đã nạp qua TWRP chỉ ghi BOOT, đọc lại khớp
SHA-256 và giữ nguyên 13 hash bảo vệ. Máy chạy được sáu lần giảm
MIF từ 1.794 đến 845 MHz và kiểm giữ dữ liệu ở từng mức. Lượt thử
mất USB tại 845 → 676 MHz rồi máy tự lên COM16. Pstore ghi cấu hình
PSCDC `00201000` đã qua điều kiện chuẩn bị, BUS1/CCORE hợp lệ,
BUS3 khóa với `a09c0300`, FIFO SCI `80010001/80001000` và
`CTRL1=01900152`. Bốn bản ghi timing DREX đều có `match=3ff`.
Log kết thúc ở xác minh DREX cuối. Lượt này thiếu mốc phát lệnh
CTRL0 pha 2, nên không xác nhận được đoạn tắt IRQ đã hoàn tất
hoặc chính xác lúc nào máy treo. Các thay đổi chưa xử lý được
việc chuyển sang 676 MHz trên máy này. Chưa thử trên Ubuntu UFS.

## Đối chiếu lệnh DRAM MR14, MR22 với Samsung 3.18

Nguồn đối chiếu thứ hai là cây Exynos8890 3.18.14 cho hero2lte,
bản mirror `ae8fca2ef2cc626139d1cda12793cc9ecdee73d7`.
`pscdc_trans()`, `pscdc_trasition()` và bộ ghi PMS PLL141xx
giống mã donor 4.4 trong các đoạn dùng cho 845 → 676 MHz.

`pwrcal_dmc_set_dvfs()` ở 3.18 ghi MR14 bằng `DirectCmd_MR14`
rồi MR22 bằng `DirectCmd_MR22` ở cả hai bộ timing. Nhánh broadcast
của donor 4.4 và bản port cũ dùng MR22 cho cả hai lệnh, khiến giá
trị MR14 không được nạp cho bộ tần số đích. Log `write_vref=0`
của máy cho thấy đường broadcast được sử dụng. Bản port dùng lại
cặp lệnh từ 3.18, giữ đường hiệu chuẩn từng kênh và cách chọn bảng
timing của 4.4. Mô hình kiểm tra hiện đếm hai lượt MR22 và hai lượt
MR14 broadcast, hoặc 16 lượt MR14 khi dùng dữ liệu hiệu chuẩn
từng kênh và từng rank.

Sai lệch này vẫn có thể tồn tại khi mọi thanh ghi timing DREX
đều đọc đúng. Bài đo đó chưa đọc mode register của chip DRAM.
Chưa có kết quả build hoặc chạy phần cứng cho thay đổi này.

Cây tham chiếu đã clone vào `/home/dai/ss7e/src/kernel-samsung-318`
tại đúng commit nêu trên. So sánh lại bước 528 MHz cho thấy 3.18
chỉ dùng hàng timing riêng cho bước 936 MHz. 4.4 dùng hàng riêng
cho cả 936 và 528 MHz. ECT đang dùng có đủ 12 hàng OPP và hai hàng
chuyển tiếp. Giữ quy tắc 4.4 cho 528 MHz để dùng đúng hàng dành riêng
trong firmware hiện tại. Phần MR14 lấy từ 3.18 áp dụng sau khi chọn
hàng, nên không cần thay đổi quy tắc chọn timing.

Kiểm tra mô phỏng nay đếm tại thời điểm phát lệnh mode register,
đối chiếu giá trị MR14 và MR22 broadcast với hàng ECT của từng pha.
Điều này bắt được cả lỗi chọn sai thanh ghi lẫn sai payload.

## Kết quả MR14 và kiểm tra mux CCORE

`hero_bus.ko` từ `6de6f9b88` được kiểm SHA-256 rồi nạp vào RAM
của kernel `295c836d2`. Bộ thử tới 845 MHz và đi vào dãy pha 2
của 676 MHz. Pstore ghi BUS1, BUS3, mux PSCDC và bốn hàng timing
đã qua xác minh, dừng ở lệnh pha 2 `sci=400 smc=338`. Không có
bản ghi pha hoàn tất hoặc kiểm giữ dữ liệu tại 676 MHz. Máy lên
lại RAM qua COM16, module mới không tồn tại qua reboot.

ECT đổi `ACLK_CCORE_G3D_800` sang BUS1 tại hàng 676 MHz.
Hai input BUS1/2 của clock này bị mô tả là PLL trực tiếp trong
CCF, trong khi Samsung dùng `TOP_MUX_SCLK_BUS1/2_PLL`.
Cập nhật alias theo 4.4. Thêm đợi trạng thái one-hot sau khi đổi
năm mux TOP CCORE trong ECT, theo `pwrcal_mux_set_src()`.
Sai lệch alias ảnh hưởng cách tính rate/divider trong CCF. Chưa
chứng minh sai lệch đó làm máy reset, vì lựa chọn mux phần cứng
vẫn do cùng selector điều khiển.

## Đối chứng nguồn trên cùng thiết bị

`086fd6b67` đã nạp qua TWRP. Hash BOOT và cả 13 hash bảo vệ khớp.
Bài `auto-full` qua 845 MHz rồi mất USB ngay sau lệnh PSCDC pha 2
đi 676 MHz. Tại đây, Ubuntu chưa khởi động, DT không kích hoạt
`samsung,hero2lte-unused-rails-off` và driver tắt GPU không được nạp.
Readback trước thử cho thấy BUCK1, BUCK6, BUCK7, BUCK8, LDO8, LDO9
và LDO11 đều bật. Vì vậy không cần thao tác tắt rail của Ubuntu
để tái hiện lỗi.

Kernel Samsung 4.4 trong TWRP trên cùng máy đã qua hai vòng
845 ↔ 676 MHz bằng yêu cầu QoS tạm thời với cache đã tháo mount.
Ở 845 MHz hai kernel có cùng BUCK1 VSEL `44`. 4.4 ghi nhận
BUCK1 CTRL1 `98`, LDO9 `56` và LDO9 DVS `8e`. Bản 7.3 trước thử
ở 845 MHz có BUCK1 CTRL1 `d8`, LDO9 `d6` và LDO9 DVS `8e`.
Samsung 3.18/4.4 đặt BUCK1 do PWREN_MIF điều khiển và LDO9 chế độ
standby. Chênh lệch nằm ở hai bit chế độ, điện áp danh định giống nhau.

Tùy chọn `--vendor-rails` trên bộ thu chỉ dùng cho gói thử RAM không
có UFS/MMC. Module thử đổi đúng hai trường chế độ đã đo, giữ nguyên
bộ chọn điện áp, các bit khác và các rail GPU. Trả về chế độ trước
khi rời dải BUS3. Không áp dụng trên Ubuntu.

Phép thử chế độ nguồn đọc lại `buck1_ctrl=98 ldo9=56` trước giao dịch
845 → 676. Pha 1 và kiểm BUS3/CCORE/DREX đạt. Pstore dừng tiếp ở
`trigger phase 2 sci=400 smc=338`, máy mất USB rồi trở lại bản RAM.
Thay riêng hai mode của PMIC không giải quyết sự cố. Module chỉ lưu
trong RAM, kernel thử trên BOOT vẫn là `086fd6b67`.

Tùy chọn tách riêng `--samsung318-timing` lấy đúng cách chọn bảng trong
`pwrcal_dmc_set_dvfs()` của Samsung 3.18 khi bước chuyển tạm là
528 MHz. Firmware trên máy dùng lookup OPP 546 MHz theo cách đó,
thay cho hàng chuyển tạm số 13 của 4.4. Không trộn tùy chọn này
với chế độ nguồn thử nghiệm. Lệnh PSCDC, điện áp, PHY 676 MHz và
các nấc bên ngoài đường chuyển tạm giữ cách xử lý hiện tại.

Bản thử timing 3.18 thực sự chọn hàng 8 cho bước tạm 528 MHz.
Pha 1 hoàn tất và pstore vẫn dừng ngay trước lần chuyển BUS3.
Không đưa lựa chọn timing đó vào cấu hình mặc định.

Để phân biệt với lỗi C2, `--wfi-only` xác minh đúng bản RAM,
đủ tám CPU online và tắt các trạng thái sâu hơn WFI trên từng CPU
trước khi chạy bộ thử thường. Xác minh bằng readback từng cờ
`disable`. Phép thử dùng module đóng gói trong `086fd6b67`.

Lượt WFI qua mốc `MIF_WFI_ONLY`, giữ dữ liệu tới 845 MHz và
vẫn mất USB ngay sau marker pha 2 cho 676 MHz. COM16 tự trở lại.
Kết quả 4.4 thành công được lưu ở `samsung44-845-676.log` và
`samsung44-rails.log`. Các thử nghiệm 7.3 và pstore cùng nằm
trong `deliverables/bus44-f4f45c6a9/device/ram-086fd6b67`.
Các phép loại trừ này chưa xác minh được nguyên nhân gốc.
Đối chiếu tiếp cần bằng chứng từ thanh ghi chạy thật của 4.4
quanh pha 2 và so cùng thời điểm với 7.3. Giá trị danh định
trong ECT không đủ để chứng minh mux đã chuyển xong.

## Đối chứng yêu cầu INT tại ranh giới BUS3

Recovery 4.4 không cung cấp `kprobe_events` và chỉ có tracer
`nop`. Không lấy được dấu thanh ghi qua tracefs của bản recovery
này. Phần đối chứng đọc được qua devfreq, PMIC và ECT vẫn dùng được.

Chạy lại hai vòng trên 4.4 với cùng chương trình `test-vth44 --bus3`
và đọc INT trong mỗi mẫu. INT luôn ở 200 MHz tại 845 và 676 MHz.
Trong bộ test 7.3, vòng quét INT kết thúc bằng yêu cầu 690 MHz, nên
lần đi 845 → 676 tiếp theo chưa đối chứng với INT của 4.4.
Tùy chọn `--match-44-int` dùng đúng kernel đang nằm trong BOOT.
Nó tải script đã kiểm hash vào RAM, giữ nguyên phép quét và nhả yêu
cầu INT về 200 MHz trước bước chuyển tiếp. Xác nhận xung INT qua
`cur_freq`. Tùy chọn này không áp dụng cho UFS.

Ở 7.3, marker `MIF_SAMSUNG44_INT=200000` đã xuất hiện. Pstore
vẫn dừng tại `trigger phase 2 sci=400 smc=338`. Điều này loại trừ
yêu cầu INT 690 MHz của bài quét khỏi các điều kiện cần để tái
hiện lỗi. Log nằm trong `match-44-int.log` và
`match-44-int-pstore.log` của thư mục `ram-086fd6b67`.

Đối chiếu `pwrcal_div_set_ratio()` và mô tả divider trong
`S5E8890-cmu.c`. Bản port trước chỉ so tốc độ CCF sau lệnh
`clk_set_rate()`. Nay vẫn điều khiển qua CCF, rồi đợi bit bận 25
hạ và đọc lại trường divider vật lý trước khi đi tiếp. Kiểm cả
các divider MIF và CCORE trong ECT. Lỗi in tên clock và giá trị
thanh ghi. Thay đổi này cần xác minh trên thiết bị trước khi
kết luận ảnh hưởng tới lỗi pha 2.

`samsung44-pscdc-snapshot.patch` bổ sung hai mốc đọc thanh ghi
cho donor 4.4, chỉ ở pha PSCDC chọn BUS3 với SMC 338. Các mốc
đọc CTRL0/1, PLL BUS3, mux MIF, mux CCORE, nguồn PSCDC và bốn
PLL MIF. Đã xác minh patch áp dụng được cho cây donor
`57af758d`. Cần build và xác nhận donor tái hiện lượt chuyển
thành công trước khi dùng bản ghi làm đối chứng với 7.3.
Recovery Samsung đang dùng vẫn là ảnh có sẵn.

Module từ `96fc262f1` đã nạp vào RAM và qua kiểm hash. Các
divider đi qua bước chờ và readback, bài thử vẫn mất USB ở
845 → 676 MHz. Pstore dừng ở marker ngay trước CTRL0 pha 2
và không có báo lỗi divider. Xem `divider-check-pstore.log`
trong thư mục thiết bị `ram-086fd6b67`.

### Tạo bản ghi từ donor Samsung 4.4

Cây donor có dấu vết được tách vào
`/home/dai/ss7e/build/ubuntu-lvm/samsung44-pscdc/source` từ
`57af758d`. Script `build-samsung44-pscdc.sh` áp patch, dùng
cấu hình Android đã lưu và toolchain GCC 4.9 sẵn có. Bản RAM giữ
driver lưu trữ của donor vì phụ thuộc build cũ. Init đặt cờ chỉ đọc
cho các đĩa đã nhận diện và bài thử chạy với mọi phân vùng chưa
mount. KernelSU tắt. Nguồn donor này khác commit của TWRP đang
chạy, nên phải xác minh lại các lần chuyển hai chiều trên cùng
thiết bị trước khi dùng bản ghi làm mốc.

`package-samsung44-pscdc.py` ghép ramdisk BusyBox và chương trình
`test-vth44` với header vendor cùng DTBH đã xác nhận cho bootloader
của máy. Hai ZIP chỉ ghi BOOT và được kiểm bằng applet của TWRP.
Serial của cổng USB probe là `SS7E-SAMSUNG44-MIF`. Chạy
`/probe/run-comparison.sh` để kiểm điều kiện và đọc các mốc
`hero_mif44: before` và `hero_mif44: after`.

Bản đối chứng đã build và cả hai ZIP qua kiểm bằng applet TWRP.
Nạp thử ghi đúng BOOT, SHA-256 toàn phân vùng
`0ba558a540782279c43389846252502cbf2ef9b420f65fb6bf88b12639063754`,
và 13 phân vùng bảo vệ khớp hash. Sau reboot PC chưa thấy CDC ACM
hay ADB. Chưa biết kernel đã vào init hay lỗi trước đó. Chưa thu
được dấu vết Samsung từ bản build này. ZIP quay lui đã xác minh
nằm cùng ZIP cài trong thư mục thiết bị `samsung44-snapshot`.

TWRP sau lượt đầu đã lấy được `/proc/last_kmsg`. Kernel donor
`4.4.302-g57af758d-dirty` hoảng ở khoảng 0,15 giây tại
`exynos_chipid_early_init` vì không tìm thấy node `chipid`.
Gói lượt đầu giữ DTBH của 7.3, vốn không cung cấp binding
chipid của Samsung 4.4. Log ở `samsung44-snapshot/recovery-last-kmsg.log`.

`7b691846f` dùng DTBH từ recovery Samsung 4.4 thực sự chạy trên
máy, với SHA-256 `44fee8d8eb8f721ca35dc4f28ba979f074c89850e8c1c24ae9b3297352be19bc`.
Bản R2 đã qua kiểm cài và quay lui, TWRP xác nhận BOOT cùng 13
hash bảo vệ. SHA-256 BOOT đã ghi
`d2f55db9915f259039cb2863581febb0b45e6dba2ec525967ec00ba78ac07b82`.
R2 vẫn chưa hiện USB trong 40 giây. Chưa quan sát được liệu R2
đã qua chipid hay chưa. ZIP cài và quay lui nằm cùng thư mục
thiết bị `samsung44-snapshot-r2`.

R3 chạy tới `/init` rồi dừng ở bước `busybox --install`, trước khi
mount các filesystem ảo và trước khi thử MIF. BusyBox tìm chương trình
gốc qua `/proc/self/exe` ở bước này. Log thu từ TWRP nằm ở
`samsung44-snapshot-r3/last-kmsg.log`. Panic muộn hơn có stack
`hard_reset_hook_callback` và không thuộc phép thử MIF.

R5 tạo sẵn các alias còn dùng trong ramdisk từ danh sách applet đã
kiểm của BusyBox. Bài đo tự chạy sau khi xác minh thiết bị lưu
trữ chỉ đọc, rồi yêu cầu reboot vào TWRP. TWRP đã ghi đúng SHA-256
BOOT `ae32d7b230ebca551c7210994d4aa76c820db10e29d1f95b485916216b41bc95`
và xác nhận 13 hash bảo vệ. Gói cài và rollback nằm trong
`samsung44-snapshot-r5`.

Đã đối chiếu hai cây Samsung 3.18 và 4.4. Hai cây dùng cùng trình
tự ghi FIFO và trigger PSCDC trong `S5E8890-dfs.c`, kể cả thứ tự
mux/div CCORE. Khác biệt lookup timing tạm của 3.18 đã thử riêng
ở 7.3 mà vẫn kẹt. Đối chứng phần nguồn dùng thiết lập RAM có
GPU và các rail bộ nhớ còn bật, không áp dụng chính sách tắt rail
của Ubuntu. Lỗi vẫn tái hiện trong bản đó.

R5 chạy đúng hai vòng 845 ↔ 676 MHz, báo PASS và tự vào TWRP
sau 42 giây chạy kernel. Bản ghi nằm trong
`samsung44-snapshot-r5/last-kmsg.log`.
Đối chứng 7.3 dùng module RAM và INT 200 MHz. Bản ghi
`ram-086fd6b67/r5-comparison-73-pstore.log` khớp cả bảy trường
ở mốc trước CTRL0 của Samsung 4.4
`ctl=00000000 sci=01900152 bus3=a09c0300 memmux=00200000/00001000 ccore=00004000 pscdc=00201000 mifpll=00c30301/00c30301/00c30301/00c30301`.
Sau CTRL0, Samsung ghi nhận mux MIF sang BUS3
(`00203000/00008000`) và status CCORE sang BUS1 (`00002000`).
Bản 7.3 mất phản hồi sau mốc `trigger phase 2 sci=400 smc=338`;
không tới được mốc kiểm nguồn xung sau chuyển.

Mốc `hero_mif_phy` đọc thêm chế độ DMC, MR13 chờ ghi, điều khiển
training, offset và hai bank PHY cho cả bốn kênh ở cùng điểm
giao dịch. Chỉ dùng log của bốn kênh trong cùng một lượt 845 → 676,
vì donor có thể tự xuống 676 ở các thời điểm khác.

`hero_unused_rails_off()` chỉ chạy nếu DT bật cả đường tắt media
và `samsung,hero2lte-unused-rails-off`. Danh sách nó ngắt gồm
BUCK6, LDO11 của GPU, và LDO25/30/31/34/37. BUCK8 dùng chung
được giữ bật. Bản đối chứng RAM không dùng chính sách này.
Các phép đo không loại trừ ảnh hưởng của những nguồn đó đến
các lỗi khác, ví dụ shutdown hoặc resume.

### TOP_MUX_MIF_PLL ở đường BUS3

`pscdc_switch()` trong Samsung 3.18 và 4.4 gọi
`pwrcal_pll_disable(MIF_PLL)` sau pha 1. Hàm này chọn OSC qua
`TOP_MUX_MIF_PLL` trước khi tắt PLL. Samsung ghi
`MIF_CLK_CTRL2[12]` rồi chờ trạng thái one-hot ở bốn
`CLK_STAT_MUX_MIFx_PLL[13:12]`. Khi chọn lại MIF PLL, đường
`pwrcal_pll_set_rate()` chờ PLL sẵn sàng rồi chọn lại mux.

Module 7.3 trước đó chỉ kiểm PLL đã tắt khi đi vào BUS3.
Ảnh chụp MIFx_PLL_CON0 xác nhận PLL đã tắt, nhưng các thanh ghi
đó không cho biết mux còn trỏ đến PLL hay đã sang OSC.
Bản thử hiện tại phục hồi cả hai trình tự tại ranh giới BUS3.
Có thể tìm marker `hero_mif: MIF PLL mux select=0 on all channels`
khi đi xuống và `select=1` khi quay lại. Build module đạt.
Bài thử RAM #16 bên dưới kiểm tra cả hai chiều và dải tự động.

Bộ kiểm log yêu cầu selector của PLL và trạng thái one-hot cả bốn
kênh tại từng mốc nếu module mới cung cấp dữ liệu. Khi xác nhận
một log mới, dùng `capture-mif-serial.py LOG --verify-log --profile
auto-full --require-pll-mux` để từ chối luôn log thiếu toàn bộ trường
mux. Test fixture kiểm cả chiều về PLL và trường hợp một kênh
còn báo nguồn cũ. Log pstore giữ marker kiểm mux và mốc PHY
cho trường hợp máy reset trước khi bài thử hoàn tất.

## Kiểm tra BUS3 trên SM-G935F với Linux 7.3

Bản #16 chạy từ RAM, tắt UFS và MMC. Profile `auto-full` với
`--match-44-int` qua 18 bước thủ công và 36 bước tự động. Cả 26
lần kiểm tra RAM đều đạt. Khi qua 845 → 676 MHz, cả bốn kênh có
`mif_pll_mux=0 status=1/1/1/1`. Chiều về ghi nhận PLL khóa và
`mif_pll_mux=1 status=2/2/2/2`. Tại 845 MHz đã kiểm tra 29 điểm INT
trên 15 mức từ 200 tới 690 MHz. Đây là phép thử sau khi phục hồi
trình tự mux, chưa tách riêng ảnh hưởng của từng thay đổi.

Trên PC Ubuntu, để giữ quyền console thử nghiệm sau mỗi lần USB
kết nối lại, đặt dòng sau vào `/etc/udev/rules.d/99-ss7e-mif.rules`.
Đổi `dai` thành tài khoản chạy bài thử rồi chạy `sudo udevadm control
--reload-rules`. Quy tắc chỉ áp dụng cho serial của initramfs MIF.

```udev
SUBSYSTEM=="tty", KERNEL=="ttyACM*", ATTRS{idVendor}=="1d6b", ATTRS{idProduct}=="0104", ATTRS{serial}=="SS7E-RAM-MIF", OWNER="dai", MODE="0660"
```

Bản #17 dùng UFS chỉ đọc và `--profile auto-full --require-ufs
--require-pll-mux` khi xác minh. Kết quả đạt 54 lần chuyển, 26
lượt kiểm RAM, 28 điểm INT trên 14 mức (tối thiểu 255 MHz). Sáu
mẫu gốc 4 MiB ở đầu, giữa và cuối sda14, sda18 khớp cả 150 lần
đọc trực tiếp sau đó. Các phép thử này không xác nhận toàn bộ UFS
hay điện áp analog. Cả #16 và #17 vẫn ghi nhận `unconfirmed=3`
và `no_echo=1` ở Vth.

Trên Ubuntu #15 với ext4 ở sda19, kiểm tra lần lượt 12 × 16 tổ
hợp CPU, so với MINLOCK trong ECT rồi trả giới hạn CPU ban đầu.
Cả 192 tổ hợp đều khớp. Mức 1716 là bước trung gian, không phải
đích của các yêu cầu từ hai cụm CPU đang hoạt động đủ tám lõi.
`test-native-bus.py --profile full` ghi nhận 10 lần đổi nguồn
trong các mẫu và 181 lượt I/O đạt kiểm tra dữ liệu tệp tạm.
Với schedutil, tải kết hợp đưa MIF lên 1794 MHz. Sau tải đã thấy
A53/M1 ở 442/728, MIF 421 và INT 255 MHz. Không bật tùy chọn
`ss7e-mif-reboot421`. Khi dừng dịch vụ, RAM trở về 1794 MHz.

## Phối hợp xung trên Ubuntu với cấu hình full-bus

### Phân phối tác vụ

Các trọng số DT là ước lượng tương đối trên chiếc SM-G935F thử nghiệm.
Mỗi bài đơn luồng chạy ba lần ở xung tối đa của từng cụm. Tỷ số tốc độ
M1/A53 theo trung vị của từng bài là 1,65 cho chuỗi phép tính số nguyên
độc lập, 1,12 cho nhánh phụ thuộc dữ liệu, 3,75 cho số thực, 4,24 cho
vòng lặp xử lý mảng và 1,44 cho SHA256. Lấy trung vị năm tỷ số chia cho
2288/1586 được khoảng 1,143 lần trên mỗi MHz. Linux chuẩn hóa trọng số
thành 621 cho A53 và 1024 cho M1 khi CPUFreq đăng ký đủ hai cụm.

Driver đăng ký 12 mức năng lượng A53 và 16 mức M1. Công suất động mỗi
nhân được ước tính theo hàm `get_power_value()` trong
`exynos-mp-cpufreq.c` của Samsung 4.4, hệ số tương ứng 10 và 68.
Nhân hệ số với xung MHz và bình phương điện áp µV rồi chia cho 10¹¹
để lấy µW. Mô hình chưa tính dòng rò, DRAM và liên kết bus. EAS tham gia
chọn CPU khi hệ thống còn dư năng lực. Thiết lập affinity, cơ chế cân bằng
khi quá tải và bảo vệ nhiệt `step_wise` vẫn có hiệu lực.

Trên M1, schedutil xét các nhân đang có tác vụ sẵn sàng chạy, yêu cầu
ít nhất 25% năng lực và không bị hạ trần bởi uclamp. Ngoài nhân có yêu
cầu cao nhất, mỗi nhân còn lại đóng góp 1/4 yêu cầu của nó, tối đa 1/8
năng lực một nhân. Tổng được chặn ở 100% và chỉ dùng khi cao hơn yêu
cầu thông thường. Tải đơn luồng giữ cách tính cũ. CPUFreq áp dụng
giới hạn QoS và kiểm tra MIF trước khi tăng xung.

### Ngắt và lưu lượng

Khi khởi tạo, UFS dùng CPU1, PCIe dùng CPU2 và DWC3 dùng CPU3. PMIC vẫn
ở CPU0. Linux có thể đổi đích ngắt sau khi hotplug hoặc thay affinity.

Khi hệ thống đang chạy, HSI2C của S2MPS16 xử lý trực tiếp FIFO cho giao
dịch 1–2 byte với địa chỉ 0x66 ngoài ngữ cảnh atomic. Nếu có lỗi, driver
vô hiệu hóa đường xử lý ngắn và ghi `PMIC FIFO disabled` vào dmesg.
Điện áp CPU vẫn được đọc lại từ thanh ghi sau khi chờ ổn định. Các mức
điện áp OPP giữ nguyên.

UFS và Wi-Fi đếm riêng số byte đã truyền trong cửa sổ 100 ms. Mỗi mức
giữ yêu cầu tối thiểu trong 300 ms kể từ lúc vượt ngưỡng. Cả ba mức đều
tránh dùng BUS3 làm nguồn xung. Các mức sàn do boot, ECT và UFS vẫn có
thể nâng xung thực tế.

| UFS Mbit/s | Wi-Fi Mbit/s | INT yêu cầu MHz | BUS0 MHz |
| --- | --- | --- | --- |
| 128 | 40 | 336 | 336 |
| 384 | 80 | 400 | 400 |
| 1024 | 150 | 690 | 528 |

Đọc `/sys/module/hero_int/parameters/traffic_khz` cùng với
`/sys/devices/hero-int/bus0_hz`. Khi yêu cầu lưu lượng bằng 0, các mức
sàn khác vẫn áp dụng. PCIe L1.2 có chính sách riêng. DT cũ thiếu thuộc
tính phân cấp lưu lượng vẫn giữ một ngưỡng yêu cầu xung đỉnh.

### Kiểm tra

Sau khi hết thời gian giữ xung lúc boot, chạy `sudo bash test-coordination.sh`
với debugfs đã mount để đọc trạng thái EAS, Energy Model, đích ngắt, MIF
và lỗi ext4. Chạy riêng `test-pressure.sh` với chương trình `pressure-copy`
để kiểm tra yêu cầu xung RAM.

Dùng `sudo bash test-traffic.sh` khi không chạy tải khác để kiểm tra ba
ngưỡng INT và nhả yêu cầu. Phép thử cần fio và 96 MiB trống trong
`/var/tmp` trên ext4. Script chỉ ghi tệp tạm, kiểm tra SHA-256 sau khi
đọc rồi xóa tệp. Lưu lượng Wi-Fi đồng thời có thể làm thay đổi kết quả.

### Đo trên SM-G935F, Ubuntu 7.3, bản #28

Cùng máy và cùng bài đo, #25 làm mốc. Máy cắm USB, bật Wi-Fi. Số ngắt
và CPU bận lấy từ cửa sổ 20 giây, không quy đổi thành công suất pin.
Tốc độ sao chép RAM trên A53 là trung vị ba lượt ghim cụm A53 ở
1586 MHz và M1 ở 728 MHz. Thử UFS bằng fio với direct I/O trên tệp tạm.

| Phép đo | #25 | #28 |
| --- | ---: | ---: |
| Ngắt HSI2C PMIC mỗi giây khi tải nền | 1456 | 719 |
| CPU bận trong cùng cửa sổ | 0,82% | 0,86% |
| Sao chép RAM A53 với MIF tự động, MB/s | 4218 | 4235 |
| UFS đọc ngẫu nhiên 4 KiB QD8, IOPS | 5406 | 5479 |
| UFS đọc ngẫu nhiên 4 KiB QD8, p99 µs | 2212 | 1909 |
| BUS0 khi ổn định ở tải trên, MHz | 528 | 336 |
| UFS đọc tuần tự 256 KiB QD8, MB/s | 228,5 | 231,0 |

Trong bài luân phiên tải nhẹ, nặng, nhẹ không ghim CPU, EAS đặt 633/655
mẫu vòng lặp nhẹ lên A53 và 22235/22688 mẫu nặng lên M1. Đây là số lần
lấy mẫu đầu mỗi vòng lặp. Khi tắt EAS trong hai lượt đối chứng, cả ba pha
đều ở M1. Sau khi kiểm tra đã bật lại EAS.

Đọc UFS ở 8, 27, 70 và 170 MiB/s lần lượt cho yêu cầu INT 0, 336,
400 và 690 MHz. Khi tải dừng, yêu cầu về 0. Tải kết hợp CPU, RAM, UFS
và Wi-Fi đưa MIF lên 1794 MHz. Dữ liệu tệp tạm khớp SHA-256. Các ngưỡng
Wi-Fi được kiểm tra bằng mô phỏng riêng. Mạng 2,4 GHz trong lần đo này
không đủ nhanh để xác minh toàn bộ ngưỡng trên máy.

Bài tải ngắn dùng bốn tác vụ ghim vào từng cụm trong 220 ms, đo thời
gian tới 90% trần xung. Với cùng sáu lượt mỗi cụm, trung vị A53/M1 là
55,7/125,2 ms ở #25 và 32,8/110,1 ms ở #28. Tính cả 12 lượt bổ sung trên
#28, trung vị là 50,2/118,3 ms. Cả 18 lượt trên mỗi cụm đều giảm về tối
đa 546 MHz trên A53 và 936 MHz trên M1 trong cửa sổ 200 ms sau tải.
Khi kết thúc phép thử sao chép, đã ghi nhận A53/M1 ở 442/728 MHz,
MIF ở 421 MHz và BUS0 ở 264 MHz.

Với OpenSSL SHA-256, 8 tiến trình, khối 8192 byte trong 20 giây, khi
cùng bắt đầu ở 45,4 °C, #25 đạt 5958 MB/s và #28 đạt 5754 MB/s
(giảm 3,4%). Nhiệt đỉnh đều 75,4 °C. Bộ giới hạn nhiệt hoạt động ở
66/83 mẫu trên #25 và 74/83 mẫu trên #28. Nhiệt độ pin cuối các lượt
và trạng thái sạc khác nhau, nên chưa thể tách riêng tác động của
thuật toán và điều kiện tản nhiệt. Không thay đổi ngưỡng bảo vệ.

Lặp lại cùng bài SHA-256 trên #28 từ 42,1 °C, máy đạt 5950 MB/s,
thấp hơn 0,13% so với lượt #25. Xung M1 trung bình đạt 2108 MHz,
nhiệt đỉnh 75,4 °C và 67/83 mẫu bị giới hạn nhiệt. Do nhiệt độ đầu
khác nhau, kết quả này chưa đủ để kết luận hai bản có hiệu năng
tương đương ở cùng điều kiện nhiệt.

Cuối bài thử, CPU DVFS, MIF, PCIe và ext4 không ghi nhận lỗi. PMIC
vẫn không xác nhận được Vth khi tăng xung MIF qua 1539 MHz. Bộ đếm
`unconfirmed` tăng 145 lần trong 145 lần chuyển lên. Chưa xác minh
được điện áp ngưỡng này bằng phép đo phần cứng.
