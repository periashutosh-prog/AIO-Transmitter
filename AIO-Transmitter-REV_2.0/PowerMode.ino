// =============================================================================
// POWER MODE -- Balanced: the background Discord check.
//
// In Balanced mode the main loop deep-sleeps the board after 2 minutes of complete inactivity and arms a
// 10 minute timer wake. When that timer fires the chip boots into THIS path instead of a normal boot:
//   no display, no boot animation, nothing but
//     WiFi (quick reconnect) -> clock if needed -> one REST request per contact -> ring if new -> sleep.
// A button press at any point restarts into a normal boot. The power button also wakes a sleeping board
// the usual way (that wake is a GPIO wake, so it never lands here).
//
// "New" means: a message from a contact that is newer than what the user has seen in the app or
// acknowledged on a pop-up (the same watermark the live notifications use, dcWatermark), and newer than
// what a previous background check already rang for (pmSeen, kept in RTC memory across the sleep).
// Nothing is acknowledged here: at the next normal boot the Discord catch-up shows the pop-up as usual.
//
// Speed: the time between wake and sleep is what costs battery, so
//   - the WiFi channel, router (BSSID) and IP settings are remembered in RTC memory, which skips the
//     scan and the DHCP exchange (falls back to a normal connect if that fails);
//   - the clock survives deep sleep, so NTP is only asked when it is unset (or about hourly);
//   - one TLS connection is reused for every contact's request.
//
// Entry points used by the main sketch: pmIsBackgroundWake, pmBackgroundSetup, pmBackgroundLoop.
// =============================================================================

RTC_DATA_ATTR uint32_t pmCheckCount = 0;
RTC_DATA_ATTR int      pmWifiChannel = 0;
RTC_DATA_ATTR uint8_t  pmWifiBssid[6] = {0};
RTC_DATA_ATTR uint32_t pmIp = 0, pmGw = 0, pmMask = 0, pmDns = 0;

struct PmSeen { char uid[DC_ID_MAX + 1]; char mid[DC_ID_MAX + 1]; };
RTC_DATA_ATTR PmSeen pmSeen[DC_MAX_CONTACTS] = {};

volatile bool pmBgDone = false;
volatile int  pmBgNew  = 0;       // contacts with something new this check
volatile bool pmBgWifi = false;
unsigned long pmBgStart = 0;
bool pmMcpOk = false;

// Was this boot the 10 minute timer (and not a button)? Uses the full wake bitmap: the single-cause call
// loses the source if two fire together, and a button must always win.
bool pmIsBackgroundWake() {
  if (esp_reset_reason() != ESP_RST_DEEPSLEEP) return false;
  uint32_t c = esp_sleep_get_wakeup_causes();
  return (c & (1u << ESP_SLEEP_WAKEUP_TIMER)) && !(c & (1u << ESP_SLEEP_WAKEUP_GPIO));
}

// Any button down? Power button (native pin) and every button on the expander.
bool pmAnyButton() {
  if (digitalRead(SYS_CENTRE) == LOW) {
    delay(15);
    if (digitalRead(SYS_CENTRE) == LOW) return true;
  }
  if (!pmMcpOk) return false;
  readMcpState();
  return mcpBtn(DPAD_1_UP) || mcpBtn(DPAD_1_DOWN) || mcpBtn(DPAD_1_LEFT) || mcpBtn(DPAD_1_RIGHT) || mcpBtn(DPAD_1_CENTER) ||
         mcpBtn(DPAD_2_UP) || mcpBtn(DPAD_2_DOWN) || mcpBtn(DPAD_2_LEFT) || mcpBtn(DPAD_2_RIGHT) || mcpBtn(DPAD_2_CENTER) ||
         mcpBtn(SYS_LEFT) || mcpBtn(SYS_RIGHT) ||
         mcpBtn(ANALOG_1_UP) || mcpBtn(ANALOG_1_DOWN) || mcpBtn(ANALOG_2_UP) || mcpBtn(ANALOG_2_DOWN);
}

// Reconnects to the last network. Fast path first (remembered channel + router + IP), then a plain connect.
bool pmConnectWifi() {
  String ssid = lastConnectedSSID;
  if (ssid.length() == 0) { Serial.println("[BG] no saved network"); return false; }
  String pwd = findSavedPwd(ssid);
  if (pwd.length() == 0) { Serial.println("[BG] no saved password for the last network"); return false; }

  WiFi.persistent(false);
  wifiStaOn();
  bool fast = (pmWifiChannel > 0);

  for (int attempt = 0; attempt < (fast ? 2 : 1); attempt++) {
    bool useFast = fast && attempt == 0;
    if (useFast) {
      if (pmIp) WiFi.config(IPAddress(pmIp), IPAddress(pmGw), IPAddress(pmMask), IPAddress(pmDns));
      WiFi.begin(ssid.c_str(), pwd.c_str(), pmWifiChannel, pmWifiBssid, true);
    } else {
      WiFi.disconnect();
      WiFi.config(IPAddress(0, 0, 0, 0), IPAddress(0, 0, 0, 0), IPAddress(0, 0, 0, 0));   // back to DHCP
      WiFi.begin(ssid.c_str(), pwd.c_str());
    }
    unsigned long t0 = millis();
    unsigned long limit = useFast ? 3500 : 9000;
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < limit) delay(25);
    if (WiFi.status() == WL_CONNECTED) {
      Serial.printf("[BG] wifi up in %lu ms (%s)\n", millis() - t0, useFast ? "fast path" : "normal");
      pmWifiChannel = WiFi.channel();
      memcpy(pmWifiBssid, WiFi.BSSID(), 6);
      pmIp = (uint32_t)WiFi.localIP();
      pmGw = (uint32_t)WiFi.gatewayIP();
      pmMask = (uint32_t)WiFi.subnetMask();
      pmDns = (uint32_t)WiFi.dnsIP();
      return true;
    }
    Serial.printf("[BG] wifi %s attempt failed\n", useFast ? "fast" : "normal");
    if (useFast) pmWifiChannel = 0;   // whatever was remembered is stale (router moved, channel changed ...)
  }
  return false;
}

// Index, not a pointer: Arduino hoists prototypes above the struct this tab defines.
int pmSeenSlot(const char* uid) {
  for (int i = 0; i < DC_MAX_CONTACTS; i++) if (!strcmp(pmSeen[i].uid, uid)) return i;
  for (int i = 0; i < DC_MAX_CONTACTS; i++) if (pmSeen[i].uid[0] == 0) { strlcpy(pmSeen[i].uid, uid, sizeof(pmSeen[i].uid)); return i; }
  return 0;   // more contacts than slots can't happen (same limit), but never write out of range
}

// One request per contact that has a chat and a "last seen" message. Returns how many contacts have
// something newer than the last background ring.
int pmDiscordCheck() {
  int fresh = 0;
  for (int i = 0; i < dcContactCount; i++) {
    if (!dcContacts[i].dmId[0]) continue;
    String wm = dcWatermark(i);
    if (wm.length() == 0) continue;

    String resp;
    int code = dcHttp("GET", String("/channels/") + dcContacts[i].dmId + "/messages?limit=10&after=" + wm, "", resp);
    if (code != 200) {
      Serial.printf("[BG] %s: HTTP %d\n", dcContacts[i].name, code);
      if (code <= 0) break;            // no network / TLS failure: the rest would fail the same way
      continue;
    }
    JsonDocument filter;
    filter[0]["id"] = true;
    filter[0]["author"]["id"] = true;
    JsonDocument doc;
    if (deserializeJson(doc, resp, DeserializationOption::Filter(filter))) continue;

    char newest[DC_ID_MAX + 1] = "";
    int count = 0;
    for (JsonObject m : doc.as<JsonArray>()) {
      const char* id = m["id"] | "";
      const char* au = m["author"]["id"] | "";
      if (!id[0] || strcmp(au, dcContacts[i].userId) != 0) continue;
      count++;
      if (dcIdGreater(id, newest)) strlcpy(newest, id, sizeof(newest));
    }
    if (count == 0) continue;

    int slot = pmSeenSlot(dcContacts[i].userId);
    bool isNew = dcIdGreater(newest, pmSeen[slot].mid);
    Serial.printf("[BG] %s: %d unread%s\n", dcContacts[i].name, count, isNew ? " (new since last check)" : "");
    if (isNew) {
      strlcpy(pmSeen[slot].mid, newest, sizeof(pmSeen[slot].mid));
      fresh++;
    }
  }
  return fresh;
}

void pmBgTask(void *p) {
  unsigned long t0 = millis();
  pmBgWifi = pmConnectWifi();
  if (pmBgWifi) {
    bool clockOk = time(nullptr) > 1735689600;                       // 2025-01-01: the clock survived the sleep and is plausible
    if (!clockOk || (pmCheckCount % 6) == 0) {                       // unset, or roughly hourly: keep drift from piling up
      ntpConfigureTime();
      ntpSyncNow();
      clockOk = time(nullptr) > 1735689600;
    }
    if (clockOk) pmBgNew = pmDiscordCheck();
    else Serial.println("[BG] no valid clock, skipping the Discord check (TLS needs one)");
  }
  Serial.printf("[BG] check finished in %lu ms: wifi=%d new=%d\n", millis() - t0, (int)pmBgWifi, (int)pmBgNew);
  pmBgDone = true;
  vTaskDelete(NULL);
}

void pmBackgroundSetup() {
  pmBgStart = millis();
  Serial.printf("[BG] background Discord check #%u\n", (unsigned)pmCheckCount);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(I2C_BUS_HZ);
  Wire.setTimeOut(50);
  ip5306KeepAlive();

  // Buttons only, so a press can cancel the check. initMCP23017() is not used: on failure it draws on
  // the display, which isn't initialised here.
  pmMcpOk = mcp.begin_I2C(0x20, &Wire);
  if (pmMcpOk) for (int i = 0; i < 16; i++) mcp.pinMode(i, INPUT_PULLUP);
  pinMode(SYS_CENTRE, INPUT_PULLUP);
  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);

  LittleFS.begin(false);
  loadCredentials();
  prefs.begin("wifi_creds", true);
  lastConnectedSSID = prefs.getString("lastSSID", "");
  prefs.end();
  dcLoadContacts();

  xTaskCreate(pmBgTask, "BgCheck", 16384, NULL, 1, NULL);
}

// The same ring as the pop-up (bursts of two trrips, 6 s of sound -- both play from dcRingStepInfo), but
// blocking, polling the buttons so a press still cancels it. Returns true if a button ended it.
bool pmRingBlocking() {
  for (int step = 0; step < DC_RING_STEPS; step++) {
    int freq = 0;
    int ms = dcRingStepInfo(step, freq);
    if (freq > 0) tone(PIN_BUZZER, freq, ms);
    else noTone(PIN_BUZZER);
    delay(ms);
    if (pmAnyButton()) { noTone(PIN_BUZZER); return true; }
  }
  noTone(PIN_BUZZER);
  return false;
}

void pmRestartNormal() {
  Serial.println("[BG] button pressed -> normal boot");
  Serial.flush();
  noTone(PIN_BUZZER);
  delay(20);
  ESP.restart();
}

void pmBackgroundLoop() {
  if (pmAnyButton()) pmRestartNormal();

  bool timedOut = (millis() - pmBgStart > 40000UL);   // never stay awake for long on a bad network
  if (pmBgDone || timedOut) {
    if (timedOut) Serial.println("[BG] timed out");
    if (pmBgDone && pmBgNew > 0) {
      Serial.println("[BG] new message(s): ringing");
      if (pmRingBlocking()) pmRestartNormal();
    }
    WiFi.disconnect(true, false);
    WiFi.mode(WIFI_OFF);
    pmCheckCount++;
    Serial.printf("[BG] back to sleep after %lu ms awake\n", millis() - pmBgStart);
    sleepWithTimer = true;
    enterDeepSleep();   // never returns
  }
  delay(20);
}
