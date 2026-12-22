// ==============================================================================
// DISCORD — direct-message chat through a Discord bot, ported from the Restwise watch.
//
// REST (bot token) syncs each contact's DM history into /dc_<userId>.log on LittleFS; a
// background task sends messages and polls while a chat is open. A gateway websocket
// pushes new-message events, and only runs while the Discord app is open.
// The bot token lives in discord_config.h (gitignored); see discord_config.example.h.
// ==============================================================================

// Network tasks run below the UI's priority (1): the screen and buttons always pre-empt them, and
// they only get CPU in the gaps (e.g. while a display transfer is in flight).
const UBaseType_t PRIO_BACKGROUND = 0;

/* ---------------------------- Contacts ---------------------------- */
const int DC_MAX_CONTACTS = 20;
const int DC_NAME_MAX = 11;                // names must be under 12 characters
const int DC_ID_MIN = 17, DC_ID_MAX = 20;  // Discord snowflake IDs are 17-20 digits
const char* const DC_CONTACTS_FILE = "/dc_contacts.txt";

struct DcContact {
  char name[DC_NAME_MAX + 1];
  char userId[DC_ID_MAX + 1];
  char dmId[DC_ID_MAX + 1];       // DM channel with the bot, filled in once first opened
  char lastMsgId[DC_ID_MAX + 1];  // newest message already stored locally (= seen in the app)
  char ackMsgId[DC_ID_MAX + 1];   // newest message whose notification was acknowledged (or timed out)
};
DcContact dcContacts[DC_MAX_CONTACTS];
int dcContactCount = 0;

int dcCursor = 0;       // list: -1 back, 0 "+ Contact", 1.. = contacts
int dcFormCursor = 0;   // add form: -1 back, 0 name, 1 id, 2 save
int dcEditField = 0;    // which field the shared keyboard is currently editing
int dcDeleteIdx = 0;
int dcDeleteCursor = 1; // 0 YES, 1 NO
String dcNewName = "", dcNewId = "";
String dcFormError = "";
unsigned long dcFormErrorAt = 0;

// One line per contact: name|userId|dmId|lastMsgId|ackMsgId   (older files have no ackMsgId: that's fine)
void dcLoadContacts() {
  dcContactCount = 0;
  File f = LittleFS.open(DC_CONTACTS_FILE, "r");
  if (!f) return;
  while (f.available() && dcContactCount < DC_MAX_CONTACTS) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (line.length() == 0) continue;
    String parts[5];
    int n = 0, start = 0;
    while (n < 5) {
      int bar = line.indexOf('|', start);
      if (bar < 0) { parts[n++] = line.substring(start); break; }
      parts[n++] = line.substring(start, bar);
      start = bar + 1;
    }
    if (n < 2 || parts[0].length() == 0 || parts[1].length() == 0) continue;
    DcContact &c = dcContacts[dcContactCount++];
    strlcpy(c.name, parts[0].c_str(), sizeof(c.name));
    strlcpy(c.userId, parts[1].c_str(), sizeof(c.userId));
    strlcpy(c.dmId, n > 2 ? parts[2].c_str() : "", sizeof(c.dmId));
    strlcpy(c.lastMsgId, n > 3 ? parts[3].c_str() : "", sizeof(c.lastMsgId));
    strlcpy(c.ackMsgId, n > 4 ? parts[4].c_str() : "", sizeof(c.ackMsgId));
  }
  f.close();
}

void dcSaveContacts() {
  File f = LittleFS.open(DC_CONTACTS_FILE, "w");
  if (!f) return;
  for (int i = 0; i < dcContactCount; i++) {
    f.printf("%s|%s|%s|%s|%s\n", dcContacts[i].name, dcContacts[i].userId, dcContacts[i].dmId,
             dcContacts[i].lastMsgId, dcContacts[i].ackMsgId);
  }
  f.close();
}

// Returns "" on success, otherwise a short message to show on the form.
String dcAddContact(const String &nameIn, const String &idIn) {
  String name = nameIn; name.trim();
  String id = idIn;     id.trim();
  if (name.length() == 0) return "Enter a name";
  if ((int)name.length() > DC_NAME_MAX) return "Name too long";
  if ((int)id.length() < DC_ID_MIN || (int)id.length() > DC_ID_MAX) return "ID: 17-20 digits";
  for (int i = 0; i < (int)id.length(); i++) if (id[i] < '0' || id[i] > '9') return "ID: digits only";
  if (dcContactCount >= DC_MAX_CONTACTS) return "Contact list full";
  for (int i = 0; i < dcContactCount; i++) {
    if (name.equalsIgnoreCase(dcContacts[i].name)) return "Name already used";
    if (id == dcContacts[i].userId) return "ID already saved";
  }
  DcContact &c = dcContacts[dcContactCount++];
  strlcpy(c.name, name.c_str(), sizeof(c.name));
  strlcpy(c.userId, id.c_str(), sizeof(c.userId));
  c.dmId[0] = 0;
  c.lastMsgId[0] = 0;
  c.ackMsgId[0] = 0;
  dcSaveContacts();
  return "";
}

void dcDeleteContact(int idx) {
  if (idx < 0 || idx >= dcContactCount) return;
  LittleFS.remove(String("/dc_") + dcContacts[idx].userId + ".log"); // that contact's stored chat, if any
  for (int i = idx; i < dcContactCount - 1; i++) dcContacts[i] = dcContacts[i + 1];
  dcContactCount--;
  dcSaveContacts();
}

// The shared on-screen keyboard edits one form field at a time. IDs start in symbol mode because
// that's the layout with a 0 key.
void dcOpenKeyboard(int field) {
  dcEditField = field;
  kbInputBuffer = (field == 0) ? dcNewName : dcNewId;
  kbTextCursor = kbInputBuffer.length();
  kbScrollOffset = 0;
  if (field == 0) {
    kbSetStartMode();                                    // names: first letter capitalised
  } else {
    kbShiftOnce = false;
    currentKBMode = KB_SYMBOL;                           // IDs: the layout that has a 0 key
  }
  kbCursorRow = 0; kbCursorCol = 0;
  kbReturnScreen = SCREEN_DISCORD_ADD;
  currentScreen = SCREEN_WIFI_KEYBOARD;
}

void drawDiscordNoWifi(int yOffset) {
  drawHeader(yOffset, "Discord", false);
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText(display, "WiFi is Off!", 24 + yOffset, 1);
  drawBoxedCenteredText(display, "OK", 44, 40 + yOffset, 40, 16, true);
}

void drawDiscordList(int yOffset) {
  drawHeader(yOffset, "Discord", dcCursor == -1);
  drawDiscordStatusDot(yOffset);
  display.setTextSize(1);

  int total = 1 + dcContactCount; // row 0 is "+ Contact"
  int sel = (dcCursor < 0) ? 0 : dcCursor;
  int startIdx = (sel < 4) ? 0 : sel - 3;
  int endIdx = min(startIdx + 4, total);

  for (int i = startIdx; i < endIdx; i++) {
    int y = 16 + (i - startIdx) * 12 + yOffset;
    bool selected = (i == dcCursor);
    if (selected) {
      display.fillRect(0, y - 1, 128, 12, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }
    display.setCursor(4, y);
    display.print(i == 0 ? "+ Contact" : dcContacts[i - 1].name);
    if (selected && i > 0) {
      display.setCursor(94, y);
      display.print("R:del");
    }
  }
  display.setTextColor(SSD1306_WHITE);
}

void drawDiscordAdd(int yOffset) {
  drawHeader(yOffset, "New Contact", dcFormCursor == -1);
  display.setTextSize(1);

  for (int r = 0; r < 2; r++) {
    int y = 18 + r * 13 + yOffset;
    bool selected = (dcFormCursor == r);
    if (selected) {
      display.fillRect(0, y - 1, 128, 12, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }
    String val = (r == 0) ? dcNewName : dcNewId;
    if (r == 1 && val.length() > 14) val = val.substring(0, 5) + ".." + val.substring(val.length() - 7);
    if (val.length() == 0) val = "-";
    display.setCursor(4, y);
    display.print(r == 0 ? "Name: " : "ID: ");
    display.print(val);
  }
  display.setTextColor(SSD1306_WHITE);

  if (dcFormError.length() > 0 && millis() - dcFormErrorAt > 2000) dcFormError = "";
  if (dcFormError.length() > 0) drawCenteredText(display, dcFormError, 42 + yOffset, 1);

  drawBoxedCenteredText(display, "SAVE", 34, 50 + yOffset, 60, 13, (dcFormCursor == 2));
}

void drawDiscordDelete(int yOffset) {
  drawHeader(yOffset, "Discord", false);
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText(display, "Delete contact?", 18 + yOffset, 1);
  String quoted = String("\"") + (dcDeleteIdx < dcContactCount ? dcContacts[dcDeleteIdx].name : "") + "\"";
  drawCenteredText(display, quoted, 30 + yOffset, 1);
  drawBoxedCenteredText(display, "YES", 14, 48 + yOffset, 40, 13, (dcDeleteCursor == 0));
  drawBoxedCenteredText(display, "NO",  74, 48 + yOffset, 40, 13, (dcDeleteCursor == 1));
}

/* ---------------------------- Discord chat ---------------------------- */
// REST only for now: history is synced into /dc_<userId>.log on LittleFS, and a background task
// sends messages and polls for new ones while the chat is open. One log line per message:
//   <M|T><messageId>|<text>     (M = from the bot/"You", T = from the contact)
const char* const DC_API = "https://discord.com/api/v10";
const int DC_PAGE = 25;               // messages per history request (the reply is held in RAM)
const int DC_KEEP = 500;              // newest messages indexed and shown per contact
const int DC_TEXT_MAX = 400;          // longer messages are cut when stored
const int DC_SEND_MAX = 200;
const int DC_WRAP = 20;               // characters per transcript row, same as the AI chat
const unsigned long DC_POLL_MS = 4000;

enum DcUiState { DCUI_FETCH = 0, DCUI_READY = 1, DCUI_ERR = 2 };
enum DcDone { DCD_NONE = 0, DCD_OPEN_OK, DCD_OPEN_ERR, DCD_SEND_OK, DCD_SEND_ERR, DCD_POLL_NEW };

int dcChatIdx = -1;
volatile int dcUiState = DCUI_FETCH;
volatile int dcOpDone = DCD_NONE;
volatile bool dcCmdOpen = false, dcSendPending = false, dcChatActive = false, dcAbort = false, dcBusy = false;
volatile int dcFetchCount = 0;
volatile uint32_t dcGen = 0;          // bumped on every open/leave so a stale task result is ignored
bool dcSending = false, dcTaskStarted = false, dcScrollMode = false;
String dcSendText = "", dcOpErr = "", dcInputText = "", dcBanner = "";
unsigned long dcBannerAt = 0;
int dcFocus = 1;                      // -1 back, 0 transcript, 1 input box, 2 SEND
int dcScroll = 0, dcErrCursor = 0;

uint32_t dcMsgOff[DC_KEEP];           // byte offset of each message's text in the log
uint16_t dcMsgLen[DC_KEEP];
uint8_t  dcMsgRows[DC_KEEP];          // wrapped rows, label included
bool     dcMsgMine[DC_KEEP];
int dcMsgCount = 0, dcTotalRows = 0;

// The gateway (a WebSocket to Discord) is what makes the bot show as online and pushes new-message events.
// It comes up as soon as WiFi and internet do, stays up, and only stops for pairing with a receiver.
volatile bool dcGwWanted = false, dcGwConnected = false, dcGwStop = false, dcGwActive = false;
volatile bool dcGwPaused = false;      // set by dcGatewayPause(); clears itself once WiFi is really down
volatile bool dcPollNow = false;       // set by the gateway when a message arrives in the open chat
volatile int dcPresenceWanted = 1;     // always "online": nothing is sent after login except heartbeats
volatile int dcPresenceSent = -1;      // 1 once logged in as online, -1 while disconnected (drives the status dot)
bool dcGwTaskStarted = false;
unsigned long dcGwNotBefore = 0;

// New-message hand-off. The network tasks (gateway = live messages, REST task = messages missed while
// offline) only record WHO wrote and WHICH message (user id + message id); the UI thread (dcNotifyTick)
// looks the contact up, so the contact table is never read from two threads at once. Two producers, so
// the queue is guarded by a spinlock.
const int DC_NQ = 24;
struct DcIncoming { char uid[DC_ID_MAX + 1]; char mid[DC_ID_MAX + 1]; };
DcIncoming dcNotifyQ[DC_NQ];
volatile int dcNotifyHead = 0, dcNotifyTail = 0;
portMUX_TYPE dcNqMux = portMUX_INITIALIZER_UNLOCKED;

void dcNotifyPush(const char* uid, const char* mid) {
  portENTER_CRITICAL(&dcNqMux);
  int h = dcNotifyHead;
  int next = (h + 1) % DC_NQ;
  if (next != dcNotifyTail) {                      // full: drop; the app still shows the message, and the next catch-up finds it
    strlcpy(dcNotifyQ[h].uid, uid, sizeof(dcNotifyQ[h].uid));
    strlcpy(dcNotifyQ[h].mid, mid, sizeof(dcNotifyQ[h].mid));
    dcNotifyHead = next;
  }
  portEXIT_CRITICAL(&dcNqMux);
}

// Set when the gateway has just logged in from scratch: the REST task then checks each contact's DM for
// anything newer than what was seen/acknowledged (messages sent while the transmitter was off or offline).
volatile int dcCatchupIdx = -1;                    // next contact to check, -1 = idle
unsigned long dcCatchupNotBefore = 0;

int dcGateIdx = -1;   // contact to open once the PIN gate (Security.ino) is passed; -1 = just go to the Apps menu

// Cache of the rows currently on screen, so drawing doesn't re-read the log file from flash every frame.
const int DC_VIEW_ROWS = 5;
String dcViewRow[DC_VIEW_ROWS];
int dcViewR0 = -1;
uint32_t dcViewGen = 0, dcIndexGen = 0;
bool dcViewSending = false;

String dcMsgPath(int idx) { return String("/dc_") + dcContacts[idx].userId + ".log"; }

String dcLabel(bool mine) { return (mine ? String("You") : String(dcContacts[dcChatIdx].name)) + ": "; }

// Word-wraps s to DC_WRAP columns exactly like the AI chat does. starts/lens may be null to just count.
int dcWrapRows(const String &s, int *starts, int *lens, int maxRows) {
  int rows = 0, i = 0, L = s.length();
  while (i < L) {
    int take = min(DC_WRAP, L - i);
    if (take == DC_WRAP && (i + take) < L) {
      int brk = -1;
      for (int k = take - 1; k > 0; k--) if (s[i + k] == ' ') { brk = k; break; }
      if (brk > 0) take = brk;
    }
    if (starts && rows < maxRows) { starts[rows] = i; lens[rows] = take; }
    rows++;
    i += take;
    while (i < L && s[i] == ' ') i++;
  }
  return rows;
}

// Keeps only the newest DC_KEEP lines once a log has grown well past that.
void dcCompactLog(int idx, int totalLines) {
  String path = dcMsgPath(idx), tmp = "/dc_tmp.log";
  File in = LittleFS.open(path, "r");
  if (!in) return;
  File out = LittleFS.open(tmp, "w");
  if (!out) { in.close(); return; }
  int skip = totalLines - DC_KEEP, n = 0;
  while (in.available()) {
    String line = in.readStringUntil('\n');
    if (line.length() < 4) continue;
    if (n++ < skip) continue;
    out.print(line);
    out.print('\n');
  }
  in.close();
  out.close();
  LittleFS.remove(path);
  LittleFS.rename(tmp, path);
}

int dcScanLog() {
  dcMsgCount = 0;
  int lines = 0;
  File f = LittleFS.open(dcMsgPath(dcChatIdx), "r");
  if (!f) return 0;
  while (f.available()) {
    uint32_t lineStart = f.position();
    String line = f.readStringUntil('\n');
    int bar = line.indexOf('|');
    if (line.length() < 4 || bar < 0) continue;
    lines++;
    if (dcMsgCount == DC_KEEP) {
      memmove(dcMsgOff, dcMsgOff + 1, (DC_KEEP - 1) * sizeof(dcMsgOff[0]));
      memmove(dcMsgLen, dcMsgLen + 1, (DC_KEEP - 1) * sizeof(dcMsgLen[0]));
      memmove(dcMsgRows, dcMsgRows + 1, (DC_KEEP - 1) * sizeof(dcMsgRows[0]));
      memmove(dcMsgMine, dcMsgMine + 1, (DC_KEEP - 1) * sizeof(dcMsgMine[0]));
      dcMsgCount--;
    }
    String text = line.substring(bar + 1);
    bool mine = (line[0] == 'M');
    int rows = dcWrapRows(dcLabel(mine) + text, nullptr, nullptr, 0);
    dcMsgOff[dcMsgCount] = lineStart + bar + 1;
    dcMsgLen[dcMsgCount] = text.length();
    dcMsgRows[dcMsgCount] = (uint8_t)min(rows, 255);
    dcMsgMine[dcMsgCount] = mine;
    dcMsgCount++;
  }
  f.close();
  dcTotalRows = 0;
  for (int i = 0; i < dcMsgCount; i++) dcTotalRows += dcMsgRows[i];
  return lines;
}

void dcLoadIndex() {
  int lines = dcScanLog();
  if (lines > DC_KEEP * 2) {
    dcCompactLog(dcChatIdx, lines);
    dcScanLog();
  }
  dcIndexGen++;
}

String dcReadText(File &f, int i) {
  char buf[DC_TEXT_MAX + 1];
  int len = min((int)dcMsgLen[i], DC_TEXT_MAX);
  f.seek(dcMsgOff[i]);
  size_t n = f.readBytes(buf, len);
  buf[n] = 0;
  return String(buf);
}

// TLS verification needs a real date (a 1970 clock fails the handshake with "certificate not yet
// valid"). This board has no RTC, so the clock comes from SNTP over the WiFi link. Only ever called
// from the network tasks, where waiting a few seconds is harmless.
bool dcEnsureClock() {
  const time_t VALID_AFTER = 1735689600; // 2025-01-01
  if (time(nullptr) > VALID_AFTER) return true;
  ntpConfigureTime();
  ntpSyncNow();   // direct query to the trusted servers: normally done in well under a second
  for (int i = 0; i < 30 && time(nullptr) <= VALID_AFTER; i++) vTaskDelay(pdMS_TO_TICKS(100));
  return time(nullptr) > VALID_AFTER;
}

bool dcIdGreater(const char* a, const char* b) {
  size_t la = strlen(a), lb = strlen(b);
  if (la != lb) return la > lb;
  return strcmp(a, b) > 0;
}

String dcErrorText(int code, const String &resp) {
  JsonDocument d;
  int jc = 0;
  String msg = "";
  if (!deserializeJson(d, resp)) {
    jc = d["code"] | 0;
    msg = String(d["message"] | "");
  }
  // 50007 is the older code for this, 50278 the newer, more specific one ("no mutual guilds").
  if (jc == 50007 || jc == 50278) return "Watch: You and the user need a common server :)";
  if (code == 401) return "Bad bot token (401)";
  if (jc == 10013 || jc == 10003 || code == 404) return "Unknown user ID";
  if (jc == 50001 || jc == 50013) return "Discord says: no access";
  if (code == 429) return "Rate limited, try again soon";
  if (code <= 0) return "Can't reach Discord. WiFi or clock?";
  if (msg.length() > 0) { // a code we have no wording for: show Discord's own explanation
    String s = aiToAscii(String("Discord ") + code + ": " + msg);
    return s.length() > 80 ? s.substring(0, 80) : s;
  }
  return String("Discord error ") + code;
}

// One REST call on the task's persistent TLS connection (kept alive between calls). Retries once
// after a 429 if Discord says how long to wait.
int dcHttp(const char* method, const String &path, const String &body, String &resp) {
  static WiFiClientSecure client;
  static bool ready = false;
  if (!ready) {
    client.setCACert(DISCORD_ROOT_CAS);
    client.setTimeout(15000);
    ready = true;
  }
  for (int attempt = 0; attempt < 2; attempt++) {
    if (WiFi.status() != WL_CONNECTED) return -100;
    HTTPClient http;
    http.setConnectTimeout(10000);
    http.setTimeout(15000);
    if (!http.begin(client, String(DC_API) + path)) return -101;
    http.addHeader("Authorization", String("Bot ") + DISCORD_BOT_TOKEN);
    http.addHeader("User-Agent", "DiscordBot (https://github.com/periashutosh-prog/All-In-One-Transmitter, 1.0)");
    http.addHeader("Content-Type", "application/json");
    int code = (method[0] == 'P') ? http.POST(body) : http.GET();
    resp = (code > 0) ? http.getString() : String();
    http.end();
    if (code >= 400) Serial.printf("[DC] HTTP %d %s -> %.160s\n", code, path.c_str(), resp.c_str());
    if (code != 429) {
      if (code < 0) {
        char err[100];
        client.lastError(err, sizeof(err));
        Serial.printf("[DC] request failed: %d %s\n", code, err);
        client.stop();
      }
      return code;
    }
    JsonDocument d;
    float wait = 1.0f;
    if (!deserializeJson(d, resp)) wait = d["retry_after"] | 1.0f;
    vTaskDelay(pdMS_TO_TICKS((int)constrain(wait * 1000.0f, 200.0f, 6000.0f)));
  }
  return 429;
}

// Pulls every message after lastMsgId (from the very start if there is none) into the log, oldest
// first. Returns how many were added, or -1 on failure.
int dcSyncHistory(int idx, bool reportErr) {
  String after = dcContacts[idx].lastMsgId[0] ? String(dcContacts[idx].lastMsgId) : String("0");
  int added = 0;
  for (;;) {
    if (dcAbort) return -1;
    String resp;
    int code = dcHttp("GET", String("/channels/") + dcContacts[idx].dmId + "/messages?limit=" + DC_PAGE + "&after=" + after, "", resp);
    if (code != 200) {
      if (reportErr) dcOpErr = dcErrorText(code, resp);
      return -1;
    }

    JsonDocument filter;
    filter[0]["id"] = true;
    filter[0]["content"] = true;
    filter[0]["author"]["id"] = true;
    JsonDocument doc;
    if (deserializeJson(doc, resp, DeserializationOption::Filter(filter))) {
      if (reportErr) dcOpErr = "Bad reply from Discord";
      return -1;
    }
    JsonArray arr = doc.as<JsonArray>();
    int n = min((int)arr.size(), DC_PAGE);
    if (n == 0) break;

    // Pages are not guaranteed to arrive in one order, so sort by message ID (oldest first).
    int ord[DC_PAGE];
    for (int i = 0; i < n; i++) ord[i] = i;
    for (int a = 1; a < n; a++) {
      int key = ord[a], b = a - 1;
      while (b >= 0 && dcIdGreater(arr[ord[b]]["id"] | "", arr[key]["id"] | "")) { ord[b + 1] = ord[b]; b--; }
      ord[b + 1] = key;
    }

    File f = LittleFS.open(dcMsgPath(idx), "a");
    if (!f) {
      if (reportErr) dcOpErr = "Storage error";
      return -1;
    }
    for (int k = 0; k < n; k++) {
      JsonObject m = arr[ord[k]];
      const char* id = m["id"] | "";
      const char* content = m["content"] | "";
      const char* author = m["author"]["id"] | "";
      bool mine = strcmp(author, dcContacts[idx].userId) != 0;
      String text = aiToAscii(String(content));
      if (text.length() == 0) text = "[attachment]";
      if ((int)text.length() > DC_TEXT_MAX) text = text.substring(0, DC_TEXT_MAX);
      f.print(mine ? "M" : "T");
      f.print(id);
      f.print('|');
      f.print(text);
      f.print('\n');
      if (k == n - 1) {
        strlcpy(dcContacts[idx].lastMsgId, id, sizeof(dcContacts[idx].lastMsgId));
        after = String(id);
      }
    }
    f.close();
    added += n;
    dcFetchCount = added;
    dcSaveContacts();
    if (n < DC_PAGE) break;
    vTaskDelay(pdMS_TO_TICKS(120));
  }
  return added;
}

void dcRunOpen() {
  int idx = dcChatIdx;
  uint32_t gen = dcGen;
  dcOpErr = "";
  int done = DCD_OPEN_ERR;

  if (!dcEnsureClock()) {
    dcOpErr = "Clock not synced. Is the internet up?";
    if (gen == dcGen) dcOpDone = done;
    return;
  }

  bool haveDm = dcContacts[idx].dmId[0] != 0;
  if (!haveDm) {
    String resp;
    String body = String("{\"recipient_id\":\"") + dcContacts[idx].userId + "\"}";
    int code = dcHttp("POST", "/users/@me/channels", body, resp);
    if (code == 200) {
      JsonDocument d;
      if (!deserializeJson(d, resp) && d["id"].is<const char*>()) {
        strlcpy(dcContacts[idx].dmId, d["id"], sizeof(dcContacts[idx].dmId));
        dcSaveContacts();
        haveDm = true;
      } else {
        dcOpErr = "Bad reply from Discord";
      }
    } else {
      dcOpErr = dcErrorText(code, resp);
    }
  }
  if (haveDm && dcSyncHistory(idx, true) >= 0) done = DCD_OPEN_OK;

  if (gen == dcGen) dcOpDone = done;
}

void dcRunSend() {
  int idx = dcChatIdx;
  uint32_t gen = dcGen;
  String body;
  {
    JsonDocument d;
    d["content"] = dcSendText;
    serializeJson(d, body);
  }
  String resp;
  int code = dcHttp("POST", String("/channels/") + dcContacts[idx].dmId + "/messages", body, resp);
  int done;
  if (code == 200 || code == 201) {
    // Re-sync instead of appending our own copy: anything the contact said in the meantime lands
    // first, in order, and lastMsgId can never skip past a message we haven't stored.
    dcSyncHistory(idx, false);
    done = DCD_SEND_OK;
  } else {
    dcOpErr = dcErrorText(code, resp);
    done = DCD_SEND_ERR;
  }
  if (gen == dcGen) dcOpDone = done;
}

void dcRunPoll() {
  int idx = dcChatIdx;
  uint32_t gen = dcGen;
  if (dcSyncHistory(idx, false) > 0 && gen == dcGen) dcOpDone = DCD_POLL_NEW;
}

// The newest message this contact has that the user is already up to date with: either seen in the app
// (lastMsgId) or acknowledged on a pop-up (ackMsgId), whichever is newer. Anything past it is "unread".
const char* dcWatermark(int idx) {
  const DcContact &c = dcContacts[idx];
  return dcIdGreater(c.ackMsgId, c.lastMsgId) ? c.ackMsgId : c.lastMsgId;
}

// Checks one contact's DM for messages (from them) newer than the watermark and queues each for a
// notification. Runs in the REST task, one contact per pass, so opening a chat never waits behind it.
void dcRunCatchupOne() {
  int idx = dcCatchupIdx;
  if (idx < 0) return;
  dcCatchupIdx = (idx + 1 < dcContactCount) ? idx + 1 : -1;
  if (idx >= dcContactCount) return;
  if (!dcContacts[idx].dmId[0]) return;                         // never opened: no chat to compare with
  String after = dcWatermark(idx);
  if (after.length() == 0) return;                              // nothing stored yet, so no "last seen" to compare against
  String resp;
  int code = dcHttp("GET", String("/channels/") + dcContacts[idx].dmId + "/messages?limit=10&after=" + after, "", resp);
  if (code != 200) { Serial.printf("[DC] catch-up %d failed (%d)\n", idx, code); return; }

  JsonDocument filter;
  filter[0]["id"] = true;
  filter[0]["author"]["id"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, resp, DeserializationOption::Filter(filter))) return;
  JsonArray arr = doc.as<JsonArray>();
  // Oldest first, so each message pops up / rings in the order it was sent.
  int n = min((int)arr.size(), 10);
  int ord[10];
  for (int i = 0; i < n; i++) ord[i] = i;
  for (int a = 1; a < n; a++) {
    int key = ord[a], b = a - 1;
    while (b >= 0 && dcIdGreater(arr[ord[b]]["id"] | "", arr[key]["id"] | "")) { ord[b + 1] = ord[b]; b--; }
    ord[b + 1] = key;
  }
  int found = 0;
  for (int k = 0; k < n; k++) {
    const char* id = arr[ord[k]]["id"] | "";
    const char* au = arr[ord[k]]["author"]["id"] | "";
    if (id[0] && !strcmp(au, dcContacts[idx].userId)) { dcNotifyPush(au, id); found++; }
  }
  Serial.printf("[DC] catch-up %s: %d unread\n", dcContacts[idx].name, found);
}

void dcTask(void *p) {
  unsigned long lastPoll = 0;
  for (;;) {
    // The TLS handshake is a second or two of solid CPU: never start one mid-slide.
    if (dcCmdOpen && !isAnimating) {
      dcCmdOpen = false;
      dcBusy = true;
      dcRunOpen();
      dcBusy = false;
      lastPoll = millis();
    } else if (dcSendPending) {
      dcSendPending = false;
      dcBusy = true;
      dcRunSend();
      dcBusy = false;
      lastPoll = millis();
    } else if (dcChatActive && dcUiState == DCUI_READY &&
               (dcPollNow || millis() - lastPoll > (dcGwConnected ? 30000UL : DC_POLL_MS))) {
      // With the gateway up, polling is only a safety net; a pushed message sets dcPollNow instead.
      dcPollNow = false;
      dcRunPoll();
      lastPoll = millis();
    } else if (dcCatchupIdx >= 0 && !isAnimating && WiFi.status() == WL_CONNECTED &&
               (int32_t)(millis() - dcCatchupNotBefore) >= 0) {
      dcRunCatchupOne();                      // deliberately not marked dcBusy: it must not hold the display awake
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void dcEnsureTask() {
  if (dcTaskStarted) return;
  dcTaskStarted = true;
  // Priority 0 (below the UI's 1): the screen and buttons always pre-empt network work, which only
  // runs in the gaps (e.g. while the display transfer is in flight). Big stack for TLS + JSON.
  xTaskCreate(dcTask, "Discord", 14336, NULL, PRIO_BACKGROUND, NULL);
}

void dcStartOpen() {
  dcGen++;
  dcOpDone = DCD_NONE;
  dcUiState = DCUI_FETCH;
  dcFetchCount = 0;
  dcOpErr = "";
  dcAbort = false;
  dcChatActive = true;
  dcCmdOpen = true;
  dcEnsureTask();
}

void dcOpenChat(int contactIdx) {
  dcChatIdx = contactIdx;
  dcInputText = ""; dcBanner = ""; dcSending = false;
  dcFocus = 1; dcScroll = 0; dcScrollMode = false; dcErrCursor = 0;
  dcMsgCount = 0; dcTotalRows = 0; dcViewR0 = -1;
  dcStartOpen();
  startAnimation(SCREEN_DISCORD_CHAT, -64);
}

void dcLeaveChat() {
  dcChatActive = false;
  dcAbort = true;
  dcGen++;
  dcSending = false;
  startAnimation(SCREEN_DISCORD_LIST, 64);
}

void dcSendMessage() {
  if (dcSending || dcSendPending || dcInputText.length() == 0) return;
  dcSendText = dcInputText;
  dcInputText = "";
  dcFocus = 1;
  dcSending = true;
  dcSendPending = true;
}

bool dcChatVisible() {
  return currentScreen == SCREEN_DISCORD_CHAT || dcNotifyCoversChat() ||
         (currentScreen == SCREEN_WIFI_KEYBOARD && kbReturnScreen == SCREEN_DISCORD_CHAT) ||
         (isAnimating && animNextScreen == SCREEN_DISCORD_CHAT);
}

// Called every loop tick on the UI thread: applies whatever the network task finished.
void dcUpdate() {
  // Bring the gateway up as soon as WiFi and internet are both there, wherever you are in the UI,
  // and keep it up: once wanted, the task reconnects by itself. Only pairing with a receiver stops it
  // (dcGatewayPause), and it resumes on its own when WiFi returns.
  // Not gated on the connectivity pinger alone: it needs one particular test URL to answer, and some networks
  // block those while Discord works fine. After 8 s of WiFi the gateway just tries (it retries by itself).
  static unsigned long wifiUpSince = 0;
  if (WiFi.status() == WL_CONNECTED) { if (!wifiUpSince) wifiUpSince = millis(); } else wifiUpSince = 0;
  if (!dcGwWanted && wifiUpSince && (internetOK || millis() - wifiUpSince > 8000)) dcGatewayRequest();

  // Waking from a blank lands on the watchface -- stop polling for a chat nobody is looking at.
  if (dcChatActive && !dcChatVisible()) { dcChatActive = false; dcAbort = true; dcGen++; dcSending = false; }

  int d = dcOpDone;
  if (d == DCD_NONE) return;
  dcOpDone = DCD_NONE;
  int maxScroll;
  switch (d) {
    case DCD_OPEN_OK:
      dcLoadIndex();
      dcScroll = 100000; // clamped to the newest message when drawn
      dcUiState = DCUI_READY;
      lastActivityTime = millis();
      break;
    case DCD_OPEN_ERR:
      dcErrCursor = 0;
      dcUiState = DCUI_ERR;
      lastActivityTime = millis();
      break;
    case DCD_SEND_OK:
      dcSending = false;
      dcLoadIndex();
      dcScroll = 100000;
      lastActivityTime = millis();
      break;
    case DCD_SEND_ERR:
      dcSending = false;
      dcInputText = dcSendText; // give the text back so it isn't lost
      dcFocus = 2;
      dcBanner = dcOpErr;
      dcBannerAt = millis();
      lastActivityTime = millis();
      break;
    case DCD_POLL_NEW:
      maxScroll = max(0, dcTotalRows * AI_LINE_H - AI_VIEW_H);
      if (dcScroll >= maxScroll - 1) dcScroll = 100000; // was at the bottom: follow new messages
      dcLoadIndex();
      break;
  }
}

void dcHandleButtons() {
  if (dcUiState == DCUI_FETCH) {
    if (buttonJustPressed[4] || buttonJustPressed[2]) dcLeaveChat(); // cancel
    return;
  }
  if (dcUiState == DCUI_ERR) {
    if (buttonJustPressed[2]) dcErrCursor = 0;
    if (buttonJustPressed[3]) dcErrCursor = 1;
    if (buttonJustPressed[4]) {
      if (dcErrCursor == 1) dcStartOpen();
      else dcLeaveChat();
    }
    return;
  }

  if (dcScrollMode) {
    if (buttonJustPressed[0]) dcScroll -= AI_LINE_H;
    if (buttonJustPressed[1]) dcScroll += AI_LINE_H;
    if (dcScroll < 0) dcScroll = 0;
    if (buttonJustPressed[4]) dcScrollMode = false;
  } else {
    if (buttonJustPressed[0]) { if (dcFocus > -1) dcFocus--; }
    if (buttonJustPressed[1]) { if (dcFocus < 2) dcFocus++; }
    if (buttonJustPressed[2]) { if (dcFocus == 2) dcFocus = 1; else if (dcFocus == 1) dcFocus = -1; }
    if (buttonJustPressed[3]) { if (dcFocus == 1) dcFocus = 2; }
    if (buttonJustPressed[4]) {
      if (dcFocus == -1) {
        dcLeaveChat();
      } else if (dcFocus == 0) {
        dcScrollMode = true;
      } else if (dcFocus == 1) {
        kbInputBuffer = dcInputText;
        kbTextCursor = kbInputBuffer.length();
        kbScrollOffset = 0;
        kbSetStartMode();
        kbCursorRow = 0; kbCursorCol = 0;
        kbReturnScreen = SCREEN_DISCORD_CHAT;
        currentScreen = SCREEN_WIFI_KEYBOARD;
      } else if (dcFocus == 2) {
        dcSendMessage();
      }
    }
  }
}

/* ---- Discord gateway (WebSocket) ---- */
// Connects as soon as WiFi and internet are up (dcUpdate) and then stays connected; pairing with a
// receiver stops it (dcGatewayPause). After login it sends nothing but the heartbeats Discord's protocol
// requires to keep the socket alive: no presence updates, no messages, no polling. Intents are DM-only
// (4096), which keeps Discord's login payload tiny -- full guild data would overflow the RAM.
WebSocketsClient dcWs;
uint32_t dcGwHbInterval = 41250, dcGwNextHb = 0, dcGwRetryAt = 0, dcGwBackoff = 5000;
long dcGwSeq = -1;
bool dcGwIdentified = false, dcGwAckOk = true;
char dcGwSession[48] = "";   // session id from READY: lets a dropped connection RESUME and have missed messages replayed

void dcGwSendHeartbeat() {
  String s = String("{\"op\":1,\"d\":") + (dcGwSeq >= 0 ? String(dcGwSeq) : String("null")) + "}";
  dcWs.sendTXT(s);
  dcGwAckOk = false;
}


void dcGwIdentify() {
  JsonDocument d;
  d["op"] = 2;
  JsonObject dd = d["d"].to<JsonObject>();
  dd["token"] = DISCORD_BOT_TOKEN;
  dd["intents"] = 4096; // DIRECT_MESSAGES
  JsonObject props = dd["properties"].to<JsonObject>();
  props["os"] = "esp32";
  props["browser"] = "aio-transmitter";
  props["device"] = "aio-transmitter";
  JsonObject pres = dd["presence"].to<JsonObject>();
  pres["status"] = dcPresenceWanted ? "online" : "idle";
  pres["afk"] = !dcPresenceWanted;
  pres["since"] = nullptr;
  pres["activities"].to<JsonArray>();
  String s;
  serializeJson(d, s);
  dcWs.sendTXT(s);
  dcPresenceSent = dcPresenceWanted;
  dcGwIdentified = true;
}

// Reconnect after a drop: ask Discord to replay what happened meanwhile instead of starting fresh.
void dcGwResume() {
  JsonDocument d;
  d["op"] = 6;
  JsonObject dd = d["d"].to<JsonObject>();
  dd["token"] = DISCORD_BOT_TOKEN;
  dd["session_id"] = dcGwSession;
  dd["seq"] = dcGwSeq;
  String s;
  serializeJson(d, s);
  dcWs.sendTXT(s);
  dcGwIdentified = true;
  Serial.printf("[DC] resuming session, seq %ld\n", dcGwSeq);
}

void dcGwHandleFrame(uint8_t *payload, size_t length) {
  JsonDocument filter;
  filter["op"] = true;
  filter["t"] = true;
  filter["s"] = true;
  filter["d"]["heartbeat_interval"] = true;
  filter["d"]["channel_id"] = true;
  filter["d"]["author"]["id"] = true;
  filter["d"]["session_id"] = true;
  filter["d"]["id"] = true;
  JsonDocument doc;
  if (deserializeJson(doc, payload, length, DeserializationOption::Filter(filter))) return;

  int op = doc["op"] | -1;
  long seq = doc["s"] | -1L;
  if (seq >= 0) dcGwSeq = seq;

  switch (op) {
    case 10: // HELLO: start beating, then log in
      dcGwHbInterval = doc["d"]["heartbeat_interval"] | 41250;
      dcGwNextHb = millis() + (uint32_t)(dcGwHbInterval * (esp_random() % 1000) / 1000.0f);
      dcGwAckOk = true;
      if (dcGwSession[0] && dcGwSeq >= 0) dcGwResume();
      else dcGwIdentify();
      break;
    case 11: // heartbeat acknowledged
      dcGwAckOk = true;
      break;
    case 1:  // server asks for an immediate heartbeat
      dcGwSendHeartbeat();
      break;
    case 7:  // reconnect requested: the session stays valid, so the next connection resumes it
      dcWs.disconnect();
      break;
    case 9:  // invalid session: forget it, the next connection logs in from scratch
      dcGwSession[0] = 0;
      dcGwSeq = -1;
      dcWs.disconnect();
      break;
    case 0: {
      const char* t = doc["t"] | "";
      if (!strcmp(t, "READY")) {
        dcGwConnected = true;
        dcGwBackoff = 5000;
        const char* sid = doc["d"]["session_id"] | "";
        strlcpy(dcGwSession, sid, sizeof(dcGwSession));
        dcCatchupIdx = 0;                       // fresh login: look for anything missed while we were away
        dcCatchupNotBefore = millis() + 2000;
        dcEnsureTask();
        Serial.printf("[DC] gateway ready, free heap %u\n", (unsigned)ESP.getFreeHeap());
      } else if (!strcmp(t, "MESSAGE_CREATE")) {
        const char* ch = doc["d"]["channel_id"] | "";
        if (dcChatActive && dcChatIdx >= 0 && !strcmp(ch, dcContacts[dcChatIdx].dmId)) dcPollNow = true;
        const char* au = doc["d"]["author"]["id"] | "";
        const char* mid = doc["d"]["id"] | "";
        Serial.printf("[DC] message %s from %s\n", mid, au);
        if (au[0] && mid[0]) dcNotifyPush(au, mid);   // the bot's own messages never match a contact, so they're ignored later
      } else if (!strcmp(t, "RESUMED")) {
        dcGwConnected = true;                  // picked the old session back up: anything sent while we were away is replayed
        dcGwBackoff = 5000;
        Serial.println("[DC] gateway resumed");
      }
      break;
    }
  }
}

void dcWsEvent(WStype_t type, uint8_t *payload, size_t length) {
  switch (type) {
    case WStype_CONNECTED:
      dcGwIdentified = false;
      dcGwConnected = false;
      if (!dcGwSession[0]) dcGwSeq = -1;   // with a session, keep the sequence number: RESUME needs it
      Serial.println("[DC] websocket connected");
      break;
    case WStype_DISCONNECTED:
      Serial.printf("[DC] websocket disconnected (%s)\n", dcGwConnected ? "was logged in" : "never logged in");
      dcGwConnected = false;
      dcGwIdentified = false;
      dcPresenceSent = -1;
      // Back off before the library reconnects: every successful login counts against Discord's
      // 1000-per-day limit, so a refusing server must not be hammered.
      dcGwRetryAt = millis() + dcGwBackoff;
      dcGwBackoff = min(dcGwBackoff * 2, (uint32_t)60000);
      break;
    case WStype_TEXT:
      dcGwHandleFrame(payload, length);
      break;
    default:
      break;
  }
}

void dcGwTask(void *p) {
  bool begun = false;
  for (;;) {
    if (dcGwStop) {
      if (begun) {
        dcWs.disconnect(); // sends a close frame, so the bot drops off Discord immediately
        for (int i = 0; i < 20; i++) { dcWs.loop(); vTaskDelay(pdMS_TO_TICKS(10)); }
        begun = false;
      }
      dcGwConnected = false;
      dcPresenceSent = -1;
      dcGwActive = false;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }

    // Pairing with a receiver pauses the gateway (dcGatewayPause) so it can close cleanly while WiFi
    // still exists. The pause ends by itself once WiFi really is down, which is what lets the gateway
    // resume when WiFi comes back.
    bool wifiUp = (WiFi.status() == WL_CONNECTED);
    if (!wifiUp) dcGwPaused = false;

    if (!dcGwWanted || dcGwPaused || !wifiUp) {
      if (begun) {
        dcWs.disconnect(); // then pump the socket so the close frame actually goes out
        for (int i = 0; i < 20; i++) { dcWs.loop(); vTaskDelay(pdMS_TO_TICKS(10)); }
        begun = false;
        dcGwConnected = false;
        dcPresenceSent = -1;
        dcGwActive = false;
      }
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }

    if (!begun) {
      // Same rule as the REST task: no TLS handshake during a slide animation.
      if (isAnimating || millis() < dcGwNotBefore) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
      // Handshake verification needs a real date; if SNTP hasn't answered, wait and try again.
      if (!dcEnsureClock()) { vTaskDelay(pdMS_TO_TICKS(3000)); continue; }
      dcWs.onEvent(dcWsEvent);
      dcWs.setReconnectInterval(5000);
      dcWs.beginSslWithCA("gateway.discord.gg", 443, "/?v=10&encoding=json", DISCORD_ROOT_CAS);
      dcGwRetryAt = 0;
      dcGwBackoff = 5000;
      begun = true;
      dcGwActive = true;
    }

    if ((int32_t)(millis() - dcGwRetryAt) >= 0) dcWs.loop();

    if (dcWs.isConnected() && dcGwIdentified) {
      uint32_t now = millis();
      if ((int32_t)(now - dcGwNextHb) >= 0) {
        if (!dcGwAckOk) {
          dcWs.disconnect(); // no reply to the last beat: the connection is dead, start over
        } else {
          dcGwSendHeartbeat();
          dcGwNextHb += dcGwHbInterval;
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// Asks for the gateway. Called from dcUpdate once WiFi and internet are up (and when the Discord app
// opens). Once wanted, the task reconnects by itself for as long as WiFi is there.
void dcGatewayRequest() {
  if (dcGwWanted) return;
  dcGwWanted = true;
  dcGwNotBefore = millis() + 400;
  if (!dcGwTaskStarted) {
    dcGwTaskStarted = true;
    xTaskCreate(dcGwTask, "DiscordGW", 10240, NULL, PRIO_BACKGROUND, NULL);
  }
}

// Called the moment pairing with a receiver starts, just before WiFi is switched off (ESP-NOW needs the
// radio on channel 1). Closes the websocket cleanly while WiFi still exists, so the bot goes offline at
// once instead of timing out. dcGwWanted stays set, so the gateway comes back by itself when WiFi does.
// Blocks the UI for a fraction of a second while the close frame goes out (at most 1.5 s).
void dcGatewayPause() {
  dcGwPaused = true;
  unsigned long t0 = millis();
  while (dcGwActive && millis() - t0 < 1500) delay(10);
}

// Close the connection cleanly before deep sleep so the bot goes offline at once instead of lingering.
void dcGatewayShutdown() {
  if (!dcGwActive) return;
  dcGwStop = true;
  unsigned long t0 = millis();
  while (dcGwActive && millis() - t0 < 1500) delay(10);
}

// Rebuilds the cached on-screen rows starting at transcript row r0.
void dcRebuildView(int r0) {
  for (int i = 0; i < DC_VIEW_ROWS; i++) dcViewRow[i] = "";
  File f;
  bool opened = false;
  int row = 0;
  for (int m = 0; m < dcMsgCount; m++) {
    int rowsM = dcMsgRows[m];
    if (row + rowsM <= r0) { row += rowsM; continue; }
    if (row >= r0 + DC_VIEW_ROWS) break;
    if (!opened) { f = LittleFS.open(dcMsgPath(dcChatIdx), "r"); opened = true; }
    String full = dcLabel(dcMsgMine[m]) + dcReadText(f, m);
    int starts[32], lens[32];
    int n = dcWrapRows(full, starts, lens, 32);
    for (int k = 0; k < n && k < 32; k++) {
      int r = row + k;
      if (r >= r0 && r < r0 + DC_VIEW_ROWS) dcViewRow[r - r0] = full.substring(starts[k], starts[k] + lens[k]);
    }
    row += rowsM;
  }
  if (opened) f.close();
  if (dcSending && row >= r0 && row < r0 + DC_VIEW_ROWS) dcViewRow[row - r0] = "You: sending...";
}

// Small dot at the right of the header: filled = the bot currently shows as online on Discord.
void drawDiscordStatusDot(int yOffset) {
  if (dcGwConnected && dcPresenceSent == 1) display.fillCircle(120, 6 + yOffset, 2, SSD1306_WHITE);
  else display.drawCircle(120, 6 + yOffset, 2, SSD1306_WHITE);
}

void drawDiscordChat(int yOffset) {
  drawHeader(yOffset, dcContacts[dcChatIdx].name, dcFocus == -1 && dcUiState == DCUI_READY);
  drawDiscordStatusDot(yOffset);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setTextWrap(false);

  if (dcUiState == DCUI_FETCH) {
    display.drawRect(14, 22 + yOffset, 100, 30, SSD1306_WHITE);
    if (dcFetchCount > 0) {
      drawCenteredText(display, "Fetching...", 29 + yOffset, 1);
      drawCenteredText(display, String(dcFetchCount) + " messages", 40 + yOffset, 1);
    } else {
      drawCenteredText(display, "Fetching...", 33 + yOffset, 1);
    }
    display.setTextWrap(true);
    return;
  }

  if (dcUiState == DCUI_ERR) {
    int starts[8], lens[8];
    int n = dcWrapRows(dcOpErr, starts, lens, 8);
    for (int k = 0; k < n && k < 4; k++) {
      drawCenteredText(display, dcOpErr.substring(starts[k], starts[k] + lens[k]), 16 + k * 9 + yOffset, 1);
    }
    drawBoxedCenteredText(display, "BACK", 14, 48 + yOffset, 40, 13, (dcErrCursor == 0));
    drawBoxedCenteredText(display, "RETRY", 74, 48 + yOffset, 40, 13, (dcErrCursor == 1));
    display.setTextWrap(true);
    return;
  }

  const int clipTop = 13 + yOffset, clipBot = 49 + yOffset;
  int contentH = dcTotalRows * AI_LINE_H + (dcSending ? AI_LINE_H : 0);
  int maxScroll = max(0, contentH - AI_VIEW_H);
  dcScroll = constrain(dcScroll, 0, maxScroll);

  if (dcMsgCount == 0 && !dcSending) {
    display.setCursor(2, 23 + yOffset);
    display.print("No messages yet.");
  } else {
    int r0 = dcScroll / AI_LINE_H;
    if (r0 != dcViewR0 || dcIndexGen != dcViewGen || dcSending != dcViewSending) {
      dcRebuildView(r0); // the only place that touches flash; runs when the view actually changes
      dcViewR0 = r0;
      dcViewGen = dcIndexGen;
      dcViewSending = dcSending;
    }
    for (int i = 0; i < DC_VIEW_ROWS; i++) {
      int y = AI_VIEW_TOP + yOffset + (r0 + i) * AI_LINE_H - dcScroll;
      if (dcViewRow[i].length() > 0 && y >= clipTop && y + 7 <= clipBot) {
        display.setCursor(2, y);
        display.print(dcViewRow[i]);
      }
    }
  }

  if (maxScroll > 0) {
    int trackH = AI_VIEW_H;
    int thumbH = max(4, (trackH * AI_VIEW_H) / contentH);
    int thumbY = 13 + yOffset + ((trackH - thumbH) * dcScroll) / maxScroll;
    display.drawFastVLine(126, 13 + yOffset, trackH, SSD1306_WHITE);
    display.fillRect(125, thumbY, 3, thumbH, SSD1306_WHITE);
  }

  bool inputSel = (dcFocus == 1);
  if (inputSel) { display.fillRect(0, 49 + yOffset, 94, 14, SSD1306_WHITE); display.setTextColor(SSD1306_BLACK); }
  else          { display.drawRect(0, 49 + yOffset, 94, 14, SSD1306_WHITE); display.setTextColor(SSD1306_WHITE); }
  String shown = dcInputText;
  if (shown.length() == 0) shown = "Type msg...";
  if (shown.length() > 15) shown = shown.substring(shown.length() - 15);
  display.setCursor(3, 53 + yOffset);
  display.print(shown);
  display.setTextColor(SSD1306_WHITE);
  drawBoxedCenteredText(display, "SEND", 96, 49 + yOffset, 32, 14, (dcFocus == 2));

  if (dcFocus == 0) {
    display.drawRect(0, 12 + yOffset, 128, AI_VIEW_H + 1, SSD1306_WHITE);
    if (dcScrollMode) display.drawRect(1, 13 + yOffset, 126, AI_VIEW_H - 1, SSD1306_WHITE);
  }

  if (dcBanner.length() > 0 && millis() - dcBannerAt < 4500) {
    int starts[8], lens[8];
    int n = dcWrapRows(dcBanner, starts, lens, 8);
    int boxH = min(n, 4) * 9 + 5;
    int boxY = 14 + yOffset;
    display.fillRect(2, boxY, 124, boxH, SSD1306_BLACK);
    display.drawRect(2, boxY, 124, boxH, SSD1306_WHITE);
    for (int k = 0; k < n && k < 4; k++) {
      drawCenteredText(display, dcBanner.substring(starts[k], starts[k] + lens[k]), boxY + 3 + k * 9, 1);
    }
  }
  display.setTextWrap(true);
}

/* ---------------------------- Entry points for the main sketch ---------------------------- */
// The main sketch can't see this tab's globals (tabs build after it), so everything it needs is
// reached through these functions.

// The "Discord" entry in the Apps menu. Gates on plain WiFi status, like the AI Chatbot does: the
// connectivity pinger lags a second or two behind a fresh connection, and a failed request already
// shows its own error with a RETRY button.
void dcOpenApp() {
  if (WiFi.status() == WL_CONNECTED) {
    dcGatewayRequest();
    dcLoadContacts();
    dcCursor = 0;
    startAnimation(SCREEN_DISCORD_LIST, -64);
  } else {
    startAnimation(SCREEN_DISCORD_NOWIFI, -64);
  }
}

// True while a network operation is queued or running — keeps the display from sleeping mid-request.
bool dcNetworkBusy() {
  return dcBusy || dcCmdOpen || dcSendPending;
}

void dcNoWifiButtons() {
  if (buttonJustPressed[2] || buttonJustPressed[4]) startAnimation(SCREEN_APPS_MENU, 64);
}

void dcListButtons() {
  if (buttonJustPressed[0]) { if (dcCursor > -1) dcCursor--; }
  if (buttonJustPressed[1]) { if (dcCursor < dcContactCount) dcCursor++; }
  if (buttonJustPressed[3] && dcCursor >= 1) {          // RIGHT on a contact = delete
    dcDeleteIdx = dcCursor - 1;
    dcDeleteCursor = 1;
    startAnimation(SCREEN_DISCORD_DELETE, -64);
  }
  if (buttonJustPressed[4]) {
    if (dcCursor == -1) {
      startAnimation(SCREEN_APPS_MENU, 64);
    } else if (dcCursor == 0) {
      dcNewName = ""; dcNewId = ""; dcFormError = "";
      dcFormCursor = 0;
      startAnimation(SCREEN_DISCORD_ADD, -64);
    } else {
      dcOpenChat(dcCursor - 1);
    }
  }
}

void dcAddButtons() {
  if (buttonJustPressed[0]) { if (dcFormCursor > -1) dcFormCursor--; }
  if (buttonJustPressed[1]) { if (dcFormCursor < 2) dcFormCursor++; }
  if (!buttonJustPressed[4]) return;

  if (dcFormCursor == -1) {
    startAnimation(SCREEN_DISCORD_LIST, 64);
  } else if (dcFormCursor <= 1) {
    dcOpenKeyboard(dcFormCursor);
  } else {
    dcFormError = dcAddContact(dcNewName, dcNewId);
    if (dcFormError.length() > 0) {
      dcFormErrorAt = millis();
    } else {
      dcCursor = dcContactCount;                         // land on the new tile
      startAnimation(SCREEN_DISCORD_LIST, 64);
    }
  }
}

void dcDeleteButtons() {
  if (buttonJustPressed[2]) dcDeleteCursor = 0;
  if (buttonJustPressed[3]) dcDeleteCursor = 1;
  if (!buttonJustPressed[4]) return;

  if (dcDeleteCursor == 0) {
    dcDeleteContact(dcDeleteIdx);
    if (dcCursor > dcContactCount) dcCursor = dcContactCount;
  }
  startAnimation(SCREEN_DISCORD_LIST, 64);
}

/* ---------------------------- Shared on-screen keyboard hooks ---------------------------- */
// Enter pressed on the keyboard while it was opened from a Discord screen.
void dcKeyboardCommit() {
  if (kbReturnScreen == SCREEN_DISCORD_CHAT) {
    dcInputText = kbInputBuffer;
    dcFocus = (dcInputText.length() > 0) ? 2 : 1;        // park on SEND, so posting is one more press
  } else {                                               // SCREEN_DISCORD_ADD
    if (dcEditField == 0) dcNewName = kbInputBuffer;
    else dcNewId = kbInputBuffer;
    dcFormCursor = (dcEditField == 0) ? 1 : 2;           // move on to the next field / SAVE
  }
}

// May this key be typed into the field the keyboard is currently editing?
bool dcKeyboardAllow(const char* key) {
  if (kbReturnScreen == SCREEN_DISCORD_CHAT) return (int)kbInputBuffer.length() < DC_SEND_MAX;
  if (dcEditField == 0) {
    // The pipe and the backslash (ASCII 92) would corrupt the one-line-per-contact file format.
    return ((int)kbInputBuffer.length() < DC_NAME_MAX) && key[0] != '|' && key[0] != 92;
  }
  return ((int)kbInputBuffer.length() < DC_ID_MAX) && key[0] >= '0' && key[0] <= '9';
}

const char* dcKeyboardHint() {
  return (dcEditField == 0) ? "Name (max 11)..." : "User ID (digits)...";
}

/* ---------------------------- New-message notification ---------------------------- */
// How "unread" works. Opening a chat in the Discord app stores the newest message of that chat
// (lastMsgId): that's "seen". Anything a contact sends after that is unread and gets a notification:
// the buzzer plays "tring tring tring" and a pop-up says who it's from. Every new message makes its own
// pop-up refresh and its own ring (4 messages = 4 notifications).
//
// A notification only counts as handled when the user acknowledges it (Discord, OK or <-- on the pop-up)
// or when the pop-up times out with the display. That stores ackMsgId for each contact, and one
// acknowledgement clears everything queued so far; a message that arrives later notifies again.
// Anything never acknowledged -- it came while transmitting, or while the transmitter was off or offline --
// stays unread: it pops up when the screen allows, and after a restart or a reconnect the REST catch-up
// (dcRunCatchupOne) finds it again, because it is still newer than both lastMsgId and ackMsgId.
struct DcUnread { char uid[DC_ID_MAX + 1]; char mid[DC_ID_MAX + 1]; };
const int DC_UNREAD_MAX = 24;
DcUnread dcUnread[DC_UNREAD_MAX];
int  dcUnreadCount = 0;
bool dcNotifyDirty = false;          // something new to show (or to refresh on screen) and ring for
int  dcNotifyIdx = -1;               // contact named on the pop-up: whoever wrote last
int  dcNotifyFocus = 0;              // -1 back, 0 Discord, 1 OK
ScreenState dcNotifyReturn = PAGE_OPTIONS;
bool dcContactsLoaded = false;

int dcRingStep = -1;                 // -1 = silent; otherwise position in the 3-trill pattern
unsigned long dcRingNext = 0;

void dcRingStart() { dcRingStep = 0; dcRingNext = 0; }

void dcRingStop() { dcRingStep = -1; noTone(PIN_BUZZER); }

// The ring comes in bursts of two:   trrip trrip (gap)   trrip trrip (gap)   ...
//   one "trrip" = 6 quick alternating notes (6 x 50 ms = 300 ms of sound)
//   a short 60 ms break separates the two trrips of a pair, so they read as two
//   the (gap) between pairs is 2 x 120 ms -- the same gap value as before, unchanged
// Pairs repeat until 6 seconds of actual sound have played (10 pairs x 600 ms); the breaks and gaps come
// on top, so the whole ring runs about 9 s. dcRingStepInfo() describes one step; the pop-up (dcRingTick,
// non-blocking) and the background check (pmRingBlocking) both play from it, so they sound identical.
const int DC_RING_NOTE_MS  = 50;
const int DC_RING_BREAK_MS = 60;
const int DC_RING_GAP_MS   = 120;
const int DC_RING_PAIRS    = 6000 / (12 * DC_RING_NOTE_MS);   // 10 pairs x 600 ms = 6 s of sound
const int DC_RING_PAIR_STEPS = 15;                            // 6 notes, break, 6 notes, 2 gap steps
const int DC_RING_STEPS    = DC_RING_PAIRS * DC_RING_PAIR_STEPS;

// How long step `step` lasts (ms); sets freq to the note to play, or 0 for silence.
int dcRingStepInfo(int step, int &freq) {
  int pos = step % DC_RING_PAIR_STEPS;
  if (pos < 6)  { freq = (pos % 2 == 0) ? 2200 : 2800;             return DC_RING_NOTE_MS; }
  if (pos == 6) { freq = 0;                                        return DC_RING_BREAK_MS; }
  if (pos < 13) { freq = ((pos - 7) % 2 == 0) ? 2200 : 2800;       return DC_RING_NOTE_MS; }
  freq = 0;                                                        return DC_RING_GAP_MS;
}

// Non-blocking, stepped from loop().
void dcRingTick() {
  if (dcRingStep < 0) return;
  if (tmMode == TM_RINGING) { dcRingStop(); return; }   // the timer alarm owns the buzzer
  lastActivityTime = millis();                          // keep the display (and the pop-up) up for the whole ring
  unsigned long now = millis();
  if (now < dcRingNext) return;
  if (dcRingStep >= DC_RING_STEPS) { dcRingStop(); return; }
  int freq = 0;
  int ms = dcRingStepInfo(dcRingStep, freq);
  if (freq > 0) tone(PIN_BUZZER, freq, ms);
  else noTone(PIN_BUZZER);
  dcRingNext = now + ms;
  dcRingStep++;
}

// The pop-up may appear anywhere EXCEPT: transmitting, pairing and scanning (every transmitter screen
// except the mode menu, plus any live session), the WiFi scan / connect / clock-sync screens (they'd stall
// behind it), and the moments where the screen itself is busy (boot, timer alarm, power-off). A pop-up that
// can't show yet waits and appears the moment it can.
bool dcNotifySafeScreen(int s) {
  if (s == PAGE_BOOT || s == SCREEN_TIMER_ALERT || s == SCREEN_SHUTDOWN_CONFIRM || s == SCREEN_SHUTTING_DOWN) return false;
  if (s == SCREEN_WIFI_SCANNING || s == SCREEN_WIFI_NTP) return false;
  if (s == SCREEN_WIFI_PASSWORD && wifiConnecting) return false;
  if (s >= SCREEN_TX_UDP_NOWIFI && s <= SCREEN_TX_WIFI_DISABLE) return false;
  if (udpSessionActive || txSessionActive || txScanning) return false;
  return true;
}

// True while the pop-up sits on top of a Discord chat (or its keyboard): that chat is still "open" underneath.
bool dcNotifyCoversChat() {
  return currentScreen == SCREEN_DC_NOTIFY &&
         (dcNotifyReturn == SCREEN_DISCORD_CHAT ||
          (dcNotifyReturn == SCREEN_WIFI_KEYBOARD && kbReturnScreen == SCREEN_DISCORD_CHAT));
}

// Opens the Discord app straight on one contact's chat (back goes to the contact list, then the Apps menu).
void dcOpenFromGate(int idx) {
  if (idx >= 0 && idx < dcContactCount && WiFi.status() == WL_CONNECTED) {
    dcGatewayRequest();
    dcCursor = idx + 1;
    dcOpenChat(idx);
  } else {
    startAnimation(SCREEN_APPS_MENU, -64);
  }
}

int dcFindContact(const char* uid) {
  for (int i = 0; i < dcContactCount; i++) if (!strcmp(dcContacts[i].userId, uid)) return i;
  return -1;
}

bool dcUnreadHas(const char* mid) {
  for (int i = 0; i < dcUnreadCount; i++) if (!strcmp(dcUnread[i].mid, mid)) return true;
  return false;
}

// Acknowledge everything queued so far: remember, per contact, the newest message acknowledged (so it
// never notifies again, even after a restart) and empty the queue. Later messages are not covered.
void dcAckAll() {
  bool changed = false;
  for (int i = 0; i < dcUnreadCount; i++) {
    int idx = dcFindContact(dcUnread[i].uid);
    if (idx >= 0 && dcIdGreater(dcUnread[i].mid, dcContacts[idx].ackMsgId)) {
      strlcpy(dcContacts[idx].ackMsgId, dcUnread[i].mid, sizeof(dcContacts[idx].ackMsgId));
      changed = true;
    }
  }
  Serial.printf("[DC] acknowledged %d notification(s)\n", dcUnreadCount);
  dcUnreadCount = 0;
  dcNotifyDirty = false;
  dcRingStop();
  if (changed) dcSaveContacts();
}

// The display is going to sleep (loop() resets to Home). A pop-up that was on screen has timed out, and
// timing out counts as acknowledging it. Notifications that never got a chance to show are untouched.
void dcNotifyReset() {
  if (currentScreen == SCREEN_DC_NOTIFY) dcAckAll();
  else dcRingStop();
}

// Every loop tick, UI thread.
void dcNotifyTick() {
  if (!dcContactsLoaded) { dcLoadContacts(); dcContactsLoaded = true; }   // so names resolve before the app is opened
  dcRingTick();

  // Take in whatever the network tasks queued.
  int added = 0;
  for (;;) {
    DcIncoming in;
    bool have;
    portENTER_CRITICAL(&dcNqMux);
    have = (dcNotifyTail != dcNotifyHead);
    if (have) { in = dcNotifyQ[dcNotifyTail]; dcNotifyTail = (dcNotifyTail + 1) % DC_NQ; }
    portEXIT_CRITICAL(&dcNqMux);
    if (!have) break;

    int idx = dcFindContact(in.uid);
    if (idx < 0) { Serial.printf("[DC] notify: %s is not a saved contact, ignored\n", in.uid); continue; }
    if (!dcIdGreater(in.mid, dcWatermark(idx))) { Serial.printf("[DC] notify: %s already seen/acknowledged\n", in.mid); continue; }
    if (dcUnreadHas(in.mid)) continue;                                   // gateway and catch-up can both report one message

    if (dcChatVisible() && dcChatIdx == idx) {                           // their chat is open: it's being read right now
      if (dcIdGreater(in.mid, dcContacts[idx].ackMsgId)) strlcpy(dcContacts[idx].ackMsgId, in.mid, sizeof(dcContacts[idx].ackMsgId));
      Serial.printf("[DC] notify: %s chat is open, no pop-up\n", dcContacts[idx].name);
      continue;
    }
    if (dcUnreadCount >= DC_UNREAD_MAX) {                                // keep the newest
      memmove(&dcUnread[0], &dcUnread[1], sizeof(DcUnread) * (DC_UNREAD_MAX - 1));
      dcUnreadCount--;
    }
    strlcpy(dcUnread[dcUnreadCount].uid, in.uid, sizeof(dcUnread[dcUnreadCount].uid));
    strlcpy(dcUnread[dcUnreadCount].mid, in.mid, sizeof(dcUnread[dcUnreadCount].mid));
    dcUnreadCount++;
    dcNotifyIdx = idx;
    added++;
    Serial.printf("[DC] notify: unread from %s (%d waiting)\n", dcContacts[idx].name, dcUnreadCount);
  }
  if (added > 0) dcNotifyDirty = true;

  // Messages the user has meanwhile read in the app (lastMsgId moved past them) are no longer unread.
  for (int i = dcUnreadCount - 1; i >= 0; i--) {
    int idx = dcFindContact(dcUnread[i].uid);
    if (idx < 0 || !dcIdGreater(dcUnread[i].mid, dcWatermark(idx))) {
      for (int k = i; k < dcUnreadCount - 1; k++) dcUnread[k] = dcUnread[k + 1];
      dcUnreadCount--;
    }
  }
  if (dcUnreadCount == 0 && currentScreen != SCREEN_DC_NOTIFY) dcNotifyDirty = false;

  if (!dcNotifyDirty) return;
  if (isAnimating) return;

  if (currentScreen == SCREEN_DC_NOTIFY) {            // already up: refresh the name/count and ring again
    dcNotifyDirty = false;
    lastActivityTime = millis();
    dcRingStart();
    return;
  }
  if (!dcNotifySafeScreen(currentScreen)) return;     // not now; shown as soon as the screen allows

  dcNotifyDirty = false;
  dcNotifyReturn = currentScreen;
  dcNotifyFocus = 0;
  lastActivityTime = millis();
  if (currentScreen == SCREEN_DINO) dinoPause();   // a run in progress waits on its pause menu, not underneath the pop-up
  if (isDisplaySleep) {
    // Draw the pop-up while the panel is still dark, then switch it on, so Home never flashes first.
    currentScreen = SCREEN_DC_NOTIFY;
    isAnimating = false;
    animOffsetX = animOffsetY = 0;
    renderFrame();
    display.display();
    display.ssd1306_command(SSD1306_DISPLAYON);
    isDisplaySleep = false;
    for (int i = 0; i < 5; i++) buttonJustPressed[i] = false;
  } else {
    startAnimation(SCREEN_DC_NOTIFY, -64);
  }
  dcRingStart();
}

void dcNotifyButtons() {
  if (buttonJustPressed[0]) dcNotifyFocus = -1;
  if (buttonJustPressed[1] && dcNotifyFocus == -1) dcNotifyFocus = 0;
  if (buttonJustPressed[2] && dcNotifyFocus >= 0) dcNotifyFocus = 0;
  if (buttonJustPressed[3] && dcNotifyFocus >= 0) dcNotifyFocus = 1;
  if (!buttonJustPressed[4]) return;

  int target = dcNotifyIdx;
  dcAckAll();                                          // any action acknowledges everything queued up to now
  if (dcNotifyFocus == 0) {
    if (target < 0 || target >= dcContactCount || WiFi.status() != WL_CONNECTED) {
      startAnimation(dcNotifyReturn, 64);
    } else if (secIsLocked()) {
      secRequestAccess(SCREEN_APPS_MENU);              // PIN first (the lock still counts) ...
      dcGateIdx = target;                              // ... and a correct PIN lands straight in that chat
    } else {
      dcOpenFromGate(target);
    }
  } else {
    startAnimation(dcNotifyReturn, 64);                // Back or OK: carry on where you were
  }
}

void drawDiscordNotify(int yOffset) {
  char title[16];
  if (dcUnreadCount > 1) snprintf(title, sizeof(title), "Discord (%d)", dcUnreadCount);
  else strlcpy(title, "Discord", sizeof(title));
  drawHeader(yOffset, title, dcNotifyFocus == -1);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  String name = (dcNotifyIdx >= 0 && dcNotifyIdx < dcContactCount) ? String(dcContacts[dcNotifyIdx].name) : String("someone");
  String text = String("You have a notification from \"") + name + "\" in Discord.";

  // Greedy word wrap at 21 characters (the 6 px font on a 128 px panel), at most 4 lines.
  String lines[4];
  int n = 0, pos = 0, L = text.length();
  while (pos < L && n < 4) {
    int sp = text.indexOf(' ', pos);
    String word = (sp < 0) ? text.substring(pos) : text.substring(pos, sp);
    pos = (sp < 0) ? L : sp + 1;
    if (lines[n].length() == 0) lines[n] = word;
    else if ((int)(lines[n].length() + 1 + word.length()) <= 21) lines[n] += " " + word;
    else { if (n + 1 >= 4) break; lines[++n] = word; }
  }
  int count = (lines[n].length() > 0) ? n + 1 : n;
  int lineH = (count >= 4) ? 8 : 9;
  for (int i = 0; i < count; i++) drawCenteredText(display, lines[i], 15 + i * lineH + yOffset, 1);

  drawBoxedCenteredText(display, "Discord", 8, 50 + yOffset, 66, 13, (dcNotifyFocus == 0));
  drawBoxedCenteredText(display, "OK", 82, 50 + yOffset, 38, 13, (dcNotifyFocus == 1));
}
