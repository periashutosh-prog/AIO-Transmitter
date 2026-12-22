// ==============================================================================
// DINO GAME — ported from the Restwise watch.
// Physics is time-delta driven (dinoTick), so it is independent of the frame rate.
// Controls: UP starts / jumps, CENTER pauses or exits.
// ==============================================================================
#include "dino_sprites.h"

const int DINO_W = 18, DINO_H = 19, DINO_X = 10;
const int DINO_FEET_Y = 61; // last pixel row of every sprite; the horizon line is drawn on row 62
const float DINO_GRAVITY = 906.25f; // px/s^2
const float DINO_JUMP_V = 252.0f;   // px/s -> ~35px apex, ~0.56s airtime
const float DINO_AIR_TIME = 2.0f * DINO_JUMP_V / DINO_GRAVITY;
const float DINO_SPEED_START = 100.0f; // px/s
const float DINO_SPEED_MAX = 190.0f;
const float DINO_ACCEL = 0.75f;        // px/s gained per second
const float DINO_FIRST_OBSTACLE_SEC = 1.4f;
const unsigned long DINO_CRASH_HOLD_MS = 700;
const int DINO_MAX_CACTI = 4;
const int DINO_MAX_SCORE = 99999;
const char* const DINO_HI_FILE = "/dino_hi.txt";

struct DinoCactusDef { const uint8_t* bmp; uint8_t w, h; };
const DinoCactusDef dinoCactusDefs[6] = {
  {cactusS1, 7, 15}, {cactusS2, 14, 15}, {cactusS3, 22, 15},
  {cactusL1, 10, 22}, {cactusL2, 22, 22}, {cactusL3, 33, 22}
};
struct DinoCactus { int spawnScroll; uint8_t type; bool active; }; // spawnScroll = whole-pixel scroll counter at spawn
struct DinoBox { int8_t x0, x1, r0, r1; }; // sprite-local columns [x0,x1) and rows [r0,r1)
const DinoBox dinoBoxes[3] = { {9, 16, 1, 6}, {1, 12, 7, 15}, {4, 11, 15, 19} }; // head, body, feet

enum DinoState { DINO_READY, DINO_PLAYING, DINO_PAUSED, DINO_CRASHED, DINO_OVER };
DinoState dinoState = DINO_READY;
int  dinoCursor = 1; // -1 back, 0 left box, 1 right box
int  dinoHigh = 0;
int  dinoScore = 0;
float dinoY = 0, dinoVy = 0;
float dinoSpeed = DINO_SPEED_START, dinoDist = 0, dinoRunSec = 0, dinoGroundScroll = 0;
float dinoTravel = 0, dinoLastW = 0, dinoNextGap = 0;
bool dinoSpawnedAny = false;
int8_t dinoLastCat[2] = {-1, -1}; // last two spawned kinds (0 small, 1 large)
unsigned long dinoLastTick = 0, dinoCrashedAt = 0;
DinoCactus dinoCacti[DINO_MAX_CACTI];
uint8_t dinoBumps[32]; // 256-bit ground-bump pattern, scrolls with the world

int dinoRand(int lo, int hi) { return lo + (int)(esp_random() % (uint32_t)(hi - lo + 1)); }
float dinoRandf() { return (esp_random() % 10000) / 10000.0f; }

// The high score lives in a file on LittleFS.
int dinoLoadHigh() {
  File f = LittleFS.open(DINO_HI_FILE, "r");
  if (!f) return 0;
  int v = f.parseInt();
  f.close();
  return constrain(v, 0, DINO_MAX_SCORE);
}

void dinoSaveHigh(int v) {
  File f = LittleFS.open(DINO_HI_FILE, "w");
  if (!f) return;
  f.print(v);
  f.close();
}

void dinoMakeBumps() {
  memset(dinoBumps, 0, sizeof(dinoBumps));
  for (int i = 0; i < 256; ) {
    if (dinoRand(0, 99) < 9) {
      int len = dinoRand(1, 3);
      for (int k = 0; k < len; k++) { int p = (i + k) & 255; dinoBumps[p >> 3] |= (1 << (p & 7)); }
      i += len + 4;
    } else {
      i++;
    }
  }
}

void dinoReset() {
  dinoY = 0; dinoVy = 0; dinoScore = 0;
  dinoSpeed = DINO_SPEED_START; dinoDist = 0; dinoRunSec = 0; dinoGroundScroll = 0;
  dinoTravel = 0; dinoLastW = 0; dinoNextGap = 0; dinoSpawnedAny = false;
  dinoLastCat[0] = dinoLastCat[1] = -1;
  for (int i = 0; i < DINO_MAX_CACTI; i++) dinoCacti[i].active = false;
  dinoMakeBumps();
}

void dinoOpen() {
  dinoHigh = dinoLoadHigh();
  dinoReset();
  dinoState = DINO_READY;
  dinoCursor = 1;
}

void dinoStart(bool withJump) {
  dinoReset();
  dinoState = DINO_PLAYING;
  dinoLastTick = millis();
  if (withJump) dinoVy = DINO_JUMP_V;
}

void dinoJump() {
  if (dinoY <= 0.0f && dinoVy <= 0.0f) dinoVy = DINO_JUMP_V;
}

void dinoSpawn() {
  int slot = -1;
  for (int i = 0; i < DINO_MAX_CACTI; i++) if (!dinoCacti[i].active) { slot = i; break; }
  if (slot < 0) return;

  int cat = (dinoRand(0, 99) < 45) ? 1 : 0;
  if (dinoLastCat[0] == cat && dinoLastCat[1] == cat) cat = 1 - cat; // never three of a kind in a row
  // Big groups only once the world is fast enough that a jump can clear their width.
  int maxSize = 3;
  if (cat == 1) maxSize = (dinoSpeed >= 170.0f) ? 3 : ((dinoSpeed >= 140.0f) ? 2 : 1);
  int type = cat * 3 + dinoRand(1, maxSize) - 1;

  dinoCacti[slot] = {(int)dinoGroundScroll, (uint8_t)type, true};
  dinoLastCat[1] = dinoLastCat[0];
  dinoLastCat[0] = cat;

  dinoLastW = dinoCactusDefs[type].w;
  float minGap = dinoSpeed * DINO_AIR_TIME + 0.4f * dinoLastW; // at least one full jump of room
  dinoNextGap = minGap * (1.0f + 0.6f * dinoRandf());
  dinoTravel = 0;
  dinoSpawnedAny = true;
}

// Ground and cacti both derive from the same whole-pixel scroll counter, so every frame they move
// by exactly the same number of pixels and can't shimmer against each other.
int dinoCactusX(int idx) { // takes an index, not the struct: Arduino hoists prototypes above type definitions
  return 128 - ((int)dinoGroundScroll - dinoCacti[idx].spawnScroll);
}

bool dinoHitsCactus(int idx) {
  const DinoCactus &c = dinoCacti[idx];
  const DinoCactusDef &d = dinoCactusDefs[c.type];
  int x = dinoCactusX(idx);
  int cx0 = x + 1, cx1 = x + d.w - 1; // inset 1px so empty arm corners don't count
  int cy0 = DINO_FEET_Y - d.h + 1, cy1 = DINO_FEET_Y + 1;
  int top = DINO_FEET_Y - DINO_H + 1 - (int)(dinoY + 0.5f);
  for (int i = 0; i < 3; i++) {
    int bx0 = DINO_X + dinoBoxes[i].x0, bx1 = DINO_X + dinoBoxes[i].x1;
    int by0 = top + dinoBoxes[i].r0,    by1 = top + dinoBoxes[i].r1;
    if (bx1 > cx0 && bx0 < cx1 && by1 > cy0 && by0 < cy1) return true;
  }
  return false;
}

void dinoCrash() {
  dinoState = DINO_CRASHED;
  dinoCrashedAt = millis();
  if (dinoScore > dinoHigh) {
    dinoHigh = dinoScore;
    dinoSaveHigh(dinoHigh);
  }
}

void dinoTick() {
  if (dinoState == DINO_CRASHED) {
    if (millis() - dinoCrashedAt >= DINO_CRASH_HOLD_MS) { dinoState = DINO_OVER; dinoCursor = 1; }
    return;
  }
  if (dinoState != DINO_PLAYING) return;

  unsigned long now = millis();
  float dt = (now - dinoLastTick) / 1000.0f;
  if (dt <= 0.0f) return;
  dinoLastTick = now;
  if (dt > 0.05f) dt = 0.05f;

  if (dinoY > 0.0f || dinoVy > 0.0f) {
    dinoVy -= DINO_GRAVITY * dt;
    dinoY += dinoVy * dt;
    if (dinoY <= 0.0f) { dinoY = 0.0f; dinoVy = 0.0f; }
  }
  if (dinoSpeed < DINO_SPEED_MAX) dinoSpeed = min(DINO_SPEED_MAX, dinoSpeed + DINO_ACCEL * dt);

  float step = dinoSpeed * dt;
  dinoDist += step;
  dinoRunSec += dt;
  dinoGroundScroll += step;
  dinoScore = min(DINO_MAX_SCORE, (int)(dinoDist * 0.1f));

  for (int i = 0; i < DINO_MAX_CACTI; i++) {
    if (!dinoCacti[i].active) continue;
    if (dinoCactusX(i) + dinoCactusDefs[dinoCacti[i].type].w < 0) dinoCacti[i].active = false;
  }

  if (!dinoSpawnedAny) {
    if (dinoRunSec >= DINO_FIRST_OBSTACLE_SEC) dinoSpawn();
  } else {
    dinoTravel += step;
    if (dinoTravel >= dinoLastW + dinoNextGap) dinoSpawn();
  }

  for (int i = 0; i < DINO_MAX_CACTI; i++) {
    if (dinoCacti[i].active && dinoHitsCactus(i)) { dinoCrash(); return; }
  }
}

void dinoHandleButtons() {
  switch (dinoState) {
    case DINO_READY:
      if (buttonJustPressed[0]) dinoStart(true);
      if (buttonJustPressed[4]) startAnimation(SCREEN_APPS_MENU, 64);
      break;

    case DINO_PLAYING:
      if (buttonJustPressed[0]) dinoJump();
      if (buttonJustPressed[4]) { dinoState = DINO_PAUSED; dinoCursor = 0; }
      break;

    case DINO_CRASHED:
      break;

    case DINO_PAUSED:
    case DINO_OVER:
      if (buttonJustPressed[0]) dinoCursor = -1;
      if (buttonJustPressed[1] && dinoCursor == -1) dinoCursor = 0;
      if (buttonJustPressed[2]) dinoCursor = 0;
      if (buttonJustPressed[3]) dinoCursor = 1;
      if (buttonJustPressed[4]) {
        if (dinoCursor == -1) {
          startAnimation(SCREEN_APPS_MENU, 64);
        } else if (dinoState == DINO_PAUSED) {
          if (dinoCursor == 0) { dinoLastTick = millis(); dinoState = DINO_PLAYING; }
          else startAnimation(SCREEN_APPS_MENU, 64);
        } else {
          if (dinoCursor == 0) startAnimation(SCREEN_APPS_MENU, 64);
          else dinoStart(false);
        }
      }
      break;
  }
}

void drawDinoHeader(int yOffset, bool backFocused) {
  display.drawFastHLine(0, 12 + yOffset, 128, SSD1306_WHITE);
  display.setTextSize(1);
  if (backFocused) {
    display.fillRect(0, yOffset, 24, 12, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
  } else {
    display.setTextColor(SSD1306_WHITE);
  }
  display.setCursor(2, 2 + yOffset);
  display.print("<--");
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(28, 2 + yOffset);
  display.print("Dino Game");

  char buf[12];
  sprintf(buf, dinoHigh >= 10000 ? "HI%d" : "HI %d", dinoHigh);
  int16_t x1, y1; uint16_t w, h;
  display.getTextBounds(buf, 0, 0, &x1, &y1, &w, &h);
  display.setCursor(127 - w - x1, 2 + yOffset);
  display.print(buf);
}

void drawDinoGameOver(int yOffset) {
  display.setTextColor(SSD1306_WHITE);
  drawCenteredText(display, "GAME OVER", 15 + yOffset, 2);
  char buf[24];
  sprintf(buf, "High Score: %d", dinoHigh);
  drawCenteredText(display, buf, 31 + yOffset, 1);
  sprintf(buf, "Score: %d", dinoScore);
  drawCenteredText(display, buf, 40 + yOffset, 1);
  drawBoxedCenteredText(display, "EXIT", 6, 50 + yOffset, 44, 13, (dinoCursor == 0));
  drawBoxedCenteredText(display, "PLAY AGAIN", 56, 50 + yOffset, 66, 13, (dinoCursor == 1));
}

void drawDino(int yOffset) {
  bool menuState = (dinoState == DINO_PAUSED || dinoState == DINO_OVER);
  drawDinoHeader(yOffset, menuState && dinoCursor == -1);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  if (dinoState == DINO_OVER) { drawDinoGameOver(yOffset); return; }

  display.drawFastHLine(0, 62 + yOffset, 128, SSD1306_WHITE);
  int scroll = (int)dinoGroundScroll;
  for (int x = 0; x < 128; x++) {
    int p = (x + scroll) & 255;
    if (dinoBumps[p >> 3] & (1 << (p & 7))) display.drawPixel(x, 63 + yOffset, SSD1306_WHITE);
  }

  for (int i = 0; i < DINO_MAX_CACTI; i++) {
    if (!dinoCacti[i].active) continue;
    const DinoCactusDef &d = dinoCactusDefs[dinoCacti[i].type];
    display.drawBitmap(dinoCactusX(i), DINO_FEET_Y - d.h + 1 + yOffset, d.bmp, d.w, d.h, SSD1306_WHITE);
  }

  const uint8_t *spr;
  if (dinoState == DINO_CRASHED) spr = dinoDead;
  else if (dinoState == DINO_READY) spr = ((millis() / 150) % 12 == 0) ? dinoBlink : dinoStand;
  else if (dinoY > 0.0f) spr = dinoStand;
  else spr = (((int)(dinoRunSec * 12.0f)) & 1) ? dinoRun2 : dinoRun1;
  // The apex reaches into the header bar, so draw row by row and skip rows above the header line.
  int dinoTop = DINO_FEET_Y - DINO_H + 1 - (int)(dinoY + 0.5f) + yOffset;
  const int bytesPerRow = (DINO_W + 7) / 8;
  for (int r = 0; r < DINO_H; r++) {
    if (dinoTop + r <= 12 + yOffset) continue;
    display.drawBitmap(DINO_X, dinoTop + r, spr + r * bytesPerRow, DINO_W, 1, SSD1306_WHITE);
  }

  if (dinoState == DINO_READY) {
    drawCenteredText(display, "Press UP to start", 22 + yOffset, 1);
    drawCenteredText(display, "CENTER: exit", 32 + yOffset, 1);
  } else {
    char buf[8];
    sprintf(buf, "%05d", dinoScore);
    display.setCursor(97, 15 + yOffset);
    display.print(buf);
  }

  if (dinoState == DINO_PAUSED) {
    display.fillRect(10, 16 + yOffset, 108, 44, SSD1306_BLACK);
    display.drawRect(10, 16 + yOffset, 108, 44, SSD1306_WHITE);
    drawCenteredText(display, "Game Paused", 21 + yOffset, 1);
    drawBoxedCenteredText(display, "RESUME", 16, 36 + yOffset, 44, 16, (dinoCursor == 0));
    drawBoxedCenteredText(display, "EXIT", 68, 36 + yOffset, 44, 16, (dinoCursor == 1));
  }
}

// For the main sketch, which can't see this tab's state: true while a run is live, so the display
// doesn't time out mid-game.
// A pop-up (Discord notification) is about to cover the game: park a live run on its pause menu,
// with "continue" highlighted, so coming back never drops you into a moving cactus.
void dinoPause() {
  if (dinoState == DINO_PLAYING) { dinoState = DINO_PAUSED; dinoCursor = 0; }
}

bool dinoIsRunning() {
  return currentScreen == SCREEN_DINO && dinoState == DINO_PLAYING;
}
