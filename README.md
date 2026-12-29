# K-Bench

Công cụ test ECU qua CAN / CAN FD / Ethernet trên Windows, viết bằng C++20. Chạy được với thiết bị Vector (VN16xx, VN56xx...) mà không cần license CANoe, chỉ cần driver của thiết bị.

| Trang | Chức năng |
|---|---|
| Setup | Chọn kênh, bitrate, cấu hình chẩn đoán, DBC và các file khác |
| Trace | Theo dõi CAN/CAN FD, lọc, giải mã signal, lưu ASC |
| Transmit | Gửi frame một lần hoặc theo chu kỳ, sửa signal theo DBC |
| Diagnostics | Gửi UDS qua CAN (ISO-TP) hoặc DoIP, danh sách service từ file `.diag`, tester present, seed & key DLL |
| Flash | Chạy download sequence (HEX/S19/BIN) qua DoCAN hoặc DoIP |
| CAPL | Biên dịch và chạy file `.can`, chọn test case, xuất báo cáo HTML / JUnit |
| Ethernet | Gửi/nhận UDP, TCP; xem lưu lượng DoIP |

## Dùng nhanh giao diện

- Bấm **Start** (F9) để kết nối. Gửi frame, gửi UDS, chạy CAPL hoặc flash khi chưa kết nối thì tool tự Start.
- Kéo thả file `.bbcfg`, `.dbc`, `.can`, `.diag`, `.flash`, `.dll` vào cửa sổ để nạp.
- Nút tên cấu hình ở góc trên: New, Open (Ctrl+O), Save (Ctrl+S), các file gần đây, mở demo. Dấu `*` là có thay đổi chưa lưu. Lần mở sau tool nạp lại cấu hình dùng gần nhất.
- Thiết lập ít dùng nằm trong **Advanced** và nút `...` của từng kênh (Listen only, sample point).
- Bấm vào dòng thông báo ở góc dưới bên phải để xem toàn bộ thông báo.
- Theme sáng/tối theo Windows, đổi ở góc dưới bên trái. Theme và danh sách file gần đây lưu trong `%APPDATA%\K-Bench\settings.ini`.

## Build

Cần Visual Studio có workload "Desktop development with C++".

    build.bat          build
    build.bat test     build và chạy toàn bộ test

Repo có sẵn bản đã build của hai file exe trong `build`, dùng được ngay mà không cần Visual Studio.

Kết quả: `build\KBench.exe` (GUI) và `build\kbench-cli.exe`. Hai file không cần cài thêm runtime; khi chép sang máy khác, chép kèm thư mục `dll`.

## Chạy thử không cần phần cứng

    build\KBench.exe examples\demo.bbcfg

Mở trang CAPL, bấm Run. Kênh "Simulated ECU" có sẵn một ECU ảo trả lời UDS tại 0x7E0/0x7E8.

## Dùng với thiết bị Vector

1. Cài Vector Driver Setup cho thiết bị (tải từ trang của Vector).
2. Cài XL Driver Library của Vector (miễn phí, không kèm trong repo này vì là phần mềm của Vector); bộ cài đặt `vxlapi64.dll` vào System32. Tool tìm DLL lần lượt trong System32, thư mục chứa exe, rồi thư mục `dll` cạnh exe hoặc trên nó một cấp. Chỉ có DLL mà chưa cài driver thì danh sách kênh sẽ trống.
3. Cắm thiết bị, mở K-Bench, trang Setup, bấm nút tìm lại phần cứng (mũi tên xoay), chọn kênh và bitrate, bấm **Start**.

Kiểm tra nhanh bằng dòng lệnh: `kbench-cli channels`.
Nên thử lần đầu với **Listen only** để chắc chắn đúng bitrate trước khi gửi lên bus thật.

## Dòng lệnh (CI)

    kbench-cli run test.can --config ecu.bbcfg --report out.html --junit out.xml --asc trace.asc
    kbench-cli uds "10 03" "22 F1 90" --config ecu.bbcfg
    kbench-cli send 0x123 "11 22 33"
    kbench-cli monitor 5000

Mã trả về: 0 đạt, 1 có test không đạt, 2 lỗi. GUI cũng nhận tham số: `KBench.exe ecu.bbcfg --tab CAPL --run`.

## Flash (FBL / OTA)

Trang **Flash** hoặc `kbench-cli flash` chạy một file sequence `.flash`, dùng chung cho DoCAN và DoIP (chọn trong trang Setup hoặc `diag_transport`). File mẫu: `examples/flash/demo.flash`, chạy được ngay với ECU mô phỏng.

    kbench-cli flash-check app.flash --config ecu.bbcfg     kiểm tra file, không gửi gì
    kbench-cli flash app.flash --config ecu.bbcfg           chạy; mã trả về 0 đạt, 1 không đạt, 2 lỗi file/cấu hình

Thử qua DoIP: chạy `kbench-cli doip-ecu` ở một cửa sổ, rồi mở `examples/demo_doip.bbcfg`.

Nguyên tắc chạy:

- Toàn bộ file sequence và firmware (cú pháp, checksum, vùng nhớ chồng nhau) được kiểm tra trước khi gửi byte đầu tiên.
- Service sau chỉ được gửi khi service trước đã có positive response. NRC, timeout, sai sub-function, sai block counter hoặc khác nội dung mong đợi sau `->` đều dừng sequence ngay.
- NRC 0x78 (response pending) được chờ tiếp theo `p2ext`, tối đa `total`.

### Lệnh trong file sequence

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

## Report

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
- Seed và key của SecurityAccess xuất hiện trong report như mọi request khác.

## CAPL

Script được biên dịch ra bytecode rồi chạy. Mã nguồn CAPL (`.can`, `.cin`) dùng trực tiếp; file `.cbf` thì không.

Hỗ trợ:

- `includes`, `variables`, hàm, `testcase`, `testfunction`, `MainTest`, struct, enum, mảng nhiều chiều, tham chiếu. Biến cục bộ là static như CAPL.
- Sự kiện: `on start / preStart / preStop / stopMeasurement / message / timer / key / errorFrame / signal / sysvar / diagResponse`.
- Message: selector (`byte()`, `word()`, `dlc`, `id`, `can`, `FDF`, `BRS`...), signal theo DBC (`msg.Sig`, `msg.Sig.phys`, `$Sig`).
- Khoảng 90 hàm: `write`, `output`, `setTimer`, chuỗi, toán, `testStep*`, `testWaitFor*`, `diag*`, `udp*`. Danh sách đầy đủ ở `src/capl/builtins.cpp`.

Khác với CANoe:

- Không có MainTest thì mọi test case chạy theo thứ tự trong file.
- Gán `$Signal = x` gửi message chứa signal đó ngay (không có Interaction Layer).
- Biến hệ thống `@NS::Var` tự tạo khi dùng, kiểu số thực, chỉ tồn tại trong script.
- Dịch vụ chẩn đoán không đọc từ CDD/ODX. Khai báo trong file `.diag`: `ECU.VIN_Read = 22 F1 90`. Đọc/ghi dữ liệu bằng `diagGetPrimitiveByte`, `diagSetPrimitiveByte`, `diagResize`; `diagGetParameter` không có.
- Chưa hỗ trợ: CAPL DLL và node layer, mảng kết hợp, nạp chồng hàm, `on busOff`, `on envVar`, LIN/FlexRay, SOME/IP, panel. Compiler báo lỗi hoặc cảnh báo kèm số dòng khi gặp.

## Giới hạn Ethernet

Ethernet đi qua card mạng của Windows, nên DoIP/UDP/TCP dùng được với mọi adapter có địa chỉ IP. Trang Ethernet chỉ hiện lưu lượng của chính công cụ. Chưa có gửi/bắt frame Ethernet thô qua API Ethernet của VN56xx.

## Cấu trúc

    src/core    kênh CAN, driver Vector (xl_*), ISO-TP, UDS, DoIP, flash, DBC, ECU mô phỏng
    src/capl    compiler, VM, runtime, thư viện hàm
    src/gui     giao diện (Dear ImGui, giấy phép MIT, trong third_party)
    src/cli     dòng lệnh
    tests       test tự động, gồm một DLL giả lập vxlapi64

Nếu có `dll\XL Driver Library ...`, lúc build `tests/abi_check.cpp` tự so khai báo trong `src/core/xl_abi.h` với `vxlapi.h` chính thức.
