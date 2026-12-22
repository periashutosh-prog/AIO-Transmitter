// BLE TV remote + mouse, written directly on NimBLE-Arduino 2.x (each
// sketch folder carries its own copy).
//
// The link stays up after you leave the BLE screen; keys are only sent while the screen is open.
// The sketch fills a BleRemoteInput from its own buttons and calls update().
#pragma once

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>

#define BLE_REPORT_TV     1
#define BLE_REPORT_MOUSE  2
#define BLE_REPORT_VOLUME 3

static const uint8_t BLE_REMOTE_REPORT_MAP[] = {
  // TV navigation. Android TV takes these from the Consumer page, not from keyboard arrows.
  0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, BLE_REPORT_TV,
  0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08,
  0x09, 0x40,                 // Menu
  0x09, 0x41,                 // Menu Pick (OK)
  0x09, 0x42,                 // Menu Up
  0x09, 0x43,                 // Menu Down
  0x09, 0x44,                 // Menu Left
  0x09, 0x45,                 // Menu Right
  0x0A, 0x23, 0x02,           // AC Home
  0x0A, 0x24, 0x02,           // AC Back
  0x81, 0x02, 0xC0,

  // Mouse: 3 buttons, X, Y, wheel
  0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, BLE_REPORT_MOUSE, 0x09, 0x01, 0xA1, 0x00,
  0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03, 0x75, 0x01, 0x81, 0x02,
  0x95, 0x01, 0x75, 0x05, 0x81, 0x03,
  0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03,
  0x81, 0x06, 0xC0, 0xC0,

  // Volume up / down
  0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, BLE_REPORT_VOLUME,
  0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x02, 0x09, 0xE9, 0x09, 0xEA, 0x81, 0x02,
  0x95, 0x06, 0x81, 0x03, 0xC0
};

#define TV_KEY_OK    (1 << 1)
#define TV_KEY_UP    (1 << 2)
#define TV_KEY_DOWN  (1 << 3)
#define TV_KEY_LEFT  (1 << 4)
#define TV_KEY_RIGHT (1 << 5)
#define TV_KEY_HOME  (1 << 6)
#define TV_KEY_BACK  (1 << 7)

struct BleRemoteInput {
  bool up, down, left, right, ok;                        // left pad  -> TV navigation
  bool back, home;                                       // SYS left / right
  bool volUp, volDown;                                   // left analog
  bool mouseUp, mouseDown, mouseLeft, mouseRight, click; // right pad -> cursor
  bool scrollUp, scrollDown;                             // right analog
};

class BleRemote : public NimBLEServerCallbacks {
public:
  // Starts advertising. The stack is built once and kept; does nothing if BLE is already alive.
  void start(const std::string& name) {
    if (_running) return;
    _name = name;
    if (_server == nullptr) build();
    NimBLEDevice::setDeviceName(_name);
    NimBLEDevice::getAdvertising()->setName(_name);
    _running = true;
    NimBLEDevice::startAdvertising();
    Serial.printf("[BLE] advertising as \"%s\" (%s)\n", _name.c_str(),
                  NimBLEDevice::getAdvertising()->isAdvertising() ? "on" : "FAILED");
  }

  // Really turns BLE off (the "terminate" confirm).
  void stop() {
    if (!_running) return;
    releaseAll();
    _running = false;            // first, so onDisconnect() doesn't restart advertising
    NimBLEDevice::stopAdvertising();
    for (uint16_t handle : _server->getPeerDevices()) _server->disconnect(handle);
    _connected = false;
  }

  bool isRunning() const { return _running; }
  bool isConnected() const { return _running && _connected; } // connected AND encrypted
  const char* name() const { return _name.c_str(); }

  // Call every loop: makes sure a TV that dropped (or failed to pair) can always find us again.
  void keepAlive() {
    if (!_running || millis() - _lastCheck < 1000) return;
    _lastCheck = millis();
    if (_server->getConnectedCount() == 0) {
      _connected = false;
      if (!NimBLEDevice::getAdvertising()->isAdvertising()) NimBLEDevice::startAdvertising();
    }
  }

  // Advertising screen: hold OK for 2 s to erase saved pairings.
  void pairingButton(bool okHeld) {
    if (!okHeld) { _okSince = 0; return; }
    if (_okSince == 0) _okSince = millis();
    else if (_okSince != 1 && millis() - _okSince >= 2000) {
      NimBLEDevice::deleteAllBonds();
      _forgotAt = millis();
      _okSince = 1;              // only once per hold
      Serial.println("[BLE] pairings erased");
    }
  }
  bool justForgot() const { return _forgotAt != 0 && millis() - _forgotAt < 2000; }

  // Shown to the TV as the remote's battery.
  void setBattery(uint8_t percent) {
    if (percent > 100) percent = 100;
    if (percent == _battery) return;
    _battery = percent;
    if (_hid != nullptr) _hid->setBatteryLevel(_battery, _connected);
  }

  // Lets go of everything held. Also disarms: nothing is sent until every button has been released
  // once, so the press that opened the BLE screen never reaches the TV.
  void releaseAll() {
    _armed = false;
    if (_keys != 0) { _keys = 0; sendKeys(); }
    if (_volume != 0) { _volume = 0; sendVolume(); }
    if (_click) { _click = false; sendMouse(0, 0, 0); }
  }

  void update(const BleRemoteInput& in) {
    if (!_armed) {
      _armed = !(in.up || in.down || in.left || in.right || in.ok || in.back || in.home ||
                 in.volUp || in.volDown || in.mouseUp || in.mouseDown || in.mouseLeft ||
                 in.mouseRight || in.click || in.scrollUp || in.scrollDown);
      return;
    }

    uint8_t keys = (in.ok ? TV_KEY_OK : 0) | (in.up ? TV_KEY_UP : 0) | (in.down ? TV_KEY_DOWN : 0) |
                   (in.left ? TV_KEY_LEFT : 0) | (in.right ? TV_KEY_RIGHT : 0) |
                   (in.home ? TV_KEY_HOME : 0) | (in.back ? TV_KEY_BACK : 0);
    if (keys != _keys) { _keys = keys; sendKeys(); }

    uint8_t volume = (in.volUp ? 1 : 0) | (in.volDown ? 2 : 0);
    if (volume != _volume) { _volume = volume; sendVolume(); }

    if (in.click != _click) { _click = in.click; sendMouse(0, 0, 0); }

    // Cursor: starts slow for precision, speeds up the longer the pad is held.
    int dx = (in.mouseRight ? 1 : 0) - (in.mouseLeft ? 1 : 0);
    int dy = (in.mouseDown ? 1 : 0) - (in.mouseUp ? 1 : 0);
    unsigned long now = millis();
    if (dx == 0 && dy == 0) {
      _moving = false;
    } else {
      if (!_moving) { _moving = true; _moveStart = now; _lastMove = 0; }
      if (now - _lastMove >= 15) {
        _lastMove = now;
        int step = min(10, 2 + (int)((now - _moveStart) / 90));
        sendMouse(dx * step, dy * step, 0);
      }
    }

    int wheel = (in.scrollUp ? 1 : 0) - (in.scrollDown ? 1 : 0);
    if (wheel != 0 && now - _lastScroll >= 90) {
      _lastScroll = now;
      sendMouse(0, 0, wheel);
    }
  }

  // ---- NimBLE callbacks ----
  void onConnect(NimBLEServer* server, NimBLEConnInfo& info) override {
    Serial.println("[BLE] peer connected");
    _handle = info.getConnHandle();
    if (!info.isEncrypted()) NimBLEDevice::startSecurity(_handle); // ask to pair; some TVs wait for this
  }

  void onAuthenticationComplete(NimBLEConnInfo& info) override {
    _connected = info.isEncrypted();
    Serial.printf("[BLE] pairing %s\n", _connected ? "OK" : "FAILED");
    if (_connected) _server->updateConnParams(info.getConnHandle(), 6, 12, 0, 400); // low latency cursor
  }

  void onDisconnect(NimBLEServer* server, NimBLEConnInfo& info, int reason) override {
    _connected = false;
    Serial.printf("[BLE] disconnected, reason %d\n", reason);
    if (_running) NimBLEDevice::startAdvertising();
  }

private:
  void build() {
    NimBLEDevice::init(_name);
    // Bonds are kept, so a paired TV reconnects after a restart or deep sleep.
    NimBLEDevice::setSecurityAuth(true, false, true);   // bond, no MITM, secure connections
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

    _server = NimBLEDevice::createServer();
    _server->setCallbacks(this, false);

    _hid = new NimBLEHIDDevice(_server);
    _hid->setReportMap((uint8_t*)BLE_REMOTE_REPORT_MAP, sizeof(BLE_REMOTE_REPORT_MAP));
    _hid->setManufacturer("AIO-TX");
    _hid->setPnp(0x02, 0x303A, 0x4001, 0x0100);
    _hid->setHidInfo(0x00, 0x01);
    _tvReport = _hid->getInputReport(BLE_REPORT_TV);
    _mouseReport = _hid->getInputReport(BLE_REPORT_MOUSE);
    _volumeReport = _hid->getInputReport(BLE_REPORT_VOLUME);
    _hid->setBatteryLevel(_battery);
    _server->start();

    // The advertisement holds appearance + HID service; the name goes in the scan response, which has
    // room for up to 29 characters. NimBLE 2.x sends no name unless it is set here.
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->setAppearance(HID_KEYBOARD);
    adv->addServiceUUID(_hid->getHidService()->getUUID());
    adv->enableScanResponse(true);
    adv->setMinInterval(32);   // 20-40 ms: shows up quickly in the TV's pairing list
    adv->setMaxInterval(64);
  }

  void send(NimBLECharacteristic* report, const uint8_t* data, size_t length) {
    if (!_connected || report == nullptr) return;
    report->setValue(data, length);
    report->notify(data, length, _handle);
  }
  void sendKeys() { send(_tvReport, &_keys, 1); }
  void sendVolume() { send(_volumeReport, &_volume, 1); }
  void sendMouse(int x, int y, int wheel) {
    uint8_t data[4] = { (uint8_t)(_click ? 1 : 0), (uint8_t)(int8_t)x, (uint8_t)(int8_t)y, (uint8_t)(int8_t)wheel };
    send(_mouseReport, data, sizeof(data));
  }

  NimBLEServer* _server = nullptr;
  NimBLEHIDDevice* _hid = nullptr;
  NimBLECharacteristic* _tvReport = nullptr;
  NimBLECharacteristic* _mouseReport = nullptr;
  NimBLECharacteristic* _volumeReport = nullptr;
  std::string _name = "AIO-Transmitter-BLE";
  volatile bool _connected = false;
  volatile uint16_t _handle = 0;
  bool _running = false, _armed = false, _click = false, _moving = false;
  uint8_t _keys = 0, _volume = 0, _battery = 100;
  unsigned long _lastCheck = 0, _moveStart = 0, _lastMove = 0, _lastScroll = 0, _okSince = 0, _forgotAt = 0;
};
