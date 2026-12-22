<div align="center">

# AIO Transmitter (AIO-TX) REV 2.0

**An open-source, multi-protocol wireless control platform built around the ESP32-C6**

[![License: GPLv3](https://img.shields.io/badge/License-GPLv3-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/MCU-ESP32--C6-00e5ff)](https://www.espressif.com/en/products/socs/esp32-c6)
[![Status](https://img.shields.io/badge/REV%202.0-in%20development-7c4dff)]()

[Website](https://aio-transmitter.vercel.app) · [Full Documentation](AIO-Transmitter-Documentation.md) · [StrawberryOS Ecosystem](https://github.com/periashutosh-prog/StrawberryOS) · [Smart_Connect Library](https://github.com/periashutosh-prog/Smart-Connect)

</div>

---

## What is AIO-TX?

AIO Transmitter is a universal wireless control interface — not a remote built for one job, but a platform that adapts to whatever you're building: an RC vehicle, a robot, a TV remote, or a custom ESP-based project of your own.

It's built on a bare **ESP32-C6** module on a custom PCB, with **WiFi 6, Bluetooth Low Energy, and ESP-NOW**, 17 buttons, and a 0.96" OLED interface, so it works entirely on its own without a laptop or companion app.

---

## ✅ Features

### Transmitter modes

| Mode | What it does |
|---|---|
| **ESP-NOW** | Direct, low-latency control of a nearby receiver, no authentication |
| **Smart Connect** | The same link, paired with a 4-digit PIN shown on the receiver |
| **WiFi UDP** | Sends the control state over your WiFi network |
| **BLE** | A Bluetooth HID remote for TVs and other hosts (built on NimBLE) |

In BLE mode the controls are:

| Control | Action |
|---|---|
| Left D-pad | Up / Down / Left / Right / OK |
| Left analog pair | Volume up / down |
| SYS Left / SYS Right | Back / Home |
| Right D-pad | Mouse cursor, centre to click |
| Right analog pair | Scroll |

Going back to the menu stops sending commands but keeps the Bluetooth link alive.

### Built-in apps

Stopwatch, Timer, WiFi, Calculator, AI Chatbot (Groq), Discord direct messages with notifications, Dino Game, Security (PIN lock) and Battery.

### Power and battery

- Battery level on a 4-segment icon or as a percentage, with a charging indicator and a USB plug-in animation
- **Balanced** mode deep-sleeps after 2 minutes of inactivity and wakes every 10 minutes to check Discord; **Power** mode never sleeps
- Adjustable display sleep time (5 to 60 seconds)
- Hold the power button for 3 seconds to shut down (deep sleep)

---

## 🔧 Hardware

| Part | REV 2.0 |
|---|---|
| **MCU** | ESP32-C6-MINI-1U module on a custom PCB |
| **Display** | 0.96" SSD1306 OLED, 128×64, I2C |
| **Inputs** | 17 tactile buttons: 16 through an MCP23017, plus the power button |
| **Power** | IP5306-I2C (charging and 5V boost), 3.3V LDO |
| **USB** | USB-C, native USB on the ESP32-C6 |
| **Antenna** | External, via IPEX-to-SMA |
| **Sound** | Passive buzzer |

### Pin map used by the firmware

| GPIO | Function |
|---|---|
| IO1 | Power button (wakes from deep sleep) |
| IO2 | Battery voltage, 10k / 10k divider |
| IO4 / IO5 | I2C SDA / SCL |
| IO6 | USB (VBUS) voltage, 10k / 10k divider |
| IO17 / IO19 | MCP23017 INTA / INTB |
| IO23 | Buzzer |

> ⚠️ The schematic image in `Hardware Design Files/` is an earlier REV 2.0 draft and does **not** match this pin map. Updated design files are not published yet, so don't order boards from this repository.

---

## 🚀 Flashing the firmware

The firmware is in [`AIO-Transmitter-REV_2.0/`](AIO-Transmitter-REV_2.0/).

1. Install the **esp32** board package by Espressif (built with 3.3.5).
2. Install these libraries: Adafruit GFX, Adafruit SSD1306, Adafruit MCP23017, ArduinoJson, WebSockets (Markus Sattler) and NimBLE-Arduino.
3. In the sketch folder, copy `ai_config.example.h` to `ai_config.h` and `discord_config.example.h` to `discord_config.h`, then fill in your Groq API key and Discord bot token. Both files must exist to compile, and both are gitignored.
4. Compile and upload, replacing `COM9` with your port:

```bash
arduino-cli compile --upload -p COM9 --fqbn esp32:esp32:esp32c6:CDCOnBoot=cdc --build-property upload.maximum_size=3145728 --build-property build.maximum_size=3145728 AIO-Transmitter-REV_2.0
```

---

## 🚗 Receiver Ecosystem

The [`Smart_Connect`](https://github.com/periashutosh-prog/Smart-Connect) library is the receiver-side counterpart, available for both **ESP32** and **ESP8266**. It handles advertising, handshake, PIN authentication, and telemetry replies, so a receiver project only needs to implement its own control logic.

---

## 🌱 Part of the StrawberryOS Ecosystem

AIO-TX is built on shared firmware architecture and design language from [**StrawberryOS**](https://github.com/periashutosh-prog/StrawberryOS), an open ecosystem of modular embedded devices — including an earlier project, **StrawberryWatch** (originally QuantumWatch), on [OSHWLab](https://oshwlab.com/periashutosh/quantumwatch).

---

## 📄 License

AIO-TX firmware and hardware are licensed under **GNU GPLv3**. Personal, educational, and non-commercial use only — see [LICENSE](LICENSE) for details.

This project is provided as-is for educational and experimental purposes: not certified for production/commercial use, no warranties, and users assume all risk associated with building and operating the device. Always follow local electrical and RF/radio regulations in your region.

---

## 📬 Links

- **Website:** [aio-transmitter.vercel.app](https://aio-transmitter.vercel.app)
- **Full Documentation:** [AIO-Transmitter-Documentation.md](AIO-Transmitter-Documentation.md)
- **Issues / Contributing:** [github.com/periashutosh-prog/AIO-Transmitter/issues](https://github.com/periashutosh-prog/AIO-Transmitter/issues)
- **Smart_Connect (receiver library):** [github.com/periashutosh-prog/Smart-Connect](https://github.com/periashutosh-prog/Smart-Connect)
- **StrawberryOS:** [github.com/periashutosh-prog/StrawberryOS](https://github.com/periashutosh-prog/StrawberryOS)
