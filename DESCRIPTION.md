# AIO-Transmitter Documentation

## 📋 Table of Contents

- [What Exactly is AIO-Transmitter?](#what-exactly-is-aio-transmitter)
- [Introduction to the Idea](#introduction-to-the-idea)
- [Product Functions, Application Scenarios & Design Details](#-product-functions-application-scenarios--design-details)
- [System Architecture](#-system-architecture)
- [How AIO-Transmitter Actually Works](#-how-aio-transmitter-actually-works)
- [Technical Specifications](#-technical-specifications)
- [Getting Started](#-getting-started)
- [Firmware & Software](#-firmware--software)
- [Comparison with Other Systems](#-comparison-with-other-systems)
- [License & Disclaimer](#-license--disclaimer)
- [Documentation, Contributing, Contact & Acknowledgments](#-documentation-contributing-contact--acknowledgments)

---

## What Exactly is AIO-Transmitter?

AIO Transmitter, also known as AIO-TX, is a wireless transmitter platform. AIO stands for **All In One**, which describes the core philosophy of the project: although it functions as a transmitter, it is capable of far more than a typical single-protocol transmitter. This documentation covers **REV 2.0**, which is in development.

AIO-TX is powered by the **ESP32-C6**, a chip well known for its strength in wireless communication. It supports:

- **WiFi** (WiFi 6) — for internet connectivity, security, and high reliability
- **Bluetooth Low Energy (BLE)** — for connecting directly to TVs and other smart devices
- **ESP-NOW** — for ultra-low-latency, peer-to-peer communication
- **Controller Area Network (CAN)** — a wired, industrial-grade protocol (planned for REV 3.0)

The platform is intentionally designed with two types of users in mind. Senior developers and experienced makers have the freedom to tailor the firmware and hardware to their exact needs, since both are open source. At the same time, beginners can start using AIO-TX almost immediately thanks to preset modes for each protocol.

### ✅ Key Features

- ✅ Four transmitter modes: ESP-NOW, Smart Connect (PIN-authenticated), WiFi UDP and BLE
- ✅ 17-button input (dual D-pad, dual analog, system controls)
- ✅ Onboard 0.96" OLED display with tile-based UI, no companion app or laptop required
- ✅ Built-in apps: Stopwatch, Timer, WiFi, Calculator, AI Chatbot, Discord, Dino Game, Security, Battery
- ✅ Rechargeable Li-ion battery with USB-C charging
- ✅ Companion `Smart_Connect` receiver library (ESP32 + ESP8266) for building your own receivers
- ✅ No vendor lock-in

---

## Introduction to the Idea

The idea behind AIO-TX came from wanting something more than just another remote controller. Most transmitters are built to do one job and do it well, but they stop there. AIO-TX was designed to break out of that single-function mold and become a modular system that adapts to whatever you're building, whether that's controlling a robot, running an RC setup, acting as a wireless remote, or reading data from sensors.

What really sets the project apart is how it brings ESP-NOW, BLE, and WiFi together on one board. That combination means AIO-TX isn't limited to just talking to one device, it can handle direct one-to-one control just as easily as communication over a network.

The onboard OLED display plays a big part in making this practical day-to-day, since it lets you configure settings and switch modes in real time without needing a laptop or any external software running alongside it.

If you want to dig deeper into StrawberryOS, you can check it out here:
- [StrawberryOS GitHub Repository](https://github.com/periashutosh-prog/StrawberryOS)
- [StrawberryWatch on OSHWLab](https://oshwlab.com/periashutosh/quantumwatch)

And for everything related to the current project, the official page is here:
[AIO-Transmitter Website](https://aio-transmitter.vercel.app)

---

## 🎯 Product Functions, Application Scenarios & Design Details

### Product Functions

- **Multi-protocol wireless transmission** — ESP-NOW for ultra-low-latency peer-to-peer control, BLE HID for TVs and other hosts, and WiFi UDP over your network.
- **Dual-mode receiver pairing** — an open ESP-NOW mode for fast, trusted-environment connections, and a PIN-authenticated Smart Connect mode for secured sessions.
- **Full physical control surface** — 17 tactile buttons total: 2 D-pads, 2 simulated analog channels (as up/down button pairs), and 3 system controls.
- **Standalone onboard UI** — a tile-based OLED interface for navigating modes, entering WiFi credentials, running built-in apps, and adjusting settings.
- **Live link-quality telemetry** — round-trip ping time and packet-loss percentage are tracked and displayed in real time during an active session, alongside whatever telemetry the receiver reports back.
- **Command-silence watchdog** — both transmitter and receiver monitor for a stalled link and safely tear down the session if communication stops.
- **Power management** — adjustable display sleep, a Balanced mode that deep-sleeps when idle and wakes periodically to check Discord, and a long-press shutdown.
- **Battery monitoring** — voltage and percentage display, charging indicator and USB plug-in animation.

### Application Scenarios

- **RC vehicles and drones** — ESP-NOW mode delivers near-instant control input where every millisecond of latency matters.
- **Robotics projects** — dual D-pad and analog channel input for driving or arm control, with live telemetry shown directly on the transmitter's own OLED.
- **TV and media control** — BLE mode turns AIO-TX into a remote with a mouse cursor, with no receiver hardware needed.
- **Distributed IoT/sensor setups** — WiFi connectivity and ESP-NOW let a single transmitter talk to multiple nodes.
- **Security-conscious deployments** — Smart Connect's PIN-authenticated pairing is the right choice anywhere an open, unauthenticated ESP-NOW broadcast would be a liability.
- **Education and maker projects** — preset modes mean beginners can get moving without wireless-protocol expertise, while the open firmware gives experienced developers a base to fork and customize.

### Design Details

- **Shared single I2C bus** — the SSD1306 OLED (`0x3C`), MCP23017 expander (`0x20`) and IP5306 power IC (`0x75`) sit on the same bus. 16 of the 17 buttons are read via I2C, so the firmware debounces them and does edge-detection in software.
- **Power button on native GPIO, deliberately** — the power button is wired to IO1, a low-power GPIO, so it can wake the chip from deep sleep.
- **Channel pinning before any handshake** — both ESP-NOW pairing modes require transmitter and receiver to lock to the same WiFi channel first.
- **Screen-state-machine UI** — a single `ScreenState` variable plus one draw function per screen drives the entire interface, with simple slide transitions.
- **Retry-based pairing reliability** — Smart Connect retransmits connection requests and PIN submissions every 700ms until acknowledged.
- **Discrete-IC design** — a bare ESP32-C6 module with its own power management and USB-C circuitry on a custom PCB.
- **External antenna** — an IPEX-to-SMA connection for a screw-on antenna.

---

## 🏗️ System Architecture

AIO-TX centers around the **ESP32-C6** as the main controller:

- **ESP32-C6 (MCU)** — handles all wireless protocols, runs the UI state machine, and drives the OLED.
- **MCP23017 (I2C GPIO expander, address `0x20`)** — reads 16 of the 17 buttons.
- **SSD1306 OLED (I2C, 128×64)** — drives the tile-based home screen and all sub-menus.
- **IP5306-I2C** — charging and 5V boost. The firmware sets it to stay on at light loads.

**Pairing modes:**
- **ESP-NOW** — direct broadcast/unicast, no authentication, lowest latency. Best for quick setups and trusted environments.
- **Smart Connect** — PIN-authenticated pairing over the same ESP-NOW radio. The receiver generates a random PIN on its own display; the transmitter must submit the matching PIN before a session opens.

Any receiver built with the companion [`Smart_Connect`](https://github.com/periashutosh-prog/Smart_Connect) Arduino library (ESP32 and ESP8266 supported) pairs with AIO-TX out of the box.

---

## ⚙️ How AIO-Transmitter Actually Works

### 1. Boot & Initialization

On power-up, the ESP32-C6 brings up the I2C bus first, since the OLED, the MCP23017 and the IP5306 all depend on it. A boot screen and chime play, and the firmware lands on the home screen — a tile grid for Transmitter, Applications, and Settings.

### 2. Reading Input

16 of the 17 buttons route through the MCP23017 over I2C. The firmware reads both GPIO banks in one transaction, debounces them, and compares against the previous read to detect "just pressed" edges. The power button is the exception: it's wired to a native ESP32 GPIO so it can wake the device from deep sleep.

### 3. The UI

The interface is a screen-state machine — one `ScreenState` value tracks exactly what's on screen, and each screen has its own draw function. Moving between screens slides the outgoing and incoming screens past each other.

### 4. Pairing — Two Different Trust Models

Both receiver modes ride on the same ESP-NOW radio and first pin both ends to the same WiFi channel.

- **ESP-NOW mode:** receivers broadcast advertising packets; the transmitter scans and lists them by name. You select one, the transmitter sends it a **Hello** packet, and the receiver replies with **Hello_ACK** and then **CONN_OK**, which opens the session. No PIN, no encryption.
- **Smart Connect mode:** after picking a receiver, the transmitter sends a connection request, then you enter the 4-digit PIN shown on the receiver's screen. Only a match unlocks the session. Requests are retransmitted every 700ms until a reply arrives.

### 5. Active Control & Telemetry

Once connected, the transmitter sends the D-pad and analog channel state to the receiver. The receiver replies with telemetry, which shows up on the Telemetry screen, along with ping time and packet loss. Both sides run a command-silence watchdog, so a controlled device doesn't keep executing a stale command.

### 6. BLE Remote

BLE mode advertises the device as a HID remote, named after your device name plus `-BLE`. The left D-pad navigates, the left analog pair sets volume, SYS Left and Right are Back and Home, the right D-pad moves a mouse cursor and the right analog pair scrolls. Leaving the screen stops the commands but keeps the link alive.

### 7. Power Management

The display turns off after a set period of inactivity (5 to 60 seconds). In **Balanced** mode the device deep-sleeps after 2 minutes of inactivity, then wakes every 10 minutes to check for new Discord messages. **Power** mode never sleeps. Holding the power button for 3 seconds from the Home or Applications menu shuts the device down into deep sleep.

---

## 🔧 Technical Specifications

| Specification | Value |
|---|---|
| MCU | ESP32-C6-MINI-1U (WiFi 6, BLE 5, 802.15.4, ESP-NOW) |
| Display | 0.96" OLED, 128×64, SSD1306, I2C |
| I/O Expander | MCP23017, I2C address `0x20` |
| Inputs | 17 tactile buttons — 2 D-pads, 2 simulated analog channels, 3 system controls |
| Battery | Li-ion, rechargeable, 3800mAh |
| Charging | USB-C, 5V/2A (IP5306-I2C) |
| Wireless Protocols | WiFi 6, BLE, ESP-NOW |
| Wired Protocol | CAN (planned for REV 3.0) |
| Wireless Range | 500m (with external antenna) |
| Antenna | External, via IPEX-to-SMA |
| Enclosure | Aluminum CNC + resin cover |

---

## 🚀 Getting Started

Follow [Flashing the firmware](README.md#-flashing-the-firmware) in the README. Updated REV 2.0 design files are not published yet: the schematic image in `Hardware Design Files/` is an earlier draft whose pin assignments differ from the firmware.

---

## 💻 Firmware & Software

The firmware is an Arduino sketch in `AIO-Transmitter-REV_2.0/`, split into tabs:

| File | Contents |
|---|---|
| `AIO-Transmitter-REV_2.0.ino` | UI, transmitter modes, settings and core apps |
| `BleRemote.h` | BLE HID remote on NimBLE |
| `Battery.ino` | Battery readings, icon, app and charging animation |
| `Discord.ino` | Discord direct messages and notifications |
| `PowerMode.ino` | Balanced mode background check |
| `Security.ino` | PIN lock |
| `DinoGame.ino` | Dino game |

### Companion Library

Any receiver you build pairs with AIO-TX using the [`Smart_Connect`](https://github.com/periashutosh-prog/Smart_Connect) library — available for both **ESP32** (FreeRTOS task-based) and **ESP8266** (cooperative `tick()`-based). It handles advertising, handshake, PIN authentication, and telemetry, so you only need to write your own control logic.

### Repository Layout

```
aio-transmitter/
├── AIO-Transmitter-REV_2.0/          # Firmware
├── AIO-Transmitter-Documentation.md  # Full technical documentation
├── Hardware Design Files/            # Schematic draft
├── User Interface Design/            # UI mockups and logic notes
└── LICENSE                           # GPLv3
```

---

## 📊 Comparison with Other Systems

| Feature | AIO-TX | LoRa Modules | nRF24L01 | Generic WiFi Modules | Generic DIY Modules |
|---|---|---|---|---|---|
| Onboard UI (display + buttons) | ✅ Built-in | ❌ None | ❌ None | ❌ Rarely | ❌ None |
| Latency | Very low (ESP-NOW) | High | Low | Moderate-high (full WiFi stack) | Depends on build |
| Range | Moderate (WiFi/ESP-NOW class) | Very long (km-scale) | Short-moderate (~100m open air) | Moderate (AP-dependent) | Depends on build |
| Multi-protocol on one board | ✅ WiFi + BLE + ESP-NOW | ❌ LoRa only | ❌ 2.4GHz proprietary only | ❌ WiFi only | ❌ Whatever you wire |
| Pairing/Security | ✅ Smart Connect PIN pairing | Manual/none | Manual/none | Varies | Manual/none |
| Out-of-the-box receiver support | ✅ `Smart_Connect` library | ❌ Build your own stack | ❌ Build your own stack | ❌ Build your own stack | ❌ Build your own stack |
| Setup effort | Low (preset modes) | High | High | Moderate | Very high |
| Best for | General-purpose control (robotics, RC, IoT) | Long-range, low-bandwidth telemetry | Cheap, simple point-to-point links | Internet-connected devices | Fully custom one-off builds |

AIO-TX isn't trying to out-perform any single radio technology at its own specialty — a dedicated LoRa link will always out-range it, and raw nRF24L01 will always be cheaper. What AIO-TX offers instead is a **complete, ready-to-use platform**: a physical UI, dual pairing modes, and a companion receiver library.

---

## 📄 License & Disclaimer

**AIO-TX Firmware and Hardware** are both licensed under the **GNU General Public License v3 (GPLv3)**.

> ⚠️ **Strictly NO COMMERCIALIZATION TOLERATED.** This project is shared for personal, educational, and non-commercial use only.

### Disclaimer

This project is provided as-is for educational and experimental purposes.

- ⚠️ Not certified for production or commercial use
- ⚠️ No warranties or guarantees provided
- ⚠️ User assumes all risks associated with building and operating this device
- ⚠️ Always follow local electrical and RF/radio regulations in your region

---

## 📚 Documentation, Contributing, Contact & Acknowledgments

### Documentation
- Website: [aio-transmitter.vercel.app](https://aio-transmitter.vercel.app)

### Contributing
Found a bug, have a feature idea, or want to contribute? Open an issue or pull request on GitHub:
[github.com/periashutosh-prog/AIO-Transmitter/issues](https://github.com/periashutosh-prog/AIO-Transmitter/issues)

### Contact
- GitHub: [github.com/periashutosh-prog/AIO-Transmitter](https://github.com/periashutosh-prog/AIO-Transmitter)
- Website: [aio-transmitter.vercel.app](https://aio-transmitter.vercel.app)

### Related Projects
- [StrawberryOS](https://github.com/periashutosh-prog/StrawberryOS)
- [Smart_Connect Library](https://github.com/periashutosh-prog/Smart_Connect)

### Acknowledgments
Built as part of the StrawberryOS ecosystem, with thanks to the open-source Arduino/ESP32 community whose libraries made this project possible.

---

*This documentation is a work in progress and will be updated as REV 2.0 development continues.*

Updates can be followed here: [aio-transmitter.vercel.app](https://aio-transmitter.vercel.app/)

![AIO-Transmitter](https://image.easyeda.com/oshwhub/pullImage/4c9f6af460d84e0d8fe04d1bb8e24602.jpg)

![Transmitter.jpg](https://image.easyeda.com/oshwhub/pullImage/08385f9166f34cc7821eb6bbd4db4ec8.jpg)

![PCB.jpg](https://image.easyeda.com/oshwhub/pullImage/aacdc315a2e848608ebb34c6623bb898.jpg)

![Case.jpg](https://image.easyeda.com/oshwhub/pullImage/b59d892eb5834bf1884dbae2c3d2c1a0.jpg)
