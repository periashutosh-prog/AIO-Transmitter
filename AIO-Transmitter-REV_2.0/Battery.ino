// Battery monitoring, the Battery app and the USB plug-in charging animation.
// Sampling, percent curve, status icon and app screens are ported from the Restwise watch.

// REV 2.0 dividers: 10k top / 10k bottom on both the battery (IO2) and VBUS (IO6).
const float BATTERY_DIVIDER_RATIO = 2.0f;
const float VBUS_DIVIDER_RATIO    = 2.0f;
const int   BATTERY_SAMPLES_PER_SEC = 1000;
const int   VBUS_PLUGGED_MV   = 3800;   // hysteresis: plugged above this...
const int   VBUS_UNPLUGGED_MV = 3000;   // ...unplugged below this
// A charger holds the terminal voltage above the cell's real voltage, so take this off while charging.
const float BATTERY_CHARGE_LIFT_V = 0.12f;
const float BATTERY_CV_V          = 4.15f; // at this level the charger is in constant voltage

volatile float batteryVoltage = 0.0f;
volatile int   batteryAdcRaw = 0;
volatile int   batteryAdcMilliVolts = 0;
volatile bool  batteryReadingValid = false;
volatile int   batteryAdcRawInstant = 0;
volatile float batteryVoltageInstant = 0.0f;
volatile bool  batteryCharging = false;   // VBUS present
volatile int   batteryPercent = 0;        // what the UI shows
volatile bool  batteryFull = false;       // the IP5306 says charging has finished
volatile bool  usbPluggedEvent = false;   // set by the sampling task, taken by chargeTick()

int  battCursor    = -1; // -1 = back box, 0 = "Indicator" row
int  battIndCursor = -1; // -1 = back, 0 = Icon box, 1 = %age box
bool battShowPercent = false;

// 1S LiPo resting voltage -> percent.
struct BatteryCurvePoint { float voltage; int percent; };
const int NUM_BATTERY_CURVE_PTS = 11;
const BatteryCurvePoint batteryCurve[NUM_BATTERY_CURVE_PTS] = {
  {3.27f, 0}, {3.61f, 5}, {3.69f, 10}, {3.73f, 20}, {3.77f, 30}, {3.80f, 40},
  {3.84f, 50}, {3.87f, 60}, {3.95f, 70}, {4.08f, 85}, {4.20f, 100}
};

int batteryVoltageToPercent(float v) {
  if (v <= batteryCurve[0].voltage) return 0;
  if (v >= batteryCurve[NUM_BATTERY_CURVE_PTS - 1].voltage) return 100;
  for (int i = 0; i < NUM_BATTERY_CURVE_PTS - 1; i++) {
    if (v >= batteryCurve[i].voltage && v <= batteryCurve[i + 1].voltage) {
      float span = batteryCurve[i + 1].voltage - batteryCurve[i].voltage;
      float frac = (span > 0) ? (v - batteryCurve[i].voltage) / span : 0;
      return batteryCurve[i].percent + (int)(frac * (batteryCurve[i + 1].percent - batteryCurve[i].percent));
    }
  }
  return 0;
}

int usbReadMilliVolts() {
  return (int)(analogReadMilliVolts(PIN_USB_SENSE) * VBUS_DIVIDER_RATIO);
}

// While charging the voltage can't give an exact percent, so: start from what was measured before
// plugging in, estimate from the lifted voltage, creep upward in the constant-voltage phase, never go
// backwards, and only show 100% once the charger reports full.
void batteryUpdatePercent(float v) {
  static int restPercent = -1;
  static bool wasCharging = false;
  static int chargePercent = 0;
  static unsigned long lastCreepMs = 0;

  if (!batteryCharging) {
    wasCharging = false;
    restPercent = batteryVoltageToPercent(v);
    batteryPercent = restPercent;
    return;
  }

  int estimate = batteryVoltageToPercent(v - BATTERY_CHARGE_LIFT_V);
  if (!wasCharging) {
    wasCharging = true;
    chargePercent = (restPercent >= 0) ? restPercent : estimate;
    lastCreepMs = millis();
  } else {
    if (estimate > chargePercent) chargePercent++;         // one step a second, no jumps
    if (v >= BATTERY_CV_V && millis() - lastCreepMs >= 60000UL) { chargePercent++; lastCreepMs = millis(); }
  }
  if (chargePercent > 99) chargePercent = 99;
  batteryPercent = batteryFull ? 100 : chargePercent;
}

// 1000 samples a second, one averaged reading a second. VBUS is checked every ~100 ms.
void batteryAdcTask(void *pvParameters) {
  for (;;) {
    uint32_t sumMv = 0, sumRaw = 0;
    bool plugChanged = false;
    for (int i = 0; i < BATTERY_SAMPLES_PER_SEC; i++) {
      int mvSample  = analogReadMilliVolts(PIN_BATTERY);
      int rawSample = analogRead(PIN_BATTERY);
      sumMv += mvSample;
      sumRaw += rawSample;

      if (i % 100 == 0) {
        batteryAdcRawInstant  = rawSample;
        batteryVoltageInstant = (mvSample / 1000.0f) * BATTERY_DIVIDER_RATIO;

        int vbus = usbReadMilliVolts();
        if (!batteryCharging && vbus > VBUS_PLUGGED_MV) {
          batteryCharging = true;
          usbPluggedEvent = true;
          plugChanged = true;
        } else if (batteryCharging && vbus < VBUS_UNPLUGGED_MV) {
          batteryCharging = false;
          batteryFull = false;
          plugChanged = true;
        }
      }
      vTaskDelay(1);
    }

    float avgMilliVolts = (float)sumMv / BATTERY_SAMPLES_PER_SEC;
    float vBat = (avgMilliVolts / 1000.0f) * BATTERY_DIVIDER_RATIO;
    batteryVoltage = vBat;
    batteryAdcRaw = sumRaw / BATTERY_SAMPLES_PER_SEC;
    batteryAdcMilliVolts = (int)avgMilliVolts;
    batteryReadingValid = true;
    // A window in which USB was plugged or pulled is a mix of both states; skip it.
    if (!plugChanged) batteryUpdatePercent(vBat);
  }
}

// Called once from setup(): a quick first reading so the status bar is right immediately.
void batteryBegin() {
  analogReadResolution(12);
  analogSetPinAttenuation(PIN_BATTERY, ADC_11db);
  analogSetPinAttenuation(PIN_USB_SENSE, ADC_11db);

  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) { sum += analogReadMilliVolts(PIN_BATTERY); delay(1); }
  float v = (sum / 16.0f / 1000.0f) * BATTERY_DIVIDER_RATIO;
  batteryVoltage = v;
  batteryVoltageInstant = v;
  batteryCharging = usbReadMilliVolts() > VBUS_PLUGGED_MV; // already plugged at boot: no animation
  batteryReadingValid = true;
  batteryUpdatePercent(v);

  xTaskCreate(batteryAdcTask, "BatteryADC", 3072, NULL, 0, NULL);
}

// =============================================================================
// Status icon (Restwise): 4 segments. While charging the next segment blinks.
// =============================================================================
void drawBatteryIcon(int x, int y) {
  display.drawRect(x, y, 14, 8, SSD1306_WHITE);
  display.fillRect(x + 14, y + 2, 2, 4, SSD1306_WHITE); // + terminal nub

  int percent = batteryReadingValid ? batteryPercent : 0;
  int segments;
  if (batteryCharging) {
    segments = percent / 25;
    if (segments < 4 && (millis() / 500) % 2 == 1) segments++;
  } else {
    segments = (percent * 4 + 50) / 100;
  }
  if (segments > 4) segments = 4;

  for (int i = 0; i < segments; i++) {
    display.fillRect(x + 1 + i * 3, y + 2, 2, 4, SSD1306_WHITE);
  }
}

// Top-right of the status bar: the icon, or "NN%" (with a small bolt while charging).
void drawBatteryStatusGlyph(int rightEdgeX, int y) {
  if (!battShowPercent) {
    drawBatteryIcon(rightEdgeX - 16, y);
    return;
  }
  char buf[6];
  snprintf(buf, sizeof(buf), "%d%%", batteryReadingValid ? batteryPercent : 0);
  int x = rightEdgeX - (int)strlen(buf) * 6 + 1;
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(x, y);
  display.print(buf);
  if (batteryCharging) {
    display.fillTriangle(x - 3, y, x - 6, y + 4, x - 4, y + 4, SSD1306_WHITE);
    display.fillTriangle(x - 4, y + 3, x - 2, y + 3, x - 5, y + 7, SSD1306_WHITE);
  }
}

// =============================================================================
// Battery app (Restwise): scrolling readings + the Icon / %age choice
// =============================================================================
const int BATT_ROW_H = 12;
const int BATT_ROW_TOP = 18;
const int BATT_SCROLL_DOWN = 36;

void batteryRow(int row, int scrollY, int yOffset, const char* text) {
  int y = BATT_ROW_TOP + row * BATT_ROW_H - scrollY + yOffset;
  if (y < 13 + yOffset) return;
  display.setCursor(2, y);
  display.print(text);
}

void drawBattery(int yOffset) {
  drawHeader(yOffset, "BATTERY", battCursor == -1);
  int scrollY = (battCursor == -1) ? 0 : BATT_SCROLL_DOWN;
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  char buf[24];

  snprintf(buf, sizeof(buf), "Voltage: %.2fV", batteryVoltage);
  batteryRow(0, scrollY, yOffset, buf);
  snprintf(buf, sizeof(buf), "Est. Battery: %d%%", batteryPercent);
  batteryRow(1, scrollY, yOffset, buf);
  snprintf(buf, sizeof(buf), "ADC: %d (%dmV)", batteryAdcRaw, batteryAdcMilliVolts);
  batteryRow(2, scrollY, yOffset, buf);
  snprintf(buf, sizeof(buf), "Charging: %s", batteryCharging ? (batteryFull ? "Full" : "True") : "False");
  batteryRow(3, scrollY, yOffset, buf);
  snprintf(buf, sizeof(buf), "Raw ADC: %d", batteryAdcRawInstant);
  batteryRow(4, scrollY, yOffset, buf);
  snprintf(buf, sizeof(buf), "Raw Voltage: %.2fV", batteryVoltageInstant);
  batteryRow(5, scrollY, yOffset, buf);

  int y = BATT_ROW_TOP + 6 * BATT_ROW_H - scrollY + yOffset;
  if (y >= 13 + yOffset) {
    if (battCursor == 0) { display.fillRect(0, y - 1, 128, BATT_ROW_H, SSD1306_WHITE); display.setTextColor(SSD1306_BLACK); }
    display.setCursor(2, y);
    display.print(battShowPercent ? "Indicator: Percentage" : "Indicator: Icon");
    display.setTextColor(SSD1306_WHITE);
  }

  // Scrollbar hint: two positions (top / bottom).
  display.drawFastVLine(126, 13 + yOffset, 50, SSD1306_WHITE);
  display.fillRect(125, 13 + yOffset + ((scrollY == 0) ? 0 : 30), 3, 20, SSD1306_WHITE);
}

void drawBatteryIndicator(int yOffset) {
  drawHeader(yOffset, "Battery", battIndCursor == -1);
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText(display, "Choose Battery", 22 + yOffset, 1);
  drawCenteredText(display, "Indicator", 32 + yOffset, 1);
  drawBoxedCenteredText(display, "ICON", 14, 48 + yOffset, 40, 13, (battIndCursor == 0));
  drawBoxedCenteredText(display, "%AGE", 74, 48 + yOffset, 40, 13, (battIndCursor == 1));
}

void loadBatterySettings() {
  prefs.begin("batt_set", true);
  battShowPercent = prefs.getBool("pct", false);
  prefs.end();
}

void saveBatterySettings() {
  prefs.begin("batt_set", false);
  prefs.putBool("pct", battShowPercent);
  prefs.end();
}

void batteryOpenApp() {
  battCursor = -1;
  startAnimation(SCREEN_BATTERY, -64);
}

void batteryButtons() {
  if (currentScreen == SCREEN_BATTERY) {
    if (buttonJustPressed[0]) battCursor = -1;
    if (buttonJustPressed[1]) battCursor = 0;
    if (buttonJustPressed[2]) startAnimation(SCREEN_APPS_MENU, 64);
    else if (buttonJustPressed[4]) {
      if (battCursor == -1) startAnimation(SCREEN_APPS_MENU, 64);
      else { battIndCursor = -1; startAnimation(SCREEN_BATTERY_INDICATOR, -64); }
    }
  } else {
    if (buttonJustPressed[0]) battIndCursor = -1;
    if (buttonJustPressed[1] && battIndCursor == -1) battIndCursor = 0;
    if (buttonJustPressed[3]) battIndCursor = 1;
    if (buttonJustPressed[2] && battIndCursor == 1) battIndCursor = 0;
    if (buttonJustPressed[4]) {
      if (battIndCursor >= 0) {
        battShowPercent = (battIndCursor == 1);
        saveBatterySettings();
      }
      battCursor = 0;
      startAnimation(SCREEN_BATTERY, 64);
    }
  }
}

// =============================================================================
// USB plug-in charging animation
// =============================================================================
const unsigned long CHARGE_ANIM_MS = 3800;
unsigned long chargeAnimStart = 0;
bool chargeAnimOn = false;

bool chargeAnimActive() { return chargeAnimOn; }

// The animation is skipped rather than shown over anything that is controlling or waiting on something.
bool chargeAnimAllowed() {
  if (currentScreen == PAGE_BOOT || currentScreen == SCREEN_SHUTTING_DOWN ||
      currentScreen == SCREEN_TIMER_ALERT || currentScreen == SCREEN_DC_NOTIFY) return false;
  if (currentScreen >= SCREEN_BLE_ADVERTISING && currentScreen <= SCREEN_TX_WIFI_DISABLE) return false;
  return !(udpSessionActive || txSessionActive || txScanning || dinoIsRunning());
}

// Every loop, on the UI thread: ask the charger whether it is done, and run the animation.
void chargeTick() {
  static unsigned long lastFullCheck = 0;
  if (batteryCharging && millis() - lastFullCheck >= 2000) {
    lastFullCheck = millis();
    uint8_t reg;
    batteryFull = ip5306Read(0x71, reg) && (reg & (1 << 3)); // REG_READ1 bit 3 = charge complete
  }

  if (usbPluggedEvent) {
    usbPluggedEvent = false;
    if (chargeAnimAllowed()) {
      chargeAnimOn = true;
      chargeAnimStart = millis();
      lastActivityTime = millis();
      if (isDisplaySleep) {
        isDisplaySleep = false;
        display.ssd1306_command(SSD1306_DISPLAYON);
      }
    }
  }

  if (!chargeAnimOn) return;
  lastActivityTime = millis();
  bool dismissed = false;
  for (int i = 0; i < 5; i++) { dismissed |= buttonJustPressed[i]; buttonJustPressed[i] = false; }
  if (dismissed || !batteryCharging || millis() - chargeAnimStart >= CHARGE_ANIM_MS) chargeAnimOn = false;
}

// Lightning bolt, 17 x 30.
void drawBolt(int ox, int oy, uint16_t color) {
  static const int8_t P[7][2] = {{9, 0}, {0, 16}, {7, 16}, {4, 30}, {16, 11}, {9, 11}, {13, 0}};
  for (int y = 0; y < 30; y++) {
    for (int x = 0; x < 17; x++) {
      float px = x + 0.5f, py = y + 0.5f;
      bool inside = false;
      for (int i = 0, j = 6; i < 7; j = i++) {
        if ((P[i][1] > py) != (P[j][1] > py) &&
            px < (float)(P[j][0] - P[i][0]) * (py - P[i][1]) / (P[j][1] - P[i][1]) + P[i][0]) inside = !inside;
      }
      if (inside) display.drawPixel(ox + x, oy + y, color);
    }
  }
}

void drawChargeAnim() {
  unsigned long t = millis() - chargeAnimStart;
  int p = batteryPercent;

  if (t < 450) {                                   // bolt drops in
    float k = t / 450.0f;
    drawBolt(56, (int)(-30 + 47 * k * k), SSD1306_WHITE);
  } else if (t < 620) {                            // flash
    display.fillRect(0, 0, 128, 64, SSD1306_WHITE);
    drawBolt(56, 17, SSD1306_BLACK);
  } else if (t < 950) {                            // battery opens
    int w = 16 + (int)(64 * (t - 620) / 330);
    display.drawRect(62 - w / 2, 8, w, 34, SSD1306_WHITE);
    display.drawRect(63 - w / 2, 9, w - 2, 32, SSD1306_WHITE);
    drawBolt(54, 10, SSD1306_WHITE);
  } else {                                         // fill to the level, then blink the next block
    display.drawRect(22, 8, 80, 34, SSD1306_WHITE);
    display.drawRect(23, 9, 78, 32, SSD1306_WHITE);
    display.fillRect(102, 17, 5, 16, SSD1306_WHITE);

    float k = min(1.0f, (t - 950) / 1100.0f);
    float shown = p * (1.0f - (1.0f - k) * (1.0f - k));
    for (int i = 0; i < 4; i++) {
      float f = constrain((shown - i * 25) / 25.0f, 0.0f, 1.0f);
      int w = (int)(17 * f + 0.5f);
      if (w > 0) display.fillRect(25 + i * 19, 12, w, 26, SSD1306_WHITE);
    }
    if (k >= 1.0f) {
      int full = p / 25;
      if (full < 4) {
        display.fillRect(25 + full * 19, 12, 17, 26, SSD1306_BLACK);
        if ((t / 350) % 2 == 0) display.fillRect(25 + full * 19, 12, 17, 26, SSD1306_WHITE);
      }
      drawBolt(54, 10, SSD1306_INVERSE);
    }

    char buf[16];
    if (p >= 100 && k >= 1.0f) strcpy(buf, "Full 100%");
    else snprintf(buf, sizeof(buf), "Charging %d%%", (int)(shown + 0.5f));
    display.setTextColor(SSD1306_WHITE);
    drawCenteredText(display, buf, 50, 1);
  }
}

// The TV shows this as the remote's battery level.
void batteryReportBle() {
  if (batteryReadingValid) bleRemote.setBattery(batteryPercent);
}
