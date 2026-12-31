<div align="center">

<img src="https://raw.githubusercontent.com/OnlyLej/rfid-attendance-portal/main/app/icon.svg" alt="RFID Attendance icon" width="120" />

# 📟 RFID Attendance: ESP32 Firmware

### Tap. Log. Even offline.

![Version](https://img.shields.io/badge/version-6.15-0ea5e9?style=for-the-badge)
![ESP32](https://img.shields.io/badge/ESP32-e7352c?style=for-the-badge&logo=espressif&logoColor=white)
![Arduino](https://img.shields.io/badge/Arduino-C%2B%2B-00979D?style=for-the-badge&logo=arduino&logoColor=white)
![Offline](https://img.shields.io/badge/offline-ready-22c55e?style=for-the-badge)
![Last commit](https://img.shields.io/github/last-commit/OnlyLej/rfid-attendance-esp?style=for-the-badge)

</div>

> [!CAUTION]
> Never commit your real API URL or device API key. Keep the placeholders, or enter the values in the setup page.

> [!NOTE]
> API requests verify the server's HTTPS certificate. The setup hotspot uses a random password for each device.

## ✨ Features

- MFRC522 card scanning with automatic IN/OUT toggle (first tap of a new day is IN)
- Offline queue on SD card, uploaded in batches when internet returns
- Cached student whitelist, refreshed every 6 hours
- DS3231 clock with NTP sync; scans are blocked if the time can't be trusted
- OLED and 16x2 LCD feedback, buzzer and LEDs
- Wi-Fi setup captive portal and test mode

## 🔧 Wiring

| Part | Pins (GPIO) |
|---|---|
| MFRC522 | MOSI 23, MISO 19, SCK 18, SS 5, RST 4 |
| SD card | MOSI 25, MISO 26, SCK 14, CS 27 |
| OLED (0x3C), LCD (0x27), DS3231 | SDA 21, SCL 22 |
| Buzzer | 12 |
| Green / Red LED | 2 / 15 |
| Button (to GND) | 13 |

> [!NOTE]
> GPIO 2, 12 and 15 are boot strapping pins. If the board won't boot or flash, check what's connected to them.

## 🚀 Flashing

1. Install the ESP32 board package in Arduino IDE.
2. Install **LiquidCrystal_I2C, Adafruit SSD1306, Adafruit GFX, MFRC522, RTClib, ArduinoJson, NTPClient**.
3. Insert a FAT32 SD card.
4. Open `rfid_attendance_v6_15.ino` and upload. Serial monitor: **115200**.

## 📶 First-Time Setup

1. Join **RFID Attendance Setup** (the password is shown on the device screen).
2. Open `192.168.4.1`.
3. Enter Wi-Fi, API URL and API key, then save. A blank URL or key keeps the saved one.

Works with the Cloudflare Worker API or an Apps Script `/exec` URL.

## 🔘 Button

| Action | Function |
|---|---|
| 1 press | Status |
| 2 presses | Pause / resume upload |
| 3 presses | Refresh whitelist |
| 4 presses | Test mode (no attendance recorded) |
| 5 presses | Force upload |
| Hold 3 s | Enter / cancel setup |

## ⚠️ Limits

> [!IMPORTANT]
> - The offline queue holds **5,000 records**. When full, **new scans are refused**.
> - Records upload in batches of 25.

## 🧩 The Ecosystem

[![Portal](https://img.shields.io/badge/repo-Web_Portal-000000?style=for-the-badge&logo=nextdotjs)](https://github.com/OnlyLej/rfid-attendance-portal)
[![API](https://img.shields.io/badge/repo-API-f38020?style=for-the-badge&logo=cloudflare&logoColor=white)](https://github.com/OnlyLej/ridap-api)
[![PCB](https://img.shields.io/badge/repo-PCB-16a34a?style=for-the-badge&logo=kicad&logoColor=white)](https://github.com/OnlyLej/rfid-attendance-pcb)
[![ESP32](https://img.shields.io/badge/you_are_here-ESP32-e7352c?style=for-the-badge&logo=espressif&logoColor=white)](https://github.com/OnlyLej/rfid-attendance-esp)
[![Bot](https://img.shields.io/badge/archived-Messenger_Bot-f38020?style=for-the-badge&logo=cloudflare&logoColor=white)](https://github.com/OnlyLej/rfid-attendance-cf-workers)
[![Script](https://img.shields.io/badge/archived-Apps_Script-4285F4?style=for-the-badge&logo=googleappsscript&logoColor=white)](https://github.com/OnlyLej/rfid-attendance-gs)
