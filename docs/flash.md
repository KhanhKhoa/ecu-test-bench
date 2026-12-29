# Flash (FBL / OTA)

Trang **Flash** hoặc `kbench-cli flash` chạy một file sequence `.flash`, dùng chung cho DoCAN và DoIP (chọn trong trang Setup hoặc `diag_transport`). File mẫu: `examples/flash/demo.flash`, chạy được ngay với ECU mô phỏng.

    kbench-cli flash-check app.flash --config ecu.bbcfg     kiểm tra file, không gửi gì
    kbench-cli flash app.flash --config ecu.bbcfg           chạy; mã trả về 0 đạt, 1 không đạt, 2 lỗi file/cấu hình

Thử qua DoIP: chạy `kbench-cli doip-ecu` ở một cửa sổ, rồi mở `examples/demo_doip.bbcfg`.

Nguyên tắc chạy:

- Toàn bộ file sequence và firmware (cú pháp, checksum, vùng nhớ chồng nhau) được kiểm tra trước khi gửi byte đầu tiên.
- Service sau chỉ được gửi khi service trước đã có positive response. NRC, timeout, sai sub-function, sai block counter hoặc khác nội dung mong đợi sau `->` đều dừng sequence ngay.
- NRC 0x78 (response pending) được chờ tiếp theo `p2ext`, tối đa `total`.

## Lệnh trong file sequence

Mỗi dòng một lệnh, `#` là chú thích, đường dẫn tính từ thư mục chứa file sequence.

| Lệnh | Ý nghĩa |
|---|---|
| `file <tên> <đường dẫn>` | Khai báo firmware: `.hex`, `.s19/.s28/.s37/.srec/.mot`, `.bin`. Tùy chọn: `address=0x..` (bắt buộc với `.bin`), `align=8`, `gap=256` (nối các vùng cách nhau tối đa 256 byte), `fill=FF` |
| `timeout p2=1000 p2ext=5000 total=60000` | Timeout mặc định (ms) cho các lệnh phía sau. `total=0`: không giới hạn. CAN có thêm `nbs=`, `ncr=` của ISO-TP, áp dụng cho cả sequence |
| `step <tên>` | Tên nhóm, hiện trong log |
| `send <hex> [-> <response>]` | Gửi request. Sau `->` là phần đầu response phải khớp, `??` là byte bất kỳ |
| `functional <hex> [-> <response>]` | Như `send`, gửi tới địa chỉ functional. Chỉ nhận một response đầu tiên |
| `security <level> [key=dll]` | Seed & key. `key=dll` dùng DLL trong Setup (`variant=` nếu cần), `key=not` đảo bit, `key=xor:<hex>` |
| `download <tên>` | 34, các block 36, rồi 37 cho từng vùng nhớ. Tùy chọn: `format=00`, `addr=4`, `size=4` (số byte), `block=n` (giới hạn block), `exit=<hex>` (dữ liệu kèm 37) |
| `each <tên>` ... `end` | Lặp cho từng vùng nhớ liên tục của file; bên trong dùng `download` không cần tên |
| `testerpresent on [period=2000]` / `off` | Gửi 3E 80 theo chu kỳ |
| `wait <ms>` | Chờ |
| `reconnect <ms>` | Sau reset: mở lại kết nối và chờ ECU trả lời 3E 00, tối đa số ms này |

Tùy chọn riêng cho từng lệnh gửi: `p2=`, `p2ext=`, `total=`, `delay=` (chờ trước khi gửi), `retry=n` (chỉ lặp khi timeout hoặc NRC 0x21, mặc định 0), `allow=31` (NRC được chấp nhận).

Giá trị tự điền: `{addr}`, `{end}` (địa chỉ byte cuối), `{size}`, `{crc32}`, `{crc16}` của vùng hiện tại trong `each`; `{size:app}` cho cả file. Mặc định 4 byte big-endian, `{addr.3}` cho 3 byte. CRC-32 là IEEE 802.3, CRC-16 là CCITT-FALSE. ECU dùng thuật toán khác thì ghi giá trị trực tiếp bằng hex.

Kích thước block là giá trị nhỏ nhất giữa `maxNumberOfBlockLength` của ECU, `block=` và giới hạn tầng dưới (4095 byte trên CAN, 65536 trên DoIP).

Chưa hỗ trợ: service 0x38 (RequestFileTransfer), 0x29 (Authentication có chứng chỉ), nén/mã hóa dữ liệu và ký số trong tool. File đã nén hoặc mã hóa sẵn gửi được dưới dạng `.bin` với `format=` tương ứng, nhưng 0x34 luôn khai báo kích thước của chính file đó.

## Test bootloader (FBL)

Viết test case trong file CAPL (`.can`). File mẫu `examples/testcases/fbl_test.can` có 11 case, chạy được ngay với ECU mô phỏng:

    kbench-cli run examples/testcases/fbl_test.can --config examples/demo.bbcfg

Trên giao diện: chọn file ở trang **CAPL**, bỏ chọn case không cần rồi bấm **Run**. Mọi case nằm trong một report.

```c
testcase FBL_06_WrongBlockCounter()
{
  testCaseTitle("FBL-06", "Wrong block sequence counter is rejected");
  expectFlash("../flash/demo.flash", "counter block=3 download=2", 0x36, 0x73);
}
```

`expectFlash(file, lỗi, service, kết quả)` chạy sequence với một lỗi, và chỉ đạt khi đúng service đó thất bại với đúng kết quả đó. `expectNrc(data, len, nrc, tên)` gửi một request và chỉ đạt khi nhận đúng NRC. Cả hai nằm trong `examples/testcases/helpers.cin`.

Các lỗi có thể gây ra:

| Lỗi | Ý nghĩa |
|---|---|
| `""` | Không gây lỗi |
| `counter block=3 download=2` | Block thứ 3 của lần download thứ 2 gửi với block counter tăng thêm 1 |
| `skip block=3` | Bỏ hẳn block 3, block sau giữ số của nó |
| `data block=3` | Đảo byte dữ liệu đầu tiên của block 3 |
| `stop block=3` | Ngừng gửi sau block 3 |
| `crc nth=2` | `{crc32}` / `{crc16}` thứ 2 trong sequence có giá trị sai |
| `key` | Key của SecurityAccess sai |
| `omit 31 01 FF 00` | Bỏ mọi request bắt đầu bằng các byte này. `omit 27` bỏ SecurityAccess; `omit 34`, `omit 36`, `omit 37` bỏ phần đó của download |

`block`, `download`, `nth` đếm từ 1, mặc định là 1. Mỗi vùng nhớ là một lần download.

Hàm gốc là `flashRun(file)` hoặc `flashRun(file, lỗi)`, và `flashFailedService()` cho biết service thất bại (0 là không có). `flashRun` trả về:

| Giá trị | Ý nghĩa |
|---|---|
| 0 | Chạy hết sequence |
| > 0 | NRC của ECU |
| -1 | Không có response |
| -2 | Positive response nhưng sai nội dung, ví dụ kết quả check CRC |
| -3 | Dừng theo `stop` |
| -4 | Lỗi khác, ví dụ mất kết nối, hoặc lỗi cần gây ra chưa hề được gửi (sequence hỏng trước đó, hoặc không có block này) |

Lưu ý:

- Đường dẫn tính từ thư mục chứa file `.can` chính.
- Timer và `on message` của script vẫn chạy trong lúc flash. Kết nối chẩn đoán và tester present của script bị đóng trước khi flash; request sau đó tự mở lại kết nối.
- NRC và thứ tự kiểm tra tùy đặc tả từng ECU, nên sửa giá trị mong đợi theo đặc tả của bạn.
- **Các lỗi như `stop`, `data`, `omit` có thể để ECU không còn application hợp lệ.** Chỉ chạy trên ECU mà bạn có cách khôi phục, và để một case flash hoàn chỉnh ở cuối.
