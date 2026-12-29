# CAPL

Script được biên dịch ra bytecode rồi chạy. Mã nguồn CAPL (`.can`, `.cin`) dùng trực tiếp; file `.cbf` thì không.

Hỗ trợ:

- `includes`, `variables`, hàm, `testcase`, `testfunction`, `MainTest`, struct, enum, mảng nhiều chiều, tham chiếu. Biến cục bộ là static như CAPL.
- Sự kiện: `on start / preStart / preStop / stopMeasurement / message / timer / key / errorFrame / signal / sysvar / diagResponse`.
- Message: selector (`byte()`, `word()`, `dlc`, `id`, `can`, `FDF`, `BRS`...), signal theo DBC (`msg.Sig`, `msg.Sig.phys`, `$Sig`).
- `flashRun("app.flash")`: chạy cả quy trình flash trong test case, có thể gây lỗi có chủ đích. Xem [Test bootloader](flash.md#test-bootloader-fbl).
- Khoảng 90 hàm: `write`, `output`, `setTimer`, chuỗi, toán, `testStep*`, `testWaitFor*`, `diag*`, `udp*`. Danh sách đầy đủ ở `src/capl/builtins.cpp`.

Khác với CANoe:

- Không có MainTest thì mọi test case chạy theo thứ tự trong file.
- Gán `$Signal = x` gửi message chứa signal đó ngay (không có Interaction Layer).
- Biến hệ thống `@NS::Var` tự tạo khi dùng, kiểu số thực, chỉ tồn tại trong script.
- Dịch vụ chẩn đoán không đọc từ CDD/ODX. Khai báo trong file `.diag`: `ECU.VIN_Read = 22 F1 90`. Đọc/ghi dữ liệu bằng `diagGetPrimitiveByte`, `diagSetPrimitiveByte`, `diagResize`; `diagGetParameter` không có.
- Chưa hỗ trợ: CAPL DLL và node layer, mảng kết hợp, nạp chồng hàm, `on busOff`, `on envVar`, LIN/FlexRay, SOME/IP, panel. Compiler báo lỗi hoặc cảnh báo kèm số dòng khi gặp.
