# FABLE KEY

한국어 · [English](README.en.md)

**오즈시스템 IoT 시리즈 1 · 다가서면 열리는 현관**

등록한 iPhone이나 Apple Watch가 현관에 가까워지면, ESP32-S3가 Bluetooth LE 신호를 확인하고 도어락의 열림 입력에 릴레이 펄스를 보냅니다. 바뀌는 BLE 주소는 등록된 IRK로 확인하고, 근접 판정에 쓸 신호 세기 기준은 설치 위치에서 학습합니다.

**In English:** ESP32-S3 firmware that recognizes a paired iPhone or Apple Watch over Bluetooth LE and uses a learned signal-strength threshold to trigger a door-release relay.

## 해설서와 소스

[공식 해설서 PDF](https://oz-sys.co.kr/books/FABLE_KEY_%ED%95%B4%EC%84%A4%EC%84%9C.pdf)는 BLE 주소 해석, RSSI 학습, 릴레이와 현관 설치 순서를 설명합니다. Apple Watch 페어링은 **부록 F**에서 다룹니다.

| 해설서의 주제 | 관련 소스 |
| --- | --- |
| iPhone·Apple Watch 페어링 | [ble_server.cpp](FABLE_DoorProximity/ble_server.cpp) |
| BLE 주소 확인과 RSSI 학습 | [ble_scanner.cpp](FABLE_DoorProximity/ble_scanner.cpp), [device_registry.cpp](FABLE_DoorProximity/device_registry.cpp) |
| 릴레이 출력과 설치 설정 | [door_ctrl.cpp](FABLE_DoorProximity/door_ctrl.cpp), [config.h](FABLE_DoorProximity/config.h) |
| 설정 화면과 진단 | [wifi_portal.cpp](FABLE_DoorProximity/wifi_portal.cpp), [serial_cli.cpp](FABLE_DoorProximity/serial_cli.cpp) |

Arduino IDE에서 [FABLE_DoorProximity.ino](FABLE_DoorProximity/FABLE_DoorProximity.ino)를 열고 ESP32-S3 보드와 NimBLE-Arduino 2.5.0을 준비하세요. NeoPixel 표시를 사용하는 구성은 Adafruit NeoPixel도 필요합니다.

펌웨어 라이선스는 [CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/)입니다.
