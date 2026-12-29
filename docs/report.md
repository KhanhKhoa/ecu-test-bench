# Report và log

Sau mỗi lần chạy flash, hoặc chạy script CAPL có test case, tool tự ghi report HTML vào thư mục `reports` cạnh file sequence / script, tên dạng `demo_test_2026-12-29_20-16-11.html`. Bấm **Open report** để xem. Dòng lệnh cũng vậy; dùng `--report <file.html>` để chọn chỗ lưu.

Cùng lúc, lưu lượng trong suốt lần chạy được ghi ra file riêng, cùng tên với report và có link trong report:

| File | Nội dung | Mở bằng |
|---|---|---|
| `.asc` | Mọi frame CAN/CAN FD trên các kênh đang bật, cả gửi, nhận và error frame | CANoe/CANalyzer, trình soạn thảo |
| `.pcap` | Dữ liệu UDP, TCP và DoIP mà tool gửi và nhận | Wireshark |

Chọn chỗ lưu ở **Setup > Log folder** (hoặc `log_dir = ...` trong file cấu hình, `--log-dir <folder>` với dòng lệnh): report và log của mọi lần chạy vào chung thư mục đó. Để trống thì lưu vào `reports` cạnh script hoặc sequence. Nếu không ghi được vào thư mục đã chọn, tool báo lỗi và không bắt đầu chạy. Nút **Open logs** ở trang CAPL, Flash và Setup mở thư mục này.

Log được ghi xuống đĩa liên tục nên không giới hạn thời gian chạy, và vẫn còn nếu tool bị tắt đột ngột. File chỉ được tạo khi có dữ liệu. Thời gian tính từ lúc bắt đầu chạy, khớp với cột "+ s" trong report. Tắt bằng ô **Traffic log** ở trang Setup hoặc `log_traffic = 0`. Với dòng lệnh, `--report x.html` tạo thêm `x.asc` và `x.pcap`; `--asc` đổi chỗ lưu log CAN.

`.pcap` lấy dữ liệu ở tầng socket: nội dung là đúng byte đã gửi/nhận, còn header IP/TCP được dựng lại. Vì vậy không có handshake, truyền lại hay lưu lượng của thiết bị khác. Cần các thứ đó thì bắt bằng Wireshark song song.

Report gồm kết quả chung, cấu hình đã dùng (kênh, địa chỉ chẩn đoán, firmware), bảng các step và log của từng step. Mỗi dòng log có giờ, số giây từ lúc bắt đầu, nội dung gửi hoặc nhận và thời gian phản hồi. File tự chứa, gửi cho người khác mở được ngay; in ra PDF bằng trình duyệt.

- Giờ lấy trên PC: lúc giao request để gửi và lúc nhận xong response, không phải timestamp phần cứng.
- Các block 0x36 được gộp trong một dòng, bấm để mở. Transfer dài hơn khoảng 2200 block thì chỉ liệt kê khoảng 2000 block đầu và 200 block cuối, cùng mọi response bất thường ở giữa.
- CAPL: frame do event handler gửi (ví dụ cyclic timer) không ghi vào report, để không che luồng test. Frame nhận được ghi khi test chờ nó bằng `testWaitForMessage`.
- Dưới mỗi response có phần giải nghĩa: lý do bị từ chối (NRC), session và P2/P2*, VIN và các DID dạng chữ, mã lỗi (ví dụ `U0100-87`) kèm trạng thái. Trang Diagnostics và lệnh `kbench-cli uds` cũng hiện như vậy. Dữ liệu do nhà sản xuất tự định nghĩa thì giữ nguyên hex.
- Seed và key của SecurityAccess xuất hiện trong report như mọi request khác.
