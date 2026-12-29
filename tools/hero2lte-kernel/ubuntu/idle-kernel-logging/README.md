# Ghi log trên S7 edge chạy headless

Chỉ áp dụng cho rootfs cũ có sẵn `ss7e-kernel-log.timer`. Rootfs #44 dùng journal và không cài timer này. `install.sh` cập nhật dịch vụ chẩn
đoán đã cài. Bản này giữ journal kernel, bản chép kernel và các sự kiện
Wi-Fi/PCIe. Chế độ mặc định tắt thông báo cho từng lần đổi xung CPU và
hai tracepoint CPU idle/frequency. Timer chép log mỗi 60 giây sau lần
trước, so với 15 giây trước đây.

Chạy `sudo sh install.sh` để cài hoặc `sudo sh install.sh --rollback`
để phục hồi cấu hình đã lưu. Khi cần ghi rõ từng chuyển trạng thái CPU,
đặt `Environment=SS7E_TRACE_CPU=1` trong phần `[Service]` của một
drop-in cho `ss7e-kernel-log.service`, nạp lại systemd rồi khởi động
lại dịch vụ.

## Đo trên máy thật

Hai pha 35 giây cùng boot, cùng Wi-Fi, không cấp điện ngoài và có Docker
đang hoạt động. Pha thứ hai tắt CPU trace và tạm dừng timer. CPU bận
giảm từ 0,92% xuống 0,38%, số lệnh flush UFS giảm từ 20 xuống 12, và
số byte ghi UFS tăng từ 14,9 lên 21,9 MB. Pin báo trung bình 1,53 W và
1,66 W. Cảm biến lặp lại vài mức trong phần lớn mẫu. Phép đo chưa xác
nhận mức giảm công suất hay ghi UFS. Bản cài giữ timer 60 giây nên
khác pha tạm dừng timer trong phép thử.

Log gốc ở `stability/idle-logging-ab.jsonl`. Kiểm sau khi cài cho thấy
cả hai CPU tracepoint đã tắt, các tracepoint lỗi Broadcom và chuyển
trạng thái PCIe vẫn bật, timer hoạt động và dashboard trả HTTP 401
cho yêu cầu chưa đăng nhập.
