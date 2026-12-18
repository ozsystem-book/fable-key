# FABLE KEY

[한국어](README.md) · English

**OZSYSTEM IoT Guide Series, Book 1 — Unlock the Entry Door as You Approach**

FABLE KEY uses an ESP32-S3 to recognize a paired iPhone or Apple Watch nearby and sends a relay pulse to the door-release input. It uses the registered identity resolving key (IRK) to recognize rotating Bluetooth LE addresses and learns a signal-strength threshold at the installation site.

## Companion guide and source code

The companion guide, *Build a Proximity Door Lock with ESP32* (DIY Smart Home with ESP32, Book 1), is published as an e-book on December 24, 2026. [Pre-order it on Apple Books](https://books.apple.com/us/book/id6848896706); Amazon Kindle and Google Play Books editions are coming soon. It covers Bluetooth address resolution, RSSI learning, relay control and installation. See **Appendix F** for Apple Watch pairing.

| Guide topic | Where to look in the firmware |
| --- | --- |
| iPhone and Apple Watch pairing | [ble_server.cpp](FABLE_DoorProximity/ble_server.cpp) |
| Bluetooth address resolution and RSSI learning | [ble_scanner.cpp](FABLE_DoorProximity/ble_scanner.cpp), [device_registry.cpp](FABLE_DoorProximity/device_registry.cpp) |
| Relay output and installation settings | [door_ctrl.cpp](FABLE_DoorProximity/door_ctrl.cpp), [config.h](FABLE_DoorProximity/config.h) |
| Setup portal and diagnostics | [wifi_portal.cpp](FABLE_DoorProximity/wifi_portal.cpp), [serial_cli.cpp](FABLE_DoorProximity/serial_cli.cpp) |

## Getting started

1. Open [FABLE_DoorProximity.ino](FABLE_DoorProximity/FABLE_DoorProximity.ino) in Arduino IDE.
2. Select your ESP32-S3 board and install NimBLE-Arduino 2.5.0. A NeoPixel indicator also requires Adafruit NeoPixel.
3. Check the pin assignments in the configuration file, then test pairing and proximity learning at the installation site.

## License

The firmware is licensed under [CC BY-NC 4.0](https://creativecommons.org/licenses/by-nc/4.0/).
