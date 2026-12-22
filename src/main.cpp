// USB volume knob for the Waveshare ESP32-S3-Knob-Touch-LCD-1.8.
// Drag sideways to change page, up for the launcher, down for quick settings. Turning changes the volume and tapping mutes,
// except on these pages:
//   home           clock and weather; a tap brings up the volume, a second one mutes
//   now playing    turn = scrub, tap = previous, play/pause or next
//   dice           tap one = roll it, tap the middle = again
//   timer          turn = minutes, tap = start/pause, or the cancel button
//   notifications  tap = clear
//   controller     turn or drag = choose, tap = press (the PC acts on it)
//   games          tap = open; in a game, hold the screen to leave
//   scroll         turn = mouse wheel, tap left/right half = slower/faster
// host/knob_stats.py on the PC sends what the screen shows; its docstring has the
// line format.
#include <Arduino.h>
#include <Preferences.h>
#include <Wire.h>
#include <Arduino_GFX_Library.h>
#include <atomic>
#include <utility>
#include "USB.h"
#include "USBHID.h"
#include "USBHIDConsumerControl.h"
#include "USBHIDMouse.h"
#include "games.h"
#include "ui.h"

// Pins from the board schematic.
constexpr int PIN_KNOB_CW = 8;
constexpr int PIN_KNOB_CCW = 7;
constexpr int PIN_TOUCH_RST = 10;
constexpr int PIN_SDA = 11;
constexpr int PIN_SCL = 12;
constexpr int PIN_LCD_CS = 14, PIN_LCD_SCK = 13, PIN_LCD_RST = 21, PIN_BACKLIGHT = 47;
constexpr int PIN_LCD_D0 = 15, PIN_LCD_D1 = 16, PIN_LCD_D2 = 17, PIN_LCD_D3 = 18;
constexpr uint8_t TOUCH_ADDR = 0x15;   // CST816
constexpr uint8_t HAPTIC_ADDR = 0x5A;  // DRV2605

constexpr uint32_t VOLUME_SHOW_MS = 2500;
constexpr uint32_t NOTE_SHOW_MS = 6000;
constexpr uint32_t DATA_STALE_MS = 5000;
constexpr uint32_t DIM_AFTER_MS = 60000;
constexpr uint32_t PANEL_CLOSE_MS = 20000;
constexpr uint8_t EFFECT_CLICK = 1, EFFECT_TICK = 24, EFFECT_NOTE = 10, EFFECT_ALARM = 15;    // DRV2605 library effects

constexpr uint32_t TAP_MAX_MS = 400;
constexpr int TAP_MAX_MOVE = 30;  // pixels
constexpr int DRAG_START_MOVE = 12;  // pixels before a touch is a drag

USBHID hid;
USBHIDConsumerControl consumer;
USBHIDMouse mouse;
std::atomic<int> knobSteps{0};

Arduino_DataBus *bus =
    new Arduino_ESP32QSPI(PIN_LCD_CS, PIN_LCD_SCK, PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3);
bool usbOnTop = true;  // turns the picture and touch half way round
Arduino_TFT *lcd = new Arduino_ST77916(bus, PIN_LCD_RST, 0, true, SCREEN, SCREEN, 0, 0, 0, 0,
                                       st77916_150_init_operations, sizeof(st77916_150_init_operations));
uint16_t *frame = nullptr;

int page = PAGE_HOME;
int scrollPosition = 0;
int scrollSpeed = 1;  // wheel notches per knob step
Preferences settings;
Stats stats;
Clock wall;
Day forecast[FORECAST_DAYS];
Usage usage;
int pageOrder[PAGE_COUNT] = {PAGE_HOME, PAGE_STATS, PAGE_FORECAST, PAGE_CLAUDE, PAGE_TIMER, PAGE_NOTES, PAGE_SCROLL, PAGE_DECK, PAGE_GAMES, PAGE_MEDIA, PAGE_DICE};
int pageCount = PAGE_COUNT;  // how many of pageOrder are in use
int launcherOrder[PAGE_COUNT] = {PAGE_HOME, PAGE_STATS, PAGE_FORECAST, PAGE_CLAUDE, PAGE_TIMER, PAGE_NOTES, PAGE_SCROLL, PAGE_DECK, PAGE_GAMES, PAGE_MEDIA, PAGE_DICE};
int launcherCount = PAGE_COUNT;
bool pageChosen = false;     // swiped since power-on

Orbit orbit;
Tiles tiles;
Game *game = nullptr;  // the open one
constexpr uint32_t GAME_HOLD_MS = 800;
constexpr int GAME_SWIPE_MOVE = 32;

constexpr int DECK_MAX = 12;
char deckLabels[DECK_MAX][24];
int deckCount = 0;
float deckScroll = 0;  // the item in the middle; between two while moving
int deckTarget = 0;    // where it settles
bool deckHeld = false;
uint32_t deckPressedAt = 0;  // 0 = not lit
constexpr uint32_t DECK_LIT_MS = 350;

constexpr int TIMER_MAX_S = 99 * 60;
int timerSetS = 5 * 60;    // what an unstarted timer shows
int timerTotalS = 0;       // 0 = not started
int timerLeftS = 0;        // while paused
uint32_t timerEndMs = 0;   // while running
bool timerRunning = false;

uint32_t drawUs = 0;  // of a game's picture, without sending it to the screen
uint32_t frameMs = 0;  // how long the last picture took
// Pages sliding under the finger, or settling after it.
bool sliding = false, slideHeld = false;
bool slideVertical = false;         // to or from a panel, not between pages
float slideX = 0, slideTarget = 0;  // offset of what is on screen, right or down
uint16_t *sideFrame[2] = {};        // what comes in from the left or top, and from the right or bottom
bool sideReady[2] = {};
uint32_t slideUs = 0;               // how long the last sliding picture took

enum Panel { PANEL_NONE, PANEL_QUICK, PANEL_LAUNCHER } panel = PANEL_NONE;
int launcherSelected = 0;  // position in launcherOrder
int brightness = 80;       // percent
bool vibrate = true, quiet = false;  // quiet = count notifications without showing them

int diceShown[DICE] = {};       // the number on each, 0 = not rolled yet
int diceResult[DICE] = {};
int diceLast = -1;  // rolled last
uint32_t diceRolledAt[DICE] = {};  // 0 = lying still
constexpr uint32_t DICE_LAND_MS = 1100, DICE_REST_MS = 1700;  // the number is final, the die is still

bool ringing = false;  // alarm or timer going off
char ringLabel[64] = "";
uint32_t ringStart = 0, ringBuzz = 0;
constexpr uint32_t RING_MAX_MS = 60000, RING_BUZZ_MS = 900;
Note notes[NOTES_KEPT];  // newest first
int unread = 0;
bool showNote = false;  // a new notification is shown over the page
uint32_t noteShownAt = 0;
int volume = -1;  // unknown until the PC reports it
bool muted = false;
char title[128] = "", artist[128] = "";
bool mediaPlaying = false, mediaCanSeek = false;
int mediaLength = 0;        // seconds, 0 = unknown
float mediaAt = -1;         // position when last heard or set, -1 = unknown
uint32_t mediaAtMs = 0;     // when that was
uint32_t scrubMs = 0;       // last turn, 0 = not scrubbing
bool scrubSent = true;
constexpr uint32_t SCRUB_SEND_MS = 250, SCRUB_HOLD_MS = 2000;
uint32_t lastData = 0, lastActivity = 0, volumeShownAt = 0;
bool haveData = false, dirty = true;
bool showVolume = false;  // volume briefly shown over the page

// Not quadrature: each direction has its own line, which pulses low per detent.
struct KnobLine {
  int pin;
  int direction;
  uint8_t lowSamples;
  void sample() {
    if (digitalRead(pin) == LOW) {
      if (lowSamples < 255) lowSamples++;
    } else {
      if (lowSamples >= 2) knobSteps += direction;  // shorter lows are bounce
      lowSamples = 0;
    }
  }
};

// Runs apart from loop() so a slow USB send never drops a detent.
void knobTask(void *) {
  KnobLine cw{PIN_KNOB_CW, +1, 0}, ccw{PIN_KNOB_CCW, -1, 0};
  for (;;) {
    cw.sample();
    ccw.sample();
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

void hapticWrite(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(HAPTIC_ADDR);
  Wire.write(reg);
  Wire.write(value);
  Wire.endTransmission();
}

void hapticBegin() {
  hapticWrite(0x01, 0x00);  // out of standby, internal trigger
  hapticWrite(0x03, 6);     // effect library for LRA motors
  hapticWrite(0x1A, 0xB6);  // LRA mode, default brake and loop gain
}

void haptic(uint8_t effect) {
  if (!vibrate && effect != EFFECT_ALARM) return;
  hapticWrite(0x04, effect);
  hapticWrite(0x05, 0);
  hapticWrite(0x0C, 1);
}

void touchVolume() {  // bring up the volume screen
  lastActivity = volumeShownAt = millis();
  if (game || panel) return;
  sliding = false;
  showVolume = true;
  showNote = false;
  dirty = true;
}

int pagePosition(int wanted) {  // among the pages you swipe through; -1 if not there
  for (int i = 0; i < pageCount; i++)
    if (pageOrder[i] == wanted) return i;
  return -1;
}

int launcherPosition(int wanted) {  // -1 if hidden
  for (int i = 0; i < launcherCount; i++)
    if (launcherOrder[i] == wanted) return i;
  return -1;
}

// One digit for each page in order; "-" after it = only in the launcher.
void setPages(const char *text) {
  static char current[2 * PAGE_COUNT + 1] = "";
  if (!strncmp(current, text, sizeof current - 1)) return;
  int swipe[PAGE_COUNT], all[PAGE_COUNT], swipes = 0, count = 0;
  unsigned seen = 0;
  for (const char *c = text; *c >= '0' && *c < '0' + PAGE_COUNT; c++) {
    const int p = *c - '0';
    const bool launcherOnly = c[1] == '-';
    if (launcherOnly) c++;
    if (seen >> p & 1) continue;
    seen |= 1u << p;
    all[count++] = p;
    if (!launcherOnly) swipe[swipes++] = p;
  }
  if (!swipes) return;
  strlcpy(current, text, sizeof current);
  memcpy(pageOrder, swipe, swipes * sizeof(int));
  memcpy(launcherOrder, all, count * sizeof(int));
  pageCount = swipes;
  launcherCount = count;
  launcherSelected = 0;
  if (!pageChosen || launcherPosition(page) < 0) page = pageOrder[0];
  sliding = false;
  dirty = true;
}

int timerSeconds() {
  if (!timerTotalS) return timerSetS;
  if (!timerRunning) return timerLeftS;
  int32_t ms = timerEndMs - millis();
  return ms > 0 ? (ms + 999) / 1000 : 0;
}

int rollDie(int i) { return 1 + esp_random() % DICE_SIDES[i]; }  // the chip's hardware random numbers

void diceTap(int x, int y) {
  int i = Ui::diceHit(x, y);
  if (i == DICE) i = diceLast;  // the middle: again
  if (i < 0) return;
  diceLast = i;
  diceResult[i] = rollDie(i);
  diceRolledAt[i] = millis() | 1;
  dirty = true;
}

void diceStep() {
  static uint8_t knocks[DICE];
  constexpr uint32_t KNOCK_MS[] = {415, 720, 930};  // the bounces in Ui::dice
  const uint32_t now = millis();
  for (int i = 0; i < DICE; i++) {
    if (!diceRolledAt[i]) continue;
    const uint32_t t = now - diceRolledAt[i];
    if (t >= DICE_LAND_MS) {
      if (diceResult[i] && page == PAGE_DICE) haptic(EFFECT_CLICK);
      if (diceResult[i]) diceShown[i] = diceResult[i];
      diceResult[i] = 0;
      if (t >= DICE_REST_MS) diceRolledAt[i] = 0;
    } else {
      if (t < KNOCK_MS[0]) knocks[i] = 0;
      else if (knocks[i] < 3 && t >= KNOCK_MS[knocks[i]]) {
        knocks[i]++;
        if (page == PAGE_DICE) haptic(EFFECT_TICK);
      }
    }
    if (page == PAGE_DICE && !panel) dirty = true;
  }
}

// How far a spring still is from rest, of 1 at the start; passes 0 a little before it settles (damping 0.75).
float spring(float seconds, float stiffness) {
  const float w = sqrtf(stiffness), wd = w * 0.6614f;
  return expf(-0.75f * w * seconds) * (cosf(wd * seconds) + 0.75f * w / wd * sinf(wd * seconds));
}

void drawDice(Ui &ui) {
  float roll[DICE], scale[DICE];
  int lit[DICE];
  for (int i = 0; i < DICE; i++) {
    const uint32_t t = diceRolledAt[i] ? millis() - diceRolledAt[i] : DICE_REST_MS;
    lit[i] = i != diceLast && t >= DICE_REST_MS ? 0 : t < DICE_LAND_MS ? 90 : 90 - 45 * (int)(t - DICE_LAND_MS) / (int)(DICE_REST_MS - DICE_LAND_MS);
    roll[i] = min(t / (float)DICE_LAND_MS, 1.0f);
    scale[i] = t >= DICE_LAND_MS && t < DICE_REST_MS ? 1 + 0.16f * spring((t - DICE_LAND_MS) / 1000.0f, 350) : 1;
  }
  ui.dice(diceShown, roll, scale, lit, diceLast);
}

int mediaSeconds() {
  if (mediaAt < 0) return -1;
  const float at = mediaAt + (mediaPlaying ? (millis() - mediaAtMs) / 1000.0f : 0);
  return mediaLength > 0 ? min((int)at, mediaLength) : (int)at;
}

void mediaScrub(int steps) {
  const uint32_t now = millis();
  const bool fast = abs(steps) > 1 || (scrubMs && now - scrubMs < 90);
  mediaAt = constrain(mediaSeconds() + steps * (fast ? 15 : 5), 0, max(mediaLength - 1, 0));
  mediaAtMs = now;
  scrubMs = now | 1;
  scrubSent = false;
  dirty = true;
}

void timerRun(int seconds) {
  timerEndMs = millis() + seconds * 1000u;
  timerRunning = true;
}

void timerTap() {
  if (!timerTotalS) timerRun(timerTotalS = timerSetS);
  else if (timerRunning) {
    timerLeftS = timerSeconds();
    timerRunning = false;
  } else timerRun(timerLeftS);
}

// Whole minutes; turning a started timer below zero cancels it.
void timerTurn(int steps) {
  if (!timerTotalS) {
    timerSetS = constrain(timerSetS + steps * 60, 60, TIMER_MAX_S);
    return;
  }
  int left = min(timerSeconds() + steps * 60, TIMER_MAX_S);
  if (left <= 0) {
    timerTotalS = 0;
    timerRunning = false;
    return;
  }
  timerTotalS = max(timerTotalS, left);
  if (timerRunning) timerRun(left);
  else timerLeftS = left;
}

// The PC plays the sound between RING and STOP.
void startRinging(const char *label) {
  strlcpy(ringLabel, label, sizeof ringLabel);
  ringing = dirty = true;
  ringStart = lastActivity = millis();
  ringBuzz = 0;
  if (haveData) Serial.println("RING");
}

void stopRinging() {
  ringing = false;
  dirty = true;
  lastActivity = millis();
  if (haveData) Serial.println("STOP");
}

void openGame(Game *g) {
  game = g;
  panel = PANEL_NONE;
  game->open();
  showVolume = showNote = false;
  dirty = true;
}

void saveGames() {
  settings.putInt("orbitBest", orbit.best);
  settings.putInt("tilesBest", tiles.best);
  settings.putInt("tilesScore", tiles.score);
  settings.putBytes("tilesBoard", tiles.board, sizeof tiles.board);
}

void closeGame() {
  game = nullptr;
  saveGames();
  haptic(EFFECT_CLICK);
  dirty = true;
}

void deckMove(int steps) {
  deckTarget = constrain(deckTarget + steps, 0, max(deckCount - 1, 0));
  dirty = true;
}

void deckPress(int index) {
  if (index < 0 || index >= deckCount || !haveData) return;
  deckTarget = index;
  deckPressedAt = millis() | 1;
  dirty = true;
  haptic(EFFECT_CLICK);
  Serial.printf("BTN %d\n", index);
}

void sendKey(uint16_t usage);
void slideTo(int step, bool vertical = false);

// Copies the next tab-separated field; returns whether it changed.
bool takeField(char *&rest, char *out, size_t size) {
  // Not strsep(): the chip's ROM version returns null for an empty last field.
  const char *field = rest ? rest : "";
  char *tab = rest ? strchr(rest, '\t') : nullptr;
  if (tab) *tab++ = 0;
  rest = tab;
  if (!strncmp(out, field, size - 1)) return false;
  strlcpy(out, field, size);
  return true;
}

bool takeIcon(char *&rest, int &icon) {
  char number[4] = "";
  takeField(rest, number, sizeof number);
  int before = icon;
  icon = atoi(number);
  return icon != before;
}

void parseLine(char *line) {
  if (line[0] == 'S') {
    Stats s;
    if (sscanf(line + 1, "%d %d %d %d %d %d", &s.cpu, &s.cpuTemp, &s.ram, &s.ramTenthsGb, &s.gpu, &s.gpuTemp) != 6) return;
    stats = s;
    if (page == PAGE_STATS && !showVolume) dirty = true;
  } else if (line[0] == 'V') {
    int v, m;
    if (sscanf(line + 1, "%d %d", &v, &m) != 2) return;
    bool changed = v != volume || (m != 0) != muted, first = volume < 0;
    volume = v;
    muted = m != 0;
    if (changed && !first) touchVolume();
  } else if (line[0] == 'M' && line[1] == ' ') {
    char *tab = strchr(line, '\t');
    if (!tab) return;
    *tab = 0;
    if (strcmp(title, line + 2) || strcmp(artist, tab + 1)) {
      strlcpy(title, line + 2, sizeof title);
      strlcpy(artist, tab + 1, sizeof artist);
      if (showVolume || page == PAGE_MEDIA) dirty = true;
    }
  } else if (line[0] == 'J' && line[1] == ' ') {
    int at, length, playing, seek;
    if (sscanf(line + 2, "%d %d %d %d", &at, &length, &playing, &seek) != 4) return;
    if ((playing != 0) != mediaPlaying || length != mediaLength || (seek != 0) != mediaCanSeek) dirty = true;
    if (!scrubMs) {  // the player catches up with a scrub a little later
      mediaAt = at;
      mediaAtMs = millis();
    }
    mediaPlaying = playing;
    mediaLength = length;
    mediaCanSeek = seek && length > 0 && at >= 0;
  } else if (line[0] == 'F' && line[1] == ' ') {
    char *rest = line + 2;
    bool changed = false;
    for (Day &d : forecast) {
      changed |= takeField(rest, d.name, sizeof d.name);
      changed |= takeField(rest, d.high, sizeof d.high);
      changed |= takeField(rest, d.low, sizeof d.low);
      changed |= takeField(rest, d.chance, sizeof d.chance);
      changed |= takeIcon(rest, d.icon);
    }
    if (changed && page == PAGE_FORECAST && !showVolume) dirty = true;
  } else if (line[0] == 'U' && line[1] == ' ') {
    char *rest = line + 2, five[8] = "", seven[8] = "";
    takeField(rest, five, sizeof five);
    bool changed = takeField(rest, usage.fiveReset, sizeof usage.fiveReset);
    takeField(rest, seven, sizeof seven);
    changed |= takeField(rest, usage.sevenReset, sizeof usage.sevenReset);
    changed |= takeField(rest, usage.note, sizeof usage.note);
    int f = five[0] ? atoi(five) : -1, s = seven[0] ? atoi(seven) : -1;
    changed |= f != usage.fiveHour || s != usage.sevenDay;
    usage.fiveHour = f;
    usage.sevenDay = s;
    if (changed && page == PAGE_CLAUDE && !showVolume) dirty = true;
  } else if (line[0] == 'A' && line[1] == ' ') {
    startRinging(line + 2);
  } else if (line[0] == 'T' && line[1] == ' ') {
    int seconds = atoi(line + 2);
    if (seconds <= 0) return;
    timerRun(timerTotalS = min(seconds, TIMER_MAX_S));
    if (game) closeGame();
    sliding = false;
    panel = PANEL_NONE;
    if (launcherPosition(PAGE_TIMER) >= 0) page = PAGE_TIMER;
    showVolume = showNote = false;
    lastActivity = millis();
    dirty = true;
  } else if (line[0] == 'D' && line[1] == ' ') {
    char *rest = line + 2;
    int count = 0;
    bool changed = false;
    while (rest && *rest && count < DECK_MAX) {
      changed |= takeField(rest, deckLabels[count], sizeof deckLabels[0]);
      count++;
    }
    if (changed || count != deckCount) {
      deckCount = count;
      deckMove(0);
    }
  } else if (line[0] == 'K' && line[1] == ' ') {
    sendKey(strtol(line + 2, nullptr, 16));
  } else if (line[0] == 'G' && line[1] == ' ') {  // for testing: open a game, 0 = leave
    if (line[2] == '0' && game) closeGame();
    else if (line[2] != '0') openGame(line[2] == '1' ? (Game *)&orbit : &tiles);
  } else if (line[0] == 'X' && line[1] == ' ') {  // for testing: slide a page (1, -) or a panel (u, d)
    if (line[2] == 'u' || line[2] == 'd') slideTo(line[2] == 'u' ? 1 : -1, true);
    else slideTo(line[2] == '-' ? -1 : 1);
  } else if (line[0] == 'Y' && line[1] == ' ') {  // for testing: turn the knob
    knobSteps += atoi(line + 2);
  } else if (line[0] == 'H') {  // for testing: "H x y" taps the dice there, "H" tries each 5000 times
    int x, y;
    if (sscanf(line + 1, "%d %d", &x, &y) == 2) {
      diceTap(x, y);
      return;
    }
    for (int i = 0; i < DICE; i++) {
      int low = 1000, high = 0, sum = 0;
      for (int k = 0; k < 5000; k++) {
        const int v = rollDie(i);
        low = min(low, v), high = max(high, v), sum += v;
      }
      Serial.printf("DICE d%d %d-%d mean %.2f, showing %d\n", DICE_SIDES[i], low, high, sum / 5000.0f, diceShown[i]);
    }
  } else if (line[0] == '?') {
    Serial.printf("FRAME %lu ms, usb %s, drawing %lu us, sliding %lu us, page %d panel %d\n", (unsigned long)frameMs, usbOnTop ? "top" : "bottom", (unsigned long)drawUs,
                  (unsigned long)slideUs, page, (int)panel);
  } else if (line[0] == 'R' && line[1] == ' ') {
    const bool top = line[2] == '1';
    if (top == usbOnTop) return;
    settings.putBool("usbOnTop", usbOnTop = top);
    lcd->setRotation(usbOnTop ? 2 : 0);
    lastActivity = millis();
    dirty = true;
  } else if (line[0] == 'P' && line[1] == ' ') {
    setPages(line + 2);
  } else if (line[0] == 'N' && line[1] == ' ') {
    memmove(notes + 1, notes, sizeof(Note) * (NOTES_KEPT - 1));
    char *rest = line + 2;
    takeField(rest, notes[0].app, sizeof notes[0].app);
    takeField(rest, notes[0].title, sizeof notes[0].title);
    takeField(rest, notes[0].body, sizeof notes[0].body);
    unread++;
    if (!game && !quiet) {
      lastActivity = noteShownAt = millis();
      showNote = dirty = true;
      haptic(EFFECT_NOTE);
    }
  } else if ((line[0] == 'C' || line[0] == 'W') && line[1] == ' ') {
    char *rest = line + 2;
    bool changed;
    if (line[0] == 'C') {
      changed = takeField(rest, wall.time, sizeof wall.time);
      changed |= takeField(rest, wall.ampm, sizeof wall.ampm);
      changed |= takeField(rest, wall.date, sizeof wall.date);
      changed |= takeField(rest, wall.day, sizeof wall.day);
      changed |= takeField(rest, wall.city, sizeof wall.city);
    } else {
      changed = takeField(rest, wall.temp, sizeof wall.temp);
      changed |= takeField(rest, wall.sky, sizeof wall.sky);
      changed |= takeField(rest, wall.range, sizeof wall.range);
      changed |= takeIcon(rest, wall.icon);
    }
    if (changed && page != PAGE_SCROLL && !showVolume) dirty = true;
  } else {
    return;
  }
  if (!haveData) dirty = true;
  haveData = true;
  lastData = millis();
}

void readSerial() {
  static char line[300];
  static size_t len = 0;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n') {
      line[len] = 0;
      parseLine(line);
      len = 0;
    } else if (len < sizeof line - 1) {
      line[len++] = c;
    }
  }
}

void drawPage(uint16_t *into, int p) {
  Ui ui(into);
  if (p == PAGE_NOTES) ui.notes(notes, unread);
  else if (p == PAGE_TIMER)
    ui.timer(timerSeconds(), timerTotalS ? timerTotalS : timerSetS, timerTotalS > 0, timerRunning);
  else if (p == PAGE_GAMES) ui.gamesMenu(orbit.best, tiles.best);
  else if (p == PAGE_DICE) drawDice(ui);
  else if (p == PAGE_SCROLL) ui.scroll(scrollPosition, scrollSpeed);
  else if (!haveData) ui.message("Waiting for PC");
  else if (p == PAGE_MEDIA) ui.media(title, artist, mediaPlaying, mediaSeconds(), mediaLength, mediaCanSeek);
  else if (p == PAGE_DECK) ui.deck(deckLabels, deckCount, deckScroll, deckPressedAt);
  else if (p == PAGE_CLAUDE) ui.usage(usage);
  else if (p == PAGE_FORECAST) ui.forecast(wall, forecast);
  else if (p == PAGE_HOME) ui.clock(wall);
  else ui.stats(stats);
  ui.topLine(unread, haveData && p != PAGE_HOME && p != PAGE_SCROLL && p != PAGE_DICE ? wall.time : "");
  ui.pageDots(pagePosition(p), pageCount, p == PAGE_MEDIA && title[0] && haveData ? MEDIA_DOTS_Y : 347);
}

void drawPanel(uint16_t *into, Panel which) {
  Ui ui(into);
  if (which == PANEL_QUICK) ui.quickSettings(brightness, vibrate, quiet);
  else ui.launcher(launcherOrder, launcherCount, launcherSelected);
}

void draw() {
  if (!frame) return;
  Ui ui(frame);
  if (ringing || showNote) {
    if (ringing) ui.ringing(ringLabel);
    else ui.notePopup(notes[0]);
    lcd->draw16bitRGBBitmap(0, 0, frame, SCREEN, SCREEN);
    return;
  }
  if (game) {
    uint32_t t0 = micros();
    game->draw(ui);
    drawUs = micros() - t0;
    lcd->draw16bitRGBBitmap(0, 0, frame, SCREEN, SCREEN);
    return;
  }
  if (panel) {
    drawPanel(frame, panel);
  } else if (showVolume) {
    if (volume >= 0) ui.volume(volume, muted, mediaPlaying ? title : "", artist);
    else ui.message("Volume");  // the PC has not reported a level
    ui.topLine(unread, "");
    ui.pageDots(pagePosition(page), pageCount);
  } else {
    drawPage(frame, page);
  }
  lcd->draw16bitRGBBitmap(0, 0, frame, SCREEN, SCREEN);
}

int neighbour(int step) {
  const int at = pagePosition(page);
  if (at < 0) return pageOrder[step > 0 ? 0 : pageCount - 1];  // from a launcher-only page
  return pageOrder[(at + step + pageCount) % pageCount];
}

bool canSwipePages() { return !panel && (pageCount > 1 || pagePosition(page) < 0); }

// Which way (-1 = down, 1 = up) the screen may be dragged: open a panel, or put it back.
bool panelStepAllowed(int step) { return !panel || (panel == PANEL_QUICK ? step > 0 : step < 0); }

void drawSide(int side) {
  if (!slideVertical) return drawPage(sideFrame[side], neighbour(side ? 1 : -1));
  if (panel) return drawPage(sideFrame[side], page);
  if (side) launcherSelected = max(launcherPosition(page), 0);
  drawPanel(sideFrame[side], side ? PANEL_LAUNCHER : PANEL_QUICK);
}

void slideBegin(bool vertical = false) {
  slideVertical = vertical;
  sliding = slideHeld = true;
  slideX = slideTarget = 0;
  sideReady[0] = sideReady[1] = false;
  showVolume = showNote = false;
}

// Let go: settle on what is right or below (1), left or above (-1), or back (0).
void slideRelease(int step) {
  slideHeld = false;
  slideTarget = -step * SCREEN;
  if (step) haptic(EFFECT_TICK);
}

void slideTo(int step, bool vertical) {
  if (game || ringing || sliding) return;
  if (vertical ? !panelStepAllowed(step) : !canSwipePages()) return;
  slideBegin(vertical);
  slideRelease(step);
}

void slideFinish() {
  if (slideTarget != 0) {
    const int step = slideTarget < 0 ? 1 : -1, side = step > 0;
    if (slideVertical) {
      panel = panel ? PANEL_NONE : step > 0 ? PANEL_LAUNCHER : PANEL_QUICK;
    } else {
      page = neighbour(step);
      pageChosen = true;
    }
    if (sideReady[side]) std::swap(frame, sideFrame[side]);
  }
  sliding = false;
  dirty = true;  // with what changed meanwhile
}

void slideDraw() {
  if (!frame || !sideFrame[0] || !sideFrame[1]) return;
  const uint32_t t0 = micros();
  const int offset = constrain((int)lroundf(slideX), -SCREEN, SCREEN), side = offset < 0;
  if (offset && !sideReady[side]) {
    drawSide(side);
    sideReady[side] = true;
  }
  // Both pages go straight to the screen, a few rows at a time.
  constexpr int ROWS = 2;
  static uint16_t rows[ROWS * SCREEN];
  const int moved = abs(offset);
  lcd->startWrite();
  lcd->writeAddrWindow(0, 0, SCREEN, SCREEN);
  for (int y = 0; y < SCREEN; y += ROWS) {
    for (int k = 0; k < ROWS; k++) {
      uint16_t *out = rows + k * SCREEN;
      if (slideVertical) {
        const int from = y + k - offset;
        memcpy(out, from < 0 ? sideFrame[0] + (from + SCREEN) * SCREEN
                    : from < SCREEN ? frame + from * SCREEN : sideFrame[1] + (from - SCREEN) * SCREEN, SCREEN * 2);
        continue;
      }
      const uint16_t *here = frame + (y + k) * SCREEN, *there = sideFrame[side] + (y + k) * SCREEN;
      if (side) {
        memcpy(out, here + moved, (SCREEN - moved) * 2);
        memcpy(out + SCREEN - moved, there, moved * 2);
      } else {
        memcpy(out, there + SCREEN - moved, moved * 2);
        memcpy(out + moved, here, (SCREEN - moved) * 2);
      }
    }
    bus->writePixels(rows, ROWS * SCREEN);
  }
  lcd->endWrite();
  slideUs = micros() - t0;
}

void updateBacklight() {
  static int current = -1;
  const int bright = max(brightness * 255 / 100, 8);
  int target = millis() - lastActivity < DIM_AFTER_MS ? bright : max(bright / (haveData ? 3 : 12), 4);
  if (target != current) ledcWrite(PIN_BACKLIGHT, current = target);
}

void sendKey(uint16_t usage) {
  if (!hid.ready()) return;
  consumer.press(usage);
  consumer.release();
}

bool readTouch(bool &down, int &x, int &y) {
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0x02);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(TOUCH_ADDR, (uint8_t)5) != 5) return false;
  uint8_t d[5];
  for (uint8_t &b : d) b = Wire.read();
  down = (d[0] & 0x0F) != 0;
  x = ((d[1] & 0x0F) << 8) | d[2];
  y = ((d[3] & 0x0F) << 8) | d[4];
  if (usbOnTop) {
    x = SCREEN - 1 - x;
    y = SCREEN - 1 - y;
  }
  return true;
}

void panelTap(int x, int y) {
  lastActivity = millis();
  if (panel == PANEL_LAUNCHER) {
    const int i = Ui::launcherHit(x, y, launcherCount);
    if (i < 0) return;
    page = launcherOrder[i];
    pageChosen = true;
    haptic(EFFECT_CLICK);
    slideTo(-1, true);
    return;
  }
  const int button = Ui::quickHit(x, y);
  if (button < 0) return;
  if (button == 0) settings.putBool("vibrate", vibrate = !vibrate);
  if (button == 1) settings.putBool("quiet", quiet = !quiet);
  haptic(EFFECT_CLICK);
  dirty = true;
}

void pollTouch() {
  static bool wasDown = false, moved = false;
  static bool used = false;  // this touch already did something in a game
  static int startX, startY, lastX, lastY;
  static uint32_t startMs, lastMs;
  static enum { NO_DRAG, DRAG_PAGES, DRAG_PANEL, DRAG_LIST, DRAG_NOTHING } drag;
  static int dragX, dragY;         // where the drag began
  static float dragScroll, vx, vy;  // pixels a second
  bool down;
  int x, y;
  if (!readTouch(down, x, y)) return;
  const uint32_t touchMs = millis();
  if (down && wasDown && touchMs > lastMs) {
    vx = vx * 0.6f + 0.4f * 1000 * (x - lastX) / (touchMs - lastMs);
    vy = vy * 0.6f + 0.4f * 1000 * (y - lastY) / (touchMs - lastMs);
  }
  if (down) {
    lastX = x;
    lastY = y;
    lastMs = touchMs;
  }
  if (down && !wasDown) {
    startX = x;
    startY = y;
    startMs = millis();
    moved = used = false;
    drag = NO_DRAG;
    vx = vy = 0;
    if (sliding) slideFinish();
    if (page == PAGE_DECK && !panel && fabsf(deckTarget - deckScroll) > 0.15f) {  // caught while moving: not a tap
      deckTarget = lroundf(deckScroll);
      moved = true;
    }
  } else if (down && game && !ringing) {
    int dx = x - startX, dy = y - startY;
    if (abs(dx) > TAP_MAX_MOVE || abs(dy) > TAP_MAX_MOVE) moved = true;
    if (used) {
    } else if (max(abs(dx), abs(dy)) > GAME_SWIPE_MOVE) {
      used = true;
      if (abs(dx) > abs(dy)) game->swipe(dx > 0 ? 1 : -1, 0);
      else game->swipe(0, dy > 0 ? 1 : -1);
    } else if (!moved && millis() - startMs > GAME_HOLD_MS) {
      used = true;
      closeGame();
    }
  } else if (down) {
    if (drag == NO_DRAG && !ringing && max(abs(x - startX), abs(y - startY)) > DRAG_START_MOVE) {
      dragX = x;
      dragY = y;
      dragScroll = deckScroll;
      if (abs(x - startX) > abs(y - startY)) {
        drag = canSwipePages() ? DRAG_PAGES : DRAG_NOTHING;
        if (drag == DRAG_PAGES) slideBegin();
      } else {
        // The controller's list scrolls, except from the screen's edges.
        const bool edge = y > startY ? startY < 56 : startY > SCREEN - 56;
        drag = page == PAGE_DECK && !panel && !showNote && !showVolume && !edge ? DRAG_LIST : DRAG_PANEL;
        deckHeld = drag == DRAG_LIST;
        if (drag == DRAG_PANEL) slideBegin(true);
      }
    }
    if (drag != NO_DRAG) {
      moved = true;
      lastActivity = millis();
    }
    if (drag == DRAG_PAGES && sliding) slideX = x - dragX;
    if (drag == DRAG_PANEL && sliding) {
      slideX = y - dragY;
      if (!panelStepAllowed(slideX < 0 ? 1 : -1)) slideX = 0;
    }
    if (drag == DRAG_LIST) {
      float to = dragScroll - (y - dragY) / (float)DECK_STEP, last = max(deckCount - 1, 0);
      deckScroll = to < 0 ? to * 0.35f : to > last ? last + (to - last) * 0.35f : to;  // gives a little at the ends
      dirty = true;
    }
  } else if (wasDown) {
    deckHeld = false;
    if (ringing) {
      stopRinging();
    } else if (panel && !showNote && drag == NO_DRAG && !moved) {
      panelTap(startX, startY);
    } else if (used) {
      // done while the finger was down
    } else if (game) {
      if (!moved) game->tap(startX, startY);
    } else if (drag == DRAG_PAGES || drag == DRAG_PANEL) {
      const float reach = slideX + (slideVertical ? vy : vx) * 0.12f;  // where a flick would carry it
      if (sliding) slideRelease(slideX < 0 && reach < -SCREEN / 3 ? 1 : slideX > 0 && reach > SCREEN / 3 ? -1 : 0);
    } else if (drag == DRAG_LIST) {
      deckTarget = constrain((int)lroundf(deckScroll - vy * 0.15f / DECK_STEP), 0, max(deckCount - 1, 0));
    } else if (!moved && millis() - startMs <= TAP_MAX_MS) {
      haptic(EFFECT_CLICK);
      if (showNote || page == PAGE_NOTES) {  // popup: seen that one; page: clear all
        unread = showNote ? unread - 1 : 0;
        showNote = false;
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_HOME && !showVolume) {
        touchVolume();
      } else if (page == PAGE_DECK) {
        deckPress(deckTarget + lroundf((startY - SCREEN / 2) / (float)DECK_STEP));
        lastActivity = millis();
      } else if (page == PAGE_MEDIA) {
        Serial.printf("MEDIA %s\n", startX < 138 ? "previous" : startX > 222 ? "next" : "play");
        lastActivity = millis();
      } else if (page == PAGE_DICE) {
        diceTap(startX, startY);
        lastActivity = millis();
      } else if (page == PAGE_GAMES) {
        openGame(startY < 178 ? (Game *)&orbit : &tiles);
        lastActivity = millis();
      } else if (page == PAGE_TIMER) {
        if (timerTotalS && startX < TIMER_CANCEL_MAX_X && startY > TIMER_BUTTONS_Y) {
          timerTotalS = 0;
          timerRunning = false;
        } else {
          timerTap();
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SCROLL) {
        int wanted = constrain(scrollSpeed + (startX < SCREEN / 2 ? -1 : 1), 1, SCROLL_SPEED_MAX);
        if (wanted != scrollSpeed) settings.putInt("scrollSpeed", scrollSpeed = wanted);
        lastActivity = millis();
        dirty = true;
      } else {
        sendKey(CONSUMER_CONTROL_MUTE);
        touchVolume();
      }
    }
  }
  wasDown = down;
}

void setup() {
  pinMode(PIN_KNOB_CW, INPUT_PULLUP);
  pinMode(PIN_KNOB_CCW, INPUT_PULLUP);

  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(10);
  digitalWrite(PIN_TOUCH_RST, HIGH);
  delay(60);
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  Wire.beginTransmission(TOUCH_ADDR);  // keep the touch chip awake for polling
  Wire.write(0xFE);
  Wire.write(0x01);
  Wire.endTransmission();

  hapticBegin();

  settings.begin("knob");
  srand(esp_random());
  brightness = constrain(settings.getInt("brightness", 80), 5, 100);
  vibrate = settings.getBool("vibrate", true);
  quiet = settings.getBool("quiet", false);
  usbOnTop = settings.getBool("usbOnTop", true);
  orbit.best = settings.getInt("orbitBest", 0);
  tiles.best = settings.getInt("tilesBest", 0);
  tiles.score = settings.getInt("tilesScore", 0);
  settings.getBytes("tilesBoard", tiles.board, sizeof tiles.board);
  scrollSpeed = constrain(settings.getInt("scrollSpeed", 1), 1, SCROLL_SPEED_MAX);

  lcd->begin(80000000);
  lcd->setRotation(usbOnTop ? 2 : 0);
  lcd->fillScreen(0);
  ledcAttach(PIN_BACKLIGHT, 20000, 8);
  for (uint16_t **f : {&frame, &sideFrame[0], &sideFrame[1]}) *f = (uint16_t *)ps_malloc(SCREEN * SCREEN * sizeof(uint16_t));

  consumer.begin();
  mouse.begin();
  USB.begin();
  xTaskCreate(knobTask, "knob", 2048, nullptr, 5, nullptr);
}

void loop() {
  static uint32_t brightnessChangedAt = 0;
  int steps = knobSteps.exchange(0);
  if (steps) {
    if (game != &orbit) haptic(EFFECT_TICK);
    if (ringing) {
      stopRinging();
      steps = 0;
    } else if (game == &orbit) {
      game->turn(steps);
      steps = 0;
    } else if (game) {
      // the volume, without its screen
    } else if (panel) {
      if (panel == PANEL_QUICK) {
        brightness = constrain(brightness + steps * 5, 5, 100);
        brightnessChangedAt = millis() | 1;
      } else {
        launcherSelected = constrain(launcherSelected + steps, 0, launcherCount - 1);
      }
      steps = 0;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_DECK) {
      deckMove(steps);
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
    } else if (page == PAGE_MEDIA && mediaCanSeek && title[0] && !showVolume) {
      mediaScrub(steps);
      steps = 0;
      showNote = false;
      lastActivity = millis();
    } else if (page == PAGE_TIMER) {
      timerTurn(steps);
      steps = 0;
      showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_SCROLL) {
      if (hid.ready()) mouse.move(0, 0, constrain(-steps * scrollSpeed, -127, 127));  // clockwise = down
      scrollPosition = ((scrollPosition + steps) % 24 + 24) % 24;
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else {
      touchVolume();
    }
  }
  for (; steps > 0; steps--) sendKey(CONSUMER_CONTROL_VOLUME_INCREMENT);
  for (; steps < 0; steps++) sendKey(CONSUMER_CONTROL_VOLUME_DECREMENT);

  if (brightnessChangedAt && millis() - brightnessChangedAt > 1500) {  // save once it has settled
    settings.putInt("brightness", brightness);
    brightnessChangedAt = 0;
  }
  if (panel && !sliding && !ringing && millis() - lastActivity > PANEL_CLOSE_MS) slideTo(panel == PANEL_QUICK ? 1 : -1, true);

  static uint32_t lastTouch = 0;
  if (millis() - lastTouch >= 15) {
    lastTouch = millis();
    pollTouch();
  }

  readSerial();
  if (haveData && millis() - lastData > DATA_STALE_MS) {
    haveData = false;
    volume = -1;
    dirty = true;
  }
  if (showVolume && millis() - volumeShownAt > VOLUME_SHOW_MS) {
    showVolume = false;
    dirty = true;
  }
  if (scrubMs && !scrubSent && millis() - scrubMs > SCRUB_SEND_MS) {
    Serial.printf("SEEK %d\n", mediaSeconds());
    scrubSent = true;
  }
  if (scrubMs && millis() - scrubMs > SCRUB_HOLD_MS) scrubMs = 0;
  if (page == PAGE_MEDIA && !panel && !game && !showVolume) {
    static int shownAt = -1;
    if (mediaSeconds() != shownAt) dirty = true;
    shownAt = mediaSeconds();
  }
  diceStep();
  if (timerRunning) {
    static int shown = -1;
    int left = timerSeconds();
    if (left != shown) {
      shown = left;
      if (page == PAGE_TIMER) dirty = true;
    }
    if (left == 0) {
      timerRunning = false;
      timerTotalS = 0;
      startRinging("Timer done");
    }
  }
  if (ringing) {
    lastActivity = millis();
    if (millis() - ringStart > RING_MAX_MS) {
      stopRinging();
    } else if (!ringBuzz || millis() - ringBuzz > RING_BUZZ_MS) {
      ringBuzz = millis();
      haptic(EFFECT_ALARM);
    }
  }
  if (showNote && millis() - noteShownAt > NOTE_SHOW_MS) {
    showNote = false;
    dirty = true;
  }
  if (deckPressedAt && millis() - deckPressedAt > DECK_LIT_MS) {
    deckPressedAt = 0;
    dirty = true;
  }
  static uint32_t lastStep = 0;
  uint32_t now = millis();
  if (game && !ringing) {
    lastActivity = now;
    if (game->step(min(now - lastStep, (uint32_t)50) / 1000.0f)) dirty = true;
    const uint8_t effects[] = {0, EFFECT_TICK, EFFECT_CLICK, EFFECT_NOTE};
    if (game->buzz) haptic(effects[game->buzz]);
    game->buzz = BUZZ_NONE;
  }
  const float dt = min(now - lastStep, (uint32_t)50) / 1000.0f;
  if (!deckHeld && deckScroll != deckTarget) {
    deckScroll += (deckTarget - deckScroll) * (1 - expf(-dt * 16));
    if (fabsf(deckTarget - deckScroll) < 0.01f) deckScroll = deckTarget;
    if (page == PAGE_DECK && !panel) dirty = true;
  }
  if (sliding && (ringing || game)) {
    sliding = false;
    dirty = true;
  } else if (sliding) {
    static float drawnAt = 0;
    if (!slideHeld) slideX += (slideTarget - slideX) * (1 - expf(-dt * 18));
    if (!slideHeld && fabsf(slideTarget - slideX) < 2) {
      slideFinish();
    } else if (slideX != drawnAt) {
      drawnAt = slideX;
      slideDraw();
    }
  }
  lastStep = now;
  if (dirty && !sliding) {
    dirty = false;
    draw();
    frameMs = millis() - now;
  }
  updateBacklight();
  delay(1);
}
