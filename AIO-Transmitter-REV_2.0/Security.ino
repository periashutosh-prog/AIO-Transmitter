// =============================================================================
// SECURITY — 4-digit PIN lock, ported from the Restwise watch.
//
// With a PIN set, opening APPS or SETTINGS from the home hub asks for it first.
// It's a casual lock, not encryption: the PIN sits in NVS in plain text, so
// anyone who can dump the flash can read it. With no PIN set nothing is gated,
// which is also the default — a fresh board never locks you out.
//
// Entry points used by the main sketch: secLoad, secResetFlow, secRequestAccess,
// secOpenFromApps, secTick, and the sec*Buttons / draw* screen handlers.
// Signatures here use plain ints on purpose: Arduino hoists auto-generated
// prototypes above the types a later tab defines, so a SecurityFlow parameter
// would not compile.
// =============================================================================

enum SecurityFlow {
  SEC_NONE,
  SEC_GATE,        // home hub -> Apps / Settings; a correct PIN goes to secGateTarget
  SEC_VERIFY,      // re-enter the current PIN before Change / Turn Off
  SEC_SET_NEW,     // enter the new PIN
  SEC_SET_CONFIRM  // enter it again
};
enum SecPendingAction { SECACT_NONE, SECACT_CHANGE, SECACT_DISABLE };
enum SecConfirmType { SECCONF_NONE, SECCONF_ENABLE, SECCONF_DISABLE };

SecurityFlow     secFlow        = SEC_NONE;
SecPendingAction secPending     = SECACT_NONE;
SecConfirmType   secConfirmType = SECCONF_NONE;
int              secConfirmSel  = 1;               // 0 = Yes, 1 = No
ScreenState      secPinReturn   = PAGE_OPTIONS;    // where the "<" key backs out to
ScreenState      secGateTarget  = SCREEN_APPS_MENU;

bool   secPinSet    = false;
String secPinStored = "";
String secPinBuf    = "";
String secPinNew    = "";
int    secPinRow = 0, secPinCol = 1;
String secPinErr    = "";
unsigned long secPinErrAt = 0;
int    secMenuCursor = 0;                          // -1 = back, 0/1 = items

const char* const secPinKeys[4][3] = {
  {"7", "8", "9"},
  {"4", "5", "6"},
  {"1", "2", "3"},
  {"<", "0", "OK"}
};

// ---- storage ----------------------------------------------------------------
void secLoad() {
  Preferences sp;
  sp.begin("security", true);
  secPinSet    = sp.getBool("set", false);
  secPinStored = sp.getString("pin", "");
  sp.end();

  // A corrupt or half-written entry must fail open — never lock the user out of
  // their own device over a bad flash read.
  bool ok = (secPinStored.length() == 4);
  for (int i = 0; ok && i < 4; i++) if (secPinStored[i] < '0' || secPinStored[i] > '9') ok = false;
  if (!ok) { secPinSet = false; secPinStored = ""; }
}

void secSave() {
  Preferences sp;
  sp.begin("security", false);
  sp.putBool("set", secPinSet);
  sp.putString("pin", secPinStored);
  sp.end();
}

// Wipes any half-finished PIN entry. Called when the display times out to Home,
// so a PIN typed halfway isn't still sitting in the buffer when someone wakes it.
void secResetFlow() {
  dcGateIdx = -1;
  secPinBuf = ""; secPinNew = ""; secPinErr = "";
  secFlow = SEC_NONE;
  secPending = SECACT_NONE;
  secConfirmType = SECCONF_NONE;
}

// True when a PIN is set (Discord.ino is compiled before this tab, so it asks through here).
bool secIsLocked() { return secPinSet; }

void secTick() {
  if (secPinErr.length() > 0 && millis() - secPinErrAt > 1500) secPinErr = "";
}

// ---- flow control -------------------------------------------------------------
void secEnterPinScreen(int flow, ScreenState returnTo) {
  secPinBuf = ""; secPinNew = ""; secPinErr = "";
  secPinRow = 0; secPinCol = 1;
  secFlow = (SecurityFlow)flow;
  secPinReturn = returnTo;
  startAnimation(SCREEN_PIN_ENTRY, -64);
}

// Home hub -> Apps / Settings. No PIN set: straight through.
void secRequestAccess(ScreenState target) {
  dcGateIdx = -1;   // an ordinary Apps/Settings request; the Discord pop-up sets this again right after calling in
  if (!secPinSet) {
    startAnimation(target, -64);
    return;
  }
  secGateTarget = target;
  secEnterPinScreen(SEC_GATE, PAGE_OPTIONS);
}

// The "Security" entry in the Apps menu. Reaching Apps already took the PIN, so
// the menu opens directly; Change / Turn Off re-ask for it (a step-up check).
void secOpenFromApps() {
  if (secPinSet) {
    secMenuCursor = 0;
    startAnimation(SCREEN_SECURITY_MENU, -64);
  } else {
    secConfirmType = SECCONF_ENABLE;
    secConfirmSel = 0;
    startAnimation(SCREEN_SECURITY_CONFIRM, -64);
  }
}

static void secWrongPin() {
  secPinErr = "Wrong PIN";
  secPinErrAt = millis();
  secPinBuf = "";
}

static void secSubmit() {
  if (secFlow == SEC_GATE) {
    if (secPinBuf == secPinStored) {
      secPinBuf = "";
      secFlow = SEC_NONE;
      if (dcGateIdx >= 0) {                        // came from a Discord notification: land in that chat
        int idx = dcGateIdx;
        dcGateIdx = -1;
        dcOpenFromGate(idx);
      } else {
        startAnimation(secGateTarget, -64);
      }
    } else {
      secWrongPin();
    }
  } else if (secFlow == SEC_VERIFY) {
    if (secPinBuf == secPinStored) {
      secPinBuf = "";
      if (secPending == SECACT_CHANGE) {
        secFlow = SEC_SET_NEW;                 // same screen, now asking for the new PIN
        secPinRow = 0; secPinCol = 1;
      } else if (secPending == SECACT_DISABLE) {
        secConfirmType = SECCONF_DISABLE;
        secConfirmSel = 1;
        secFlow = SEC_NONE;
        secPending = SECACT_NONE;
        startAnimation(SCREEN_SECURITY_CONFIRM, -64);
      }
    } else {
      secWrongPin();
    }
  } else if (secFlow == SEC_SET_NEW) {
    secPinNew = secPinBuf;
    secPinBuf = "";
    secFlow = SEC_SET_CONFIRM;
  } else if (secFlow == SEC_SET_CONFIRM) {
    if (secPinBuf == secPinNew) {
      secPinStored = secPinBuf;
      secPinSet = true;
      secSave();
      secPinBuf = ""; secPinNew = "";
      secFlow = SEC_NONE;
      SecPendingAction was = secPending;
      secPending = SECACT_NONE;
      // Changing a PIN returns to the Security menu; enabling it returns to Apps.
      startAnimation((was == SECACT_CHANGE) ? SCREEN_SECURITY_MENU : SCREEN_APPS_MENU, 64);
    } else {
      secPinErr = "PINs didn't match";
      secPinErrAt = millis();
      secPinBuf = ""; secPinNew = "";
      secFlow = SEC_SET_NEW;
    }
  }
}

// ---- button handlers ------------------------------------------------------------
void secPinEntryButtons() {
  if (buttonJustPressed[0]) secPinRow = (secPinRow > 0) ? secPinRow - 1 : 3;
  if (buttonJustPressed[1]) secPinRow = (secPinRow < 3) ? secPinRow + 1 : 0;
  if (buttonJustPressed[2]) secPinCol = (secPinCol > 0) ? secPinCol - 1 : 2;
  if (buttonJustPressed[3]) secPinCol = (secPinCol < 2) ? secPinCol + 1 : 0;

  if (!buttonJustPressed[4]) return;

  const char* key = secPinKeys[secPinRow][secPinCol];
  if (strcmp(key, "<") == 0) {
    if (secPinBuf.length() > 0) {
      secPinBuf.remove(secPinBuf.length() - 1);
    } else {
      // Nothing typed: "<" backs out of the whole PIN screen.
      secResetFlow();
      startAnimation(secPinReturn, 64);
    }
  } else if (strcmp(key, "OK") == 0) {
    if (secPinBuf.length() == 4) secSubmit();
  } else if (secPinBuf.length() < 4) {
    secPinBuf += key;
    if (secPinBuf.length() == 4) secSubmit();
  }
}

void secMenuButtons() {
  if (buttonJustPressed[0]) secMenuCursor = (secMenuCursor > -1) ? secMenuCursor - 1 : 1;
  if (buttonJustPressed[1]) secMenuCursor = (secMenuCursor < 1) ? secMenuCursor + 1 : -1;
  if (!buttonJustPressed[4]) return;

  if (secMenuCursor == -1) {
    startAnimation(SCREEN_APPS_MENU, 64);
  } else if (secMenuCursor == 0) {
    secPending = SECACT_CHANGE;
    secEnterPinScreen(SEC_VERIFY, SCREEN_SECURITY_MENU);
  } else {
    secPending = SECACT_DISABLE;
    secEnterPinScreen(SEC_VERIFY, SCREEN_SECURITY_MENU);
  }
}

void secConfirmButtons() {
  if (buttonJustPressed[2]) secConfirmSel = 0;
  if (buttonJustPressed[3]) secConfirmSel = 1;
  if (!buttonJustPressed[4]) return;

  bool yes = (secConfirmSel == 0);
  if (secConfirmType == SECCONF_ENABLE) {
    if (yes) {
      secPending = SECACT_NONE;
      secEnterPinScreen(SEC_SET_NEW, SCREEN_APPS_MENU);
    } else {
      secConfirmType = SECCONF_NONE;
      startAnimation(SCREEN_APPS_MENU, 64);
    }
  } else if (secConfirmType == SECCONF_DISABLE) {
    if (yes) {
      secPinSet = false;
      secPinStored = "";
      secSave();
      secConfirmType = SECCONF_NONE;
      secPending = SECACT_NONE;
      startAnimation(SCREEN_APPS_MENU, 64);
    } else {
      secConfirmType = SECCONF_NONE;
      startAnimation(SCREEN_SECURITY_MENU, 64);
    }
  }
}

// ---- drawing ---------------------------------------------------------------------
// Every element is positioned off yOffset and stays inside its own 64px frame, so
// these slide cleanly alongside whatever screen is animating in or out.
void drawPinEntry(int yOffset) {
  const char* hdr = "PIN";
  if (secFlow == SEC_VERIFY || secFlow == SEC_GATE) hdr = "Enter PIN";
  else if (secFlow == SEC_SET_NEW)                  hdr = "New PIN";
  else if (secFlow == SEC_SET_CONFIRM)              hdr = "Confirm PIN";

  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(max(0, 64 - (int)strlen(hdr) * 3), 2 + yOffset);
  display.print(hdr);

  // Four digit boxes, filled as digits are entered (never the digits themselves).
  const int boxW = 10, boxH = 9, boxGap = 6;
  const int startX = (128 - (boxW * 4 + boxGap * 3)) / 2;
  const int boxY = 10 + yOffset;

  if (secPinErr.length() > 0) {
    drawCenteredText(display, secPinErr, 12 + yOffset, 1);
  } else {
    for (int i = 0; i < 4; i++) {
      int x = startX + i * (boxW + boxGap);
      if (i < (int)secPinBuf.length()) display.fillRect(x, boxY, boxW, boxH, SSD1306_WHITE);
      else                             display.drawRect(x, boxY, boxW, boxH, SSD1306_WHITE);
    }
  }

  // 4x3 numpad, y = 22..62.
  const int padX = 34, padY = 22 + yOffset;
  const int keyW = 18, keyH = 10, colStep = 20, rowStep = 10;
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 3; c++) {
      drawBoxedCenteredText(display, secPinKeys[r][c], padX + c * colStep, padY + r * rowStep,
                            keyW, keyH, (secPinRow == r && secPinCol == c));
    }
  }
  display.setTextColor(SSD1306_WHITE);
}

void drawSecurityMenu(int yOffset) {
  drawHeader(yOffset, "Security", (secMenuCursor == -1));
  display.setTextSize(1);

  const char* items[2] = {"Change PIN", "Turn Off Security"};
  for (int i = 0; i < 2; i++) {
    int y = 18 + (i * 14) + yOffset;
    if (i == secMenuCursor) {
      display.fillRect(2, y - 1, 124, 11, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }
    display.setCursor(6, y);
    display.print(items[i]);
  }
  display.setTextColor(SSD1306_WHITE);
}

void drawSecurityConfirm(int yOffset) {
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  if (secConfirmType == SECCONF_ENABLE) {
    drawCenteredText(display, "Turn on security?", 12 + yOffset, 1);
  } else {
    drawCenteredText(display, "Turn off security?", 12 + yOffset, 1);
    drawCenteredText(display, "Are you sure?", 26 + yOffset, 1);
  }

  drawBoxedCenteredText(display, "Yes", 14, 46 + yOffset, 40, 12, (secConfirmSel == 0));
  drawBoxedCenteredText(display, "No",  74, 46 + yOffset, 40, 12, (secConfirmSel == 1));
  display.setTextColor(SSD1306_WHITE);
}
