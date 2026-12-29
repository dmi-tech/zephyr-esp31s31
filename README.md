# Robot DMIS31 · ESP32-S31

Firmware Zephyr cho lõi RISC-V `dmis31/esp32s31/hpcore`. Thư mục [firmware/](firmware/) chứa mã ứng dụng, cấu hình bo, bản vá, công cụ dựng và kiểm thử. [Manifest west](firmware/west.yml) đặt dự án tại `firmware/` và tải các phụ thuộc vào thư mục gốc của bản clone.

## Dựng bản kiểm tra bo trên Linux x86-64

Chuẩn bị Python 3.12.3, trình biên dịch C, `libopus.so.0` và Zephyr SDK 1.0.1 có GNU RISC-V theo [hướng dẫn dựng](firmware/README.md). Sau khi clone, đặt SDK ở `zephyr-esp31s31/tools/zephyr-sdk-1.0.1/`. Chạy các lệnh sau từ thư mục gốc của bản clone mới.

```bash
cd firmware
bash scripts/bootstrap_workspace.sh
source ../.venv/bin/activate
bash scripts/build_target.sh --check-firmwares
bash scripts/build_target.sh --list-firmwares
bash scripts/build_target.sh --firmware dmis31-board-check
```

Dùng `bash scripts/bootstrap_workspace.sh --wifi` nếu cần các tệp radio cho Wi-Fi. Xem [phiên bản công cụ](firmware/toolchain.lock) và [chuỗi bản vá Zephyr](firmware/patches/zephyr/README.md) trước khi cập nhật workspace đang dùng.

## Mã nguồn và cấu hình

| Nội dung | Tài liệu và mã nguồn |
| --- | --- |
| Cấu hình bo và chân GPIO | [Devicetree và Kconfig](firmware/apps/device_runtime/boards/dmi/dmis31/) · [Kiểm tra driver](firmware/docs/DMIS31.md#driver-checks) |
| Cấu hình ứng dụng | [Danh mục firmware](firmware/config/firmware-catalog.json) · [Công cụ dựng](firmware/scripts/build/README.md) |
| Màn hình, loa và học ngoại tuyến | [Bản trình diễn](firmware/docs/DMIS31.md#offline-demo) · [Bố cục LCD](firmware/apps/device_runtime/assets/lcd/layout.json) |
| Hội thoại và Ethernet | [Thu và phát luân phiên](firmware/docs/DMIS31.md#robot-turns) · [Cấu hình kết nối](firmware/docs/DMIS31.md#turns-internet) |
| Cập nhật và khôi phục | [Quy trình OTA có chữ ký](firmware/docs/DMIS31.md#automatic-ota) · [Mã tích hợp](firmware/apps/ota/integration/) |
| Nguồn gốc | [Bản đồ mã nguồn](firmware/docs/dmis31-import.json) · [Giấy phép của bản port](firmware/docs/DMIS31-LICENSE) · [Thư viện bên thứ ba](firmware/apps/device_runtime/third_party/) |

## Kiểm thử trên máy tính

Từ `firmware/` sau khi kích hoạt môi trường Python và áp dụng các bản vá, chạy hai bộ kiểm thử riêng.

```bash
python -B -m unittest discover -s tests
python -B -m unittest discover -s tests/host
```

Một số ca cần bản dựng tương ứng. Ở phiên bản nguồn `075bb6a`, [kiểm thử vòng đời WebSocket](firmware/tests/host/test_websocket_owned_client_patch.py) từ chối mọi lần dùng `ZSOCK_MSG_DONTWAIT` trong [voice_link.c](firmware/apps/device_runtime/src/network/voice_link.c). Đường gửi Opus theo lô dùng cờ này và có [kiểm thử thời hạn ghi riêng](firmware/tests/test_voice_batch.py).

Các lệnh trên chỉ dựng và kiểm thử trên máy tính. Giữ hồ sơ ghép thiết bị, khóa ký và dữ liệu riêng ngoài kho. Trước khi nạp phần cứng, đối chiếu cấu hình chân và [sơ đồ phân vùng](firmware/docs/DMIS31.md#locked-update-path). Ảnh thử khởi động trực tiếp và MCUboot cùng dùng địa chỉ `0x2000`.
