// USB volume knob for the Waveshare ESP32-S3-Knob-Touch-LCD-1.8.
// Drag up for the menu of pages, down for the notifications and quick settings (tap brightness, turn the knob, tap OK).
// Turning changes the volume and tapping mutes, except on these pages:
//   home           clock and weather; a tap brings up the volume, a second one mutes. A tap on the time opens the timer
//                  (turn = minutes, tap = start/pause, or the cancel button) and one on the weather the forecast
//                  (swipe sideways to go back)
//   now playing    turn = volume, tap = previous, play/pause or next; a tap on the title opens the scrub screen
//   scrub          the cover, turn = move through the track, tap = play/pause, swipe sideways to go back
//   dice           tap one = roll it, tap the middle = again
//   settings       turn = go through the list, tap the middle one to change it (the knob is not volume here)
//   scroll         touchpad: slide = move the pointer, tap = left click; turn = mouse wheel (the knob is not volume here)
// host/knob_stats.py on the PC sends what the screen shows; its docstring has the
// line format.
#include <Arduino.h>
#include <Preferences.h>
#include <SD_MMC.h>
#include <Wire.h>
#include <Arduino_GFX_Library.h>
#include <ESP_I2S.h>
#include <atomic>
#include <utility>
#include "USB.h"
#include "USBHID.h"
#include "USBHIDConsumerControl.h"
#include "USBHIDKeyboard.h"
#include "USBHIDMouse.h"
#include "ui.h"
#include "net.h"
#include "ble.h"
#include <JPEGDEC.h>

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
// The swipes for the app menu (up) and notifications (down) start in the same place on every screen: from the bottom or top edge.
constexpr int EDGE_TOP = 90, EDGE_BOTTOM = 270;

USBHID hid;
USBHIDConsumerControl consumer;
USBHIDMouse mouse;
USBHIDKeyboard pcKeyboard;  // the keyboard button on the touchpad page types on the PC
bool pcKeys = false;         // that keyboard is open
bool padKeyPressed = false;  // a finger is on its button
std::atomic<int> knobSteps{0};

Arduino_DataBus *bus =
    new Arduino_ESP32QSPI(PIN_LCD_CS, PIN_LCD_SCK, PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3);
bool bluetoothFirst = false;  // which link to use when both are there: USB by default
bool showUsage = true;  // the Claude limits as bars round the clock
bool usbOnTop = true;  // turns the picture and touch half way round
Arduino_TFT *lcd = new Arduino_ST77916(bus, PIN_LCD_RST, 0, true, SCREEN, SCREEN, 0, 0, 0, 0,
                                       st77916_150_init_operations, sizeof(st77916_150_init_operations));
uint16_t *frame = nullptr;

int page = PAGE_HOME;
Preferences settings;
Stats stats;
Clock wall;
Day forecast[FORECAST_DAYS];
Usage usage;
Net net;
NetWeather netWeather;  // the latest from the knob's own WiFi

constexpr int TIMER_MAX_S = 99 * 60;
int timerSetS = 5 * 60;    // what an unstarted timer shows
int timerTotalS = 0;       // 0 = not started
int timerLeftS = 0;        // while paused
uint32_t timerEndMs = 0;   // while running
bool timerRunning = false;
bool timerView = false;    // the timer is showing in place of the clock
bool forecastView = false;  // so is the forecast
int settingsSelected = 0;  // the setting the knob has chosen
enum Flow { FLOW_NONE, FLOW_SCAN, FLOW_LIST, FLOW_PASSWORD, FLOW_WIFI, FLOW_SECURITY, FLOW_NAME, FLOW_BT, FLOW_PAIRCODE };  // the Wi-Fi menu and joining a network, from the settings page
Flow flow = FLOW_NONE;
int listSelected = 0, chosen = 0;  // chosen: the network picked from the list, -1 for one typed in (hidden)
char hiddenName[33] = "";  // the name typed for a hidden network
float listScroll = 0;
char typed[64] = "";
int keyGroup = -1, keyMode = 0, keyHot = -1;
bool keyShow = false;  // the password in plain text  // the keyboard: the group open (-1 for the nine), and capitals
float settingsScroll = 0;  // the one in the middle of the list; between two while it glides
bool scrubView = false;     // now playing shows the scrub screen, with the cover

// The cover of what is playing, sent by the PC as 16 bit pixels (at most ART_MAX either way).
constexpr int ART_MAX = 128;
uint16_t *artPixels = nullptr;
int artW = 0, artH = 0;
size_t artBytes = 0;   // received so far
bool artReady = false;

uint32_t frameMs = 0;  // how long the last picture took
// Pages sliding under the finger, or settling after it.
bool clockUnderReady = false;  // the clock is drawn in sideFrame[0] for when the forecast or timer is swiped off it
char clockUnderTime[8] = "";
uint32_t clockUnderMs = 0;
bool slideToPage = false;  // the sideways slide is a page change with the ring: the new page is in clockFrame, and is the page once it lands
int slidePage = 0;
bool sliding = false, slideHeld = false, slideSideways = false;  // sideways: the forecast or timer being swiped away off the clock
float slideX = 0, slideTarget = 0;  // offset of what is on screen, right or down
uint16_t *sideFrame[2] = {};        // the notification panel (what comes in from the top) and the app menu (from the bottom), drawn ahead of time
uint16_t *clockFrame = nullptr;     // the clock under the forecast or timer
uint32_t sideKey[2] = {};           // what each side frame holds (a hash of what it shows); 0 = nothing worth keeping
uint32_t panelSerial = 0;           // counts panel openings: the page behind an open panel is drawn once per opening
bool fingerDown = false;
bool edgeTouch = false;  // a finger that began in the top or bottom band: a panel swipe may follow, so nothing slow is drawn meanwhile
uint32_t slideUs = 0;               // how long the last sliding picture took

enum Panel { PANEL_NONE, PANEL_QUICK, PANEL_LAUNCHER } panel = PANEL_NONE;
bool adjusting = false;  // in the quick panel: the knob is turning the brightness
int launcherSelected = 0;  // the page the radial menu is on
// What the knob is connected to. USB: the computer has set up its USB side (a plain charger does not do that), kept steady across short
// gaps. Bluetooth: something is connected to it. With both, the preferred one (a setting) carries the keyboard, mouse and volume.
// Pages that need a computer are hidden from the menu, and the ring skips them, while there is no link; the camera needs the phone app.
bool usbUp = false, linkUp = false;  // linkUp: a computer is there (USB, or Bluetooth when the knob is set to be a computer's)
bool phoneUp = false;  // a phone is connected (Bluetooth set to be a phone's)
uint32_t linkSeenAt = 0;
BleLink ble;
bool appUp = false;  // the phone's companion app is connected over Bluetooth, and has said so
char phoneName[24] = "";
// The camera screen: the phone's camera settings as it last said them, the photo it sent, and whether that photo is showing.
Ui::CameraView cam;  // timer is saved ("camTimer"); the shutter is the volume-up key
bool cameraReview = false, photoHave = false;
int cameraPressed = -1;  // the wedge a finger is on
bool cameraAsking = false;  // the shutter was pressed and the phone has been asked whether its camera is open
uint32_t cameraAskedAt = 0;
uint32_t cameraCountEnd = 0, cameraNoteUntil = 0, cameraTakenUntil = 0;  // when a self-timer ends; how long "Photo deleted" shows; the shutter's flash
constexpr size_t PHOTO_MAX = 61440;
uint8_t *photoBuf = nullptr;
uint16_t *photoPixels = nullptr;  // SCREEN x SCREEN, RGB565
size_t photoLeft = 0, photoGot = 0;
JPEGDEC jpeg;
bool useBle() { return ble.connected() && !ble.phoneMode() && (!usbUp || bluetoothFirst); }
bool canSend() { return useBle() ? true : hid.ready(); }
const char *linkName() {
  static char text[40];
  if (phoneUp && !usbUp) {
    snprintf(text, sizeof text, "Phone · %s", appUp && phoneName[0] ? phoneName : ble.peer());
    return text;
  }
  if (!linkUp) return "Not connected";
  if (useBle()) {
    snprintf(text, sizeof text, "Bluetooth · %s", appUp && phoneName[0] ? phoneName : ble.peer());
    return text;
  }
  return "USB";
}
void sendMouse(int dx, int dy, int wheel) {
  if (useBle()) ble.mouseMove(dx, dy, wheel);
  else if (hid.ready()) mouse.move(constrain(dx, -127, 127), constrain(dy, -127, 127), constrain(wheel, -127, 127));
}
void sendClick() {
  if (useBle()) ble.mouseClick();
  else if (hid.ready()) mouse.click(MOUSE_LEFT);
}
void sendType(int c) {  // an ASCII character, or the USB keyboard library's KEY_BACKSPACE and KEY_RETURN
  if (useBle()) ble.type(c == KEY_BACKSPACE ? '\b' : c == KEY_RETURN ? '\n' : (char)c);
  else sendType(c);
}
// A line to whoever is on the other end: the USB serial port, and the phone app over Bluetooth.
void hostf(const char *format, ...) {
  char text[160];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  Serial.println(text);
  if (Stream *line = ble.line()) line->println(text);
}
bool pageShown(int p) { return p == PAGE_CAMERA ? phoneUp : p == PAGE_MEDIA ? linkUp || appUp : p == PAGE_STATS || p == PAGE_SCROLL ? linkUp : true; }
int shownPages(int *list) {
  int n = 0;
  for (int p = 0; p < PAGE_COUNT; p++)
    if (pageShown(p)) list[n++] = p;
  return n;
}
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
bool mediaPlaying = false, mediaCanSeek = false, mediaLive = false;  // live: a stream, whose length is how far it has got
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

SemaphoreHandle_t i2cLock;  // the touch chip and the vibration motor share one bus, and the touch is read from its own task

void hapticWrite(uint8_t reg, uint8_t value) {
  xSemaphoreTake(i2cLock, portMAX_DELAY);
  Wire.beginTransmission(HAPTIC_ADDR);
  Wire.write(reg);
  Wire.write(value);
  Wire.endTransmission();
  xSemaphoreGive(i2cLock);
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
  if (panel || timerView) return;
  sliding = false;
  showVolume = true;
  showNote = false;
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
  const uint32_t now = millis();
  diceRolledAt[i] = now ? now : 1;  // 0 means lying still. Never later than the clock: "| 1" could be 1 ms ahead, and the
                                    // unsigned age then wrapped to ~49 days, so the die landed at once, with no tumble.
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
  if (haveData) hostf("RING");
}

void stopRinging() {
  ringing = false;
  dirty = true;
  lastActivity = millis();
  if (haveData) hostf("STOP");
}

void sendKey(uint16_t usage);
void slideTo(int step);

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

// The SD card slot is wired for 4-bit SDMMC (clock 4, command 3, data 5, 6, 42, 2), with no power switch or card detect.
bool sdReady = false;
int weatherLoaded = 0;
const char *weatherWhy = "not tried";
File putFile;
uint32_t putLeft = 0, putSinceAck = 0;  // "PUT": a file arriving over the serial port

void mountSd() {
  SD_MMC.setPins(4, 3, 5, 6, 42, 2);
  sdReady = SD_MMC.begin("/sdcard", false, false, 20000);
}

// The weather pictures, from /weather/<line|fill>-<name>.wxi into PSRAM (tools/make_weather.py makes them, tools/sd_put.py copies them).
void loadWeather() {
  static const char *const names[10] = {"clear-day", "clear-night", "partly-cloudy-day", "partly-cloudy-night", "cloudy",
                                        "fog", "rain", "sleet", "snow", "thunderstorms"};
  if (!sdReady) {
    weatherWhy = "no card";
    return;
  }
  weatherWhy = "ok";
  for (int style = 0; style < 2; style++) {
    for (int i = 0; i < 10; i++) {
      char path[64];
      snprintf(path, sizeof path, "/weather/%s-%s.wxi", style ? "fill" : "line", names[i]);
      File f = SD_MMC.open(path);
      uint8_t head[16];
      if (!f) {
        weatherWhy = "file missing";
        continue;
      }
      if (f.read(head, sizeof head) != sizeof head || memcmp(head, "WXI1", 4)) {
        weatherWhy = "bad header";
        continue;
      }
      const int size = head[4] | head[5] << 8, frames = head[6] | head[7] << 8, loopMs = head[8] | head[9] << 8;
      if (size != WEATHER_ART || frames < 1 || frames > 40) {
        weatherWhy = "bad size";
        continue;
      }
      const size_t pixels = (size_t)size * size * frames;
      uint16_t *color = (uint16_t *)ps_malloc(pixels * 2);
      uint8_t *alpha = (uint8_t *)ps_malloc(pixels);
      if (!color || !alpha || f.read((uint8_t *)color, pixels * 2) != pixels * 2 || f.read(alpha, pixels) != pixels) {
        weatherWhy = "out of memory or short read";
        free(color);
        free(alpha);
        continue;
      }
      WeatherArt &art = (style ? kWeatherFlat : kWeatherLine)[i];
      art.color = color, art.alpha = alpha, art.frames = frames, art.loopMs = loopMs, art.shiftX = (int8_t)head[10], art.shiftY = (int8_t)head[11];
      weatherLoaded++;
    }
  }
}

// Voice memos: hold the screen, the PDM microphone (clock 45, data 46) is written to /memos as a 16 kHz mono WAV, named by the date and time.
constexpr int MEMO_RATE = 16000, MEMO_GAIN = 6, MEMO_MAX_S = 20 * 60;
enum MemoState { MEMO_READY, MEMO_RECORDING, MEMO_SAVED, MEMO_PROBLEM };
volatile MemoState memoState = MEMO_READY;
volatile bool memoStop = false, memoBusy = false;  // memoBusy: the recording task is running
volatile float memoLevel = 0;
volatile float memoBands[Ui::MEMO_BANDS];  // the sound by pitch, 0 to 1, for the picture round the button
volatile uint32_t memoSamples = 0;
uint32_t memoDoneAt = 0;
int memoCount = 0, memoFreeMinutes = 0;
char memoNote[40] = "";
I2SClass pdm;

void memoCountFiles() {
  memoCount = 0;
  memoFreeMinutes = 0;
  if (!sdReady) return;
  File dir = SD_MMC.open("/memos");
  if (dir && dir.isDirectory())
    for (File f = dir.openNextFile(); f; f = dir.openNextFile())
      if (!f.isDirectory()) memoCount++;
  const uint64_t room = SD_MMC.totalBytes() - SD_MMC.usedBytes();
  memoFreeMinutes = (int)(room / (MEMO_RATE * 2ULL * 60));
}

void wavHeader(uint8_t *h, uint32_t dataBytes) {
  const uint32_t rate = MEMO_RATE, bytesPerSecond = MEMO_RATE * 2, riff = dataBytes + 36;
  memcpy(h, "RIFF", 4), memcpy(h + 4, &riff, 4), memcpy(h + 8, "WAVEfmt ", 8);
  const uint32_t fmtSize = 16;
  const uint16_t pcm = 1, channels = 1, align = 2, bits = 16;
  memcpy(h + 16, &fmtSize, 4), memcpy(h + 20, &pcm, 2), memcpy(h + 22, &channels, 2), memcpy(h + 24, &rate, 4);
  memcpy(h + 28, &bytesPerSecond, 4), memcpy(h + 32, &align, 2), memcpy(h + 34, &bits, 2), memcpy(h + 36, "data", 4), memcpy(h + 40, &dataBytes, 4);
}

void memoFail(const char *why) {
  snprintf(memoNote, sizeof memoNote, "%s", why);
  memoState = MEMO_PROBLEM;
  memoDoneAt = millis();
}

// The sound split by pitch: a 256 point FFT of the latest samples, 24 bands from about 120 Hz to 6 kHz, each smoothed.
void memoSpectrum(const int16_t *samples) {
  constexpr int N = 256;
  static float re[N], im[N], window[N];
  static bool ready = false;
  if (!ready) {
    for (int i = 0; i < N; i++) window[i] = 0.5f - 0.5f * cosf(6.28319f * i / (N - 1));
    ready = true;
  }
  for (int i = 0; i < N; i++) re[i] = samples[i] * window[i] / 32768.0f, im[i] = 0;
  for (int i = 1, j = 0; i < N; i++) {  // in bit-reversed order
    int bit = N >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(re[i], re[j]), std::swap(im[i], im[j]);
  }
  for (int len = 2; len <= N; len <<= 1) {
    const float angle = -6.28319f / len;
    for (int i = 0; i < N; i += len) {
      for (int k = 0; k < len / 2; k++) {
        const float wr = cosf(angle * k), wi = sinf(angle * k);
        const int a = i + k, b = i + k + len / 2;
        const float tr = re[b] * wr - im[b] * wi, ti = re[b] * wi + im[b] * wr;
        re[b] = re[a] - tr, im[b] = im[a] - ti;
        re[a] += tr, im[a] += ti;
      }
    }
  }
  for (int band = 0; band < Ui::MEMO_BANDS; band++) {  // bins 2 to 100 (125 Hz to 6.2 kHz), spaced like pitch
    const int from = (int)lroundf(2 * powf(50.0f, band / (float)Ui::MEMO_BANDS)), to = max(from + 1, (int)lroundf(2 * powf(50.0f, (band + 1) / (float)Ui::MEMO_BANDS)));
    float peak = 0;
    for (int b = from; b < to; b++) peak = fmaxf(peak, sqrtf(re[b] * re[b] + im[b] * im[b]));
    const float db = 20 * log10f(peak / 64.0f + 1e-6f), now = constrain((db + 62) / 42, 0.0f, 1.0f);  // a full-scale tone is 64
    const float old = memoBands[band];
    memoBands[band] = now > old ? now : old * 0.75f + now * 0.25f;  // up at once, down smoothly
  }
}

// Runs while the finger is down: the microphone to the file. Its own task so the screen never makes it miss sound.
void memoTask(void *) {
  char path[64];
  time_t now = time(nullptr);
  if (now > 1700000000) {
    struct tm tm;
    localtime_r(&now, &tm);
    snprintf(path, sizeof path, "/memos/%04d-%02d-%02d_%02d-%02d-%02d.wav", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
  } else {  // the clock is not known: a number, in the order they were made
    snprintf(path, sizeof path, "/memos/memo-%04d.wav", memoCount + 1);
  }
  SD_MMC.mkdir("/memos");
  File f = SD_MMC.open(path, FILE_WRITE);
  pdm.setPinsPdmRx(45, 46);
  if (!f) {
    memoFail("Can't write to the card");
  } else if (!pdm.begin(I2S_MODE_PDM_RX, MEMO_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    f.close();
    SD_MMC.remove(path);
    memoFail("Microphone did not start");
  } else {
    uint8_t head[44];
    wavHeader(head, 0);
    f.write(head, sizeof head);
    static int16_t buf[1024];
    uint32_t bytes = 0;
    bool full = false;
    while (!memoStop && !full) {
      const size_t got = pdm.readBytes((char *)buf, sizeof buf) & ~1u;
      if (!got) continue;
      int peak = 0;
      for (size_t i = 0; i < got / 2; i++) {
        const int v = constrain((int)buf[i] * MEMO_GAIN, -32768, 32767);
        buf[i] = v;
        peak = max(peak, abs(v));
      }
      memoLevel = memoLevel * 0.6f + 0.4f * min(1.0f, peak / 12000.0f);
      if (got / 2 >= 256) memoSpectrum(buf + got / 2 - 256);
      if (f.write((uint8_t *)buf, got) != got) full = true;
      bytes += got;
      memoSamples = bytes / 2;
      if (bytes / 2 >= (uint32_t)MEMO_RATE * MEMO_MAX_S) full = true;
    }
    pdm.end();
    wavHeader(head, bytes);
    f.seek(0);
    f.write(head, sizeof head);
    f.close();
    if (bytes < MEMO_RATE) {  // under a second: a stray touch, not a memo
      SD_MMC.remove(path);
      memoState = MEMO_READY;
    } else {
      memoState = MEMO_SAVED;
      memoDoneAt = millis();
    }
    if (full) memoDoneAt = millis();
  }
  memoLevel = 0;
  for (int i = 0; i < Ui::MEMO_BANDS; i++) memoBands[i] = 0;
  memoBusy = false;
  vTaskDelete(nullptr);
}

void memoStart() {
  if (!sdReady) {
    memoFail("No card in the slot");
    return;
  }
  if (memoBusy) return;
  memoStop = false;
  memoLevel = 0;
  memoSamples = 0;
  memoBusy = true;
  memoState = MEMO_RECORDING;
  xTaskCreatePinnedToCore(memoTask, "memo", 6144, nullptr, 3, nullptr, 0);
}

// The PC's memo commands: "ML" lists them ("ML: name size" lines, then "ML: end"), "MG name" sends one as base64 lines ("MD ..." then
// "MG: end"), "MX name" deletes one. Names are checked so nothing outside /memos can be reached.
File memoSending;
bool memoNameOk(const char *n) {
  if (!n[0] || strlen(n) > 40 || n[0] == '.') return false;
  for (const char *c = n; *c; c++)
    if (!isalnum((unsigned char)*c) && *c != '.' && *c != '_' && *c != '-') return false;
  return true;
}

void memoCommand(char kind, const char *name) {
  if (kind == 'L') {
    File dir = sdReady ? SD_MMC.open("/memos") : File();
    if (dir && dir.isDirectory())
      for (File f = dir.openNextFile(); f; f = dir.openNextFile())
        if (!f.isDirectory()) Serial.printf("ML: %s %u\n", f.name(), (unsigned)f.size());
    Serial.println("ML: end");
  } else if (kind == 'G') {
    char path[64];
    snprintf(path, sizeof path, "/memos/%s", name);
    if (memoSending) memoSending.close();
    memoSending = memoNameOk(name) && sdReady && !memoBusy ? SD_MMC.open(path) : File();
    if (!memoSending) Serial.printf("MG: no %s\n", name);
    else Serial.printf("MG: %s %u\n", name, (unsigned)memoSending.size());
  } else if (kind == 'X') {
    char path[64];
    snprintf(path, sizeof path, "/memos/%s", name);
    const bool ok = memoNameOk(name) && sdReady && !memoBusy && SD_MMC.remove(path);
    Serial.printf("MX: %s %s\n", ok ? "ok" : "no", name);
    if (ok) memoCountFiles();
  }
}

// Sends the next piece of a memo being fetched, if the port has room. Called from the loop, so the screen carries on.
void memoPump() {
  if (!memoSending) return;
  static const char *const digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  uint8_t raw[384];
  char line[3 + 512 + 2];
  while (Serial.availableForWrite() > (int)sizeof line) {
    const size_t got = memoSending.read(raw, sizeof raw);
    if (!got) {
      memoSending.close();
      Serial.println("MG: end");
      return;
    }
    int n = 0;
    line[n++] = 'M', line[n++] = 'D', line[n++] = ' ';
    for (size_t i = 0; i < got; i += 3) {
      const uint32_t v = raw[i] << 16 | (i + 1 < got ? raw[i + 1] << 8 : 0) | (i + 2 < got ? raw[i + 2] : 0);
      line[n++] = digits[v >> 18 & 63], line[n++] = digits[v >> 12 & 63];
      line[n++] = i + 1 < got ? digits[v >> 6 & 63] : '=', line[n++] = i + 2 < got ? digits[v & 63] : '=';
    }
    line[n++] = '\n';
    Serial.write((const uint8_t *)line, n);
  }
}

// Listening: the memos on the card as a list, and playing one through the headphone output. The output is a DAC (PCM5100A) on I2S (bit
// clock 39, word select 40, data 41) behind a switch (GPIO0, high for this chip) that picks which of the board's two chips feeds it.
// It has no volume of its own, so the volume is applied here. (Nothing says when headphones are plugged in; see the page's ring.)
enum MemoView { MV_RECORD, MV_LIST, MV_PLAY };
MemoView memoView = MV_RECORD;
constexpr int MEMO_LIST_MAX = 40;
char memoNames[MEMO_LIST_MAX][44], memoTitles[MEMO_LIST_MAX][24];
int memoLengths[MEMO_LIST_MAX], memoListCount = 0, memoSelected = 0, playingIndex = 0;
float memoScroll = 0;
bool memoArrivalDone = false;  // the card was looked at when the page was chosen, before the slide
bool revealDragging = false;  // a finger is sliding the memo
bool memoRevealed = false;  // the middle memo has been swiped to show its delete button
float memoRevealNow = 0;    // 0 to 1, glides towards that
bool listFlow() { return flow == FLOW_LIST || flow == FLOW_WIFI || flow == FLOW_SECURITY || flow == FLOW_BT; }  // flows that are a scrolling list (listSelected)
bool typingFlow() { return flow == FLOW_PASSWORD || flow == FLOW_NAME; }
int wifiRowIds[3];  // the Wi-Fi menu's rows: 0 the switch, 1 the saved network, 2 join a network
int wifiRowCount() {
  int n = 0;
  wifiRowIds[n++] = 0;
  if (net.isEnabled()) {
    if (net.network()[0]) wifiRowIds[n++] = 1;
    wifiRowIds[n++] = 2;
  }
  return n;
}
int btRowIds[3 + BLE_BONDS_MAX];  // the Bluetooth menu's rows: 0 the switch, 1 pairing mode, 2 who it connects to, 10 and up the remembered devices
int btRowCount() {
  int n = 0;
  btRowIds[n++] = 0;
  if (ble.enabled()) {
    btRowIds[n++] = 1;
    btRowIds[n++] = 2;
    for (int i = 0; i < ble.bondCount() && i < BLE_BONDS_MAX; i++) btRowIds[n++] = 10 + i;
  }
  return n;
}
int flowCount() { return flow == FLOW_LIST ? net.foundCount() + 1 : flow == FLOW_WIFI ? wifiRowCount() : flow == FLOW_BT ? btRowCount() : 2; }  // the last network row is "Hidden network"
uint32_t hpShownAt = 0, hpSaveAt = 0;  // the volume is kept two seconds after the last change
int headphoneVolume = 30;  // 0 to 100, kept
volatile bool playStop = false, playPaused = false, playBusy = false, playFinished = false;
volatile uint32_t playSamples = 0;
volatile uint32_t playTotal = 0;

// "Dec 22 · 6:46 PM" from a name like 2026-12-22_18-46-05.wav; any other name as it is.
void memoTitle(const char *name, char *out, size_t size, bool hours24) {
  static const char *const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  int y, mo, d, h, mi, s;
  if (sscanf(name, "%d-%d-%d_%d-%d-%d.wav", &y, &mo, &d, &h, &mi, &s) == 6 && mo >= 1 && mo <= 12) {
    if (hours24) snprintf(out, size, "%s %d · %d:%02d", months[mo - 1], d, h, mi);
    else snprintf(out, size, "%s %d · %d:%02d %s", months[mo - 1], d, h % 12 ? h % 12 : 12, mi, h < 12 ? "AM" : "PM");
  } else {
    snprintf(out, size, "%s", name);
  }
}

void loadMemoList() {
  memoListCount = 0;
  if (!sdReady) return;
  File dir = SD_MMC.open("/memos");
  if (!dir || !dir.isDirectory()) return;
  for (File f = dir.openNextFile(); f && memoListCount < MEMO_LIST_MAX; f = dir.openNextFile()) {
    if (f.isDirectory() || strlen(f.name()) >= sizeof memoNames[0]) continue;
    snprintf(memoNames[memoListCount], sizeof memoNames[0], "%s", f.name());
    memoLengths[memoListCount++] = f.size() > 44 ? (f.size() - 44) / (MEMO_RATE * 2) : 0;
  }
  for (int i = 1; i < memoListCount; i++) {  // newest first (the names are dates)
    for (int j = i; j > 0 && strcmp(memoNames[j], memoNames[j - 1]) > 0; j--) {
      char n[44];
      memcpy(n, memoNames[j], sizeof n), memcpy(memoNames[j], memoNames[j - 1], sizeof n), memcpy(memoNames[j - 1], n, sizeof n);
      std::swap(memoLengths[j], memoLengths[j - 1]);
    }
  }
}

void playTask(void *arg) {
  char path[64];
  snprintf(path, sizeof path, "/memos/%s", (const char *)arg);
  File f = SD_MMC.open(path);
  uint8_t head[44];
  Serial.printf("PLAY: start %s\n", path);
  if (f && f.read(head, sizeof head) == sizeof head && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WAVE", 4)) {
    const uint32_t rate = head[24] | head[25] << 8 | head[26] << 16 | head[27] << 24;
    playTotal = (f.size() - 44) / 2;
    pinMode(0, OUTPUT);
    digitalWrite(0, HIGH);
    I2SClass out;
    out.setPins(39, 40, 41);
    const bool begun = out.begin(I2S_MODE_STD, rate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    Serial.printf("PLAY: %u Hz, output %s, volume %d\n", (unsigned)rate, begun ? "started" : "FAILED", headphoneVolume);
    if (begun) {
      static int16_t in[512], stereo[1024];
      size_t got;
      while (!playStop) {
        if (playPaused) {
          delay(20);
          continue;
        }
        got = f.read((uint8_t *)in, sizeof in) / 2;
        if (!got) break;
        const float v = headphoneVolume / 100.0f, gain = 0.8f * v * v;  // a gentle curve: low settings stay usable
        for (size_t i = 0; i < got; i++) stereo[2 * i] = stereo[2 * i + 1] = (int16_t)(in[i] * gain);
        out.write((uint8_t *)stereo, got * 4);
        playSamples = playSamples + got;
      }
      delay(120);
      out.end();
    }
    pinMode(0, INPUT_PULLUP);
  }
  f.close();
  Serial.printf("PLAY: done, %u of %u samples\n", (unsigned)playSamples, (unsigned)playTotal);
  playFinished = true;
  playBusy = false;
  vTaskDelete(nullptr);
}

void playMemo(int index) {
  Serial.printf("PLAY: asked for %d (of %d), busy %d%d, card %d\n", index, memoListCount, playBusy, memoBusy, sdReady);
  if (playBusy || memoBusy || !sdReady || index < 0 || index >= memoListCount) return;
  playingIndex = index;
  playStop = playPaused = playFinished = false;
  playSamples = 0;
  playTotal = (uint32_t)memoLengths[index] * MEMO_RATE;
  playBusy = true;
  memoView = MV_PLAY;
  xTaskCreatePinnedToCore(playTask, "play", 12288, memoNames[index], 3, nullptr, 0);
}

// "SD" or "SD /folder" from the PC: say what is on the card.
void sdReport(const char *path) {
  if (!sdReady) {
    Serial.println("SD: no card, or it could not be mounted (is it FAT32?)");
    return;
  }
  const char *type[] = {"none", "MMC", "SD", "SDHC", "unknown"};
  Serial.printf("SD: %s card, %llu MB, %llu MB used\n", type[SD_MMC.cardType() < 5 ? SD_MMC.cardType() : 4], SD_MMC.cardSize() / 1048576ULL,
                SD_MMC.usedBytes() / 1048576ULL);
  File dir = SD_MMC.open(path);
  if (!dir || !dir.isDirectory()) {
    Serial.printf("SD: %s is not a folder\n", path);
    return;
  }
  int shown = 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile(), shown++) {
    if (shown < 60) Serial.printf("SD:   %s%s %u\n", f.name(), f.isDirectory() ? "/" : "", (unsigned)f.size());
  }
  Serial.printf("SD: %d entries in %s\n", shown, path);
}

// "PUT /folder/name size": the next size bytes are the file. The PC waits for a "." after each 4096 bytes, so the knob's buffer keeps up.
void startPut(const char *args) {
  char path[96];
  unsigned size;
  if (!sdReady || sscanf(args, "%95s %u", path, &size) != 2 || path[0] != '/') {
    Serial.println("PUT: no");
    return;
  }
  for (char *slash = strchr(path + 1, '/'); slash; slash = strchr(slash + 1, '/')) {  // make the folders
    *slash = 0;
    SD_MMC.mkdir(path);
    *slash = '/';
  }
  putFile = SD_MMC.open(path, FILE_WRITE);
  if (!putFile) {
    Serial.println("PUT: no");
    return;
  }
  putLeft = size;
  putSinceAck = 0;
  Serial.println("PUT: go");
}

uint8_t pendingIcon[NOTE_ICON * NOTE_ICON];  // an icon that came ahead of its notification
uint16_t pendingColor = 0;
bool iconWaiting = false;

void parseLine(char *line) {
  if (line[0] == 'S' && line[1] == 'D' && (!line[2] || line[2] == ' ')) return sdReport(line[2] ? line + 3 : "/");
  if (line[0] == 'M' && (line[1] == 'L' || line[1] == 'G' || line[1] == 'X') && (!line[2] || line[2] == ' ')) {
    memoCommand(line[1], line[2] ? line + 3 : "");
    return;
  }
  if (!strcmp(line, "PLAYNEW")) {  // a test from the PC: play the newest memo
    loadMemoList();
    char shown[24];
    for (int i = 0; i < memoListCount; i++) memoTitle(memoNames[i], memoTitles[i], sizeof shown, false);
    page = PAGE_MEMO;
    dirty = true;
    playMemo(0);
    return;
  }
  if (!strcmp(line, "WX")) {
    Serial.printf("WX: %d of 20 weather pictures loaded (%s), card %s\n", weatherLoaded, weatherWhy, sdReady ? "mounted" : "not mounted");
    return;
  }
  if (!strncmp(line, "PUT ", 4)) return startPut(line + 4);
  if (line[0] == 'S') {
    Stats s;
    if (sscanf(line + 1, "%d %d %d %d %d %d", &s.cpu, &s.cpuTemp, &s.ram, &s.ramTenthsGb, &s.gpu, &s.gpuTemp) != 6) return;
    stats = s;
    if (page == PAGE_STATS && !showVolume) dirty = true;
  } else if (line[0] == 'Q' && line[1] == ' ') {  // network speed, bytes per second down and up
    unsigned down, up;
    if (sscanf(line + 2, "%u %u", &down, &up) != 2) return;
    if (down != stats.netDown || up != stats.netUp) {
      stats.netDown = down;
      stats.netUp = up;
      if (page == PAGE_STATS && !showVolume) dirty = true;
    }
  } else if (!strncmp(line, "WIFI", 4) && (line[4] == ' ' || !line[4])) {  // "WIFI <network>\t<password>" from the PC; "WIFI" alone forgets it
    char *tab = strchr(line, '\t');
    if (tab) *tab = 0;
    net.setNetwork(line[4] ? line + 5 : "", tab ? tab + 1 : "");
    if (page == PAGE_SETTINGS) dirty = true;
    return;
  } else if (line[0] == 'G' && line[1] == ' ') {  // a cover is coming: "G <width> <height>", or "G 0 0" when there is none
    int w, h;
    if (sscanf(line + 2, "%d %d", &w, &h) != 2) return;
    artReady = false;
    artBytes = 0;
    artW = artH = 0;
    if (w >= 1 && h >= 1 && w <= ART_MAX && h <= ART_MAX) {
      if (!artPixels) artPixels = (uint16_t *)ps_malloc(ART_MAX * ART_MAX * sizeof(uint16_t));
      if (artPixels) artW = w, artH = h;
    }
    if (scrubView) dirty = true;
  } else if (line[0] == 'D' && line[1] == ' ') {  // the pixels, 16 bits each, low byte first, as base 64
    if (!artW || artReady) return;
    uint32_t bits = 0;
    int have = 0;
    const size_t total = (size_t)artW * artH * 2;
    for (const char *c = line + 2; *c && artBytes < total; c++) {
      const int v = *c >= 'A' && *c <= 'Z' ? *c - 'A' : *c >= 'a' && *c <= 'z' ? *c - 'a' + 26 : *c >= '0' && *c <= '9' ? *c - '0' + 52 : *c == '+' ? 62 : *c == '/' ? 63 : -1;
      if (v < 0) continue;  // padding
      bits = bits << 6 | v;
      have += 6;
      if (have >= 8) {
        have -= 8;
        ((uint8_t *)artPixels)[artBytes++] = bits >> have & 0xFF;
      }
    }
    if (artBytes >= total) {
      artReady = true;
      if (page == PAGE_MEDIA && scrubView) dirty = true;
    }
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
      artReady = false;  // the PC sends the new cover
      artW = artH = 0;
      if (showVolume || page == PAGE_MEDIA) dirty = true;
    }
  } else if (line[0] == 'J' && line[1] == ' ') {
    int at, length, playing, seek, live = 0;
    if (sscanf(line + 2, "%d %d %d %d %d", &at, &length, &playing, &seek, &live) < 4) return;  // older hosts leave live off
    if ((playing != 0) != mediaPlaying || length != mediaLength || (seek != 0) != mediaCanSeek || (live != 0) != mediaLive) dirty = true;
    if (!scrubMs) {  // the player catches up with a scrub a little later
      mediaAt = at;
      mediaAtMs = millis();
    }
    mediaPlaying = playing;
    if (length > 2 * 86400) length = 0;  // not a real length
    mediaLive = live != 0;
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
    if (changed && page == PAGE_HOME && forecastView && !showVolume) dirty = true;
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
    if (changed && page == PAGE_HOME && !forecastView && !timerView && !showVolume) dirty = true;
  } else if (line[0] == 'A' && line[1] == ' ') {
    startRinging(line + 2);
  } else if (line[0] == 'T' && line[1] == ' ') {
    int seconds = atoi(line + 2);
    if (seconds <= 0) return;
    timerRun(timerTotalS = min(seconds, TIMER_MAX_S));
    sliding = false;
    panel = PANEL_NONE;
    page = PAGE_HOME, timerView = true, forecastView = false;
    showVolume = showNote = false;
    lastActivity = millis();
    dirty = true;
  } else if (line[0] == 'X' && line[1] == ' ') {  // for testing: slide a panel (u, d)
    if (line[2] == 'u' || line[2] == 'd') slideTo(line[2] == 'u' ? 1 : -1);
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
    Serial.printf("FRAME %lu ms, usb %s, sliding %lu us, page %d panel %d\n", (unsigned long)frameMs, usbOnTop ? "top" : "bottom",
                  (unsigned long)slideUs, page, (int)panel);
  } else if (line[0] == 'R' && line[1] == ' ') {
    const bool top = line[2] == '1';
    if (top == usbOnTop) return;
    settings.putBool("usbOnTop", usbOnTop = top);
    lcd->setRotation(usbOnTop ? 2 : 0);
    lastActivity = millis();
    dirty = true;
  } else if (line[0] == 'N' && line[1] == 'I' && line[2] == ' ') {  // "NI <rgb565 as 4 hex digits> <32 x 32 mask, base 64>": the icon for the next N
    unsigned color;
    if (sscanf(line + 3, "%4x", &color) != 1 || strlen(line) < 8) return;
    size_t got = 0;
    uint32_t bits = 0;
    int have = 0;
    for (const char *c = line + 8; *c && got < sizeof pendingIcon; c++) {
      const int v = *c >= 'A' && *c <= 'Z' ? *c - 'A' : *c >= 'a' && *c <= 'z' ? *c - 'a' + 26 : *c >= '0' && *c <= '9' ? *c - '0' + 52 : *c == '+' ? 62 : *c == '/' ? 63 : -1;
      if (v < 0) continue;
      bits = bits << 6 | v;
      have += 6;
      if (have >= 8) {
        have -= 8;
        pendingIcon[got++] = bits >> have & 0xFF;
      }
    }
    pendingColor = color;
    iconWaiting = got == sizeof pendingIcon;
  } else if (line[0] == 'N' && line[1] == ' ') {
    memmove(notes + 1, notes, sizeof(Note) * (NOTES_KEPT - 1));
    char *rest = line + 2;
    takeField(rest, notes[0].app, sizeof notes[0].app);
    takeField(rest, notes[0].title, sizeof notes[0].title);
    takeField(rest, notes[0].body, sizeof notes[0].body);
    if (iconWaiting) {  // the phone sent the app's icon just before
      memcpy(notes[0].icon, pendingIcon, sizeof pendingIcon);
      notes[0].color = pendingColor;
      notes[0].hasIcon = true;
      iconWaiting = false;
    } else {
      notes[0].hasIcon = false;
    }
    unread++;
    if (!quiet) {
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
      changed |= takeField(rest, wall.wind, sizeof wall.wind);  // from newer hosts; empty from older ones
    }
    if (changed && page != PAGE_SCROLL && !showVolume) dirty = true;
  } else {
    return;
  }
  if (!haveData) dirty = true;
  haveData = true;
  lastData = millis();
}

// The camera is open: start the timer, or take the picture.
void cameraShutterGo();
// The shutter: the volume-up key, which a phone's camera takes as the shutter.
void cameraShoot() {
  ble.consumer(CONSUMER_CONTROL_VOLUME_INCREMENT);
  cameraTakenUntil = millis() + 400;
}

void cameraShutterGo() {
  if (cam.timer) cameraCountEnd = millis() + cam.timer * 1000;
  else cameraShoot();
}

int photoDraw(JPEGDRAW *d) {
  for (int y = 0; y < d->iHeight; y++) {
    const int yy = d->y + y;
    if (yy < 0 || yy >= SCREEN) continue;
    for (int x = 0; x < d->iWidth && d->x + x < SCREEN; x++) photoPixels[yy * SCREEN + d->x + x] = d->pPixels[y * d->iWidth + x];
  }
  return 1;
}

bool photoDecode(size_t length) {
  if (!photoPixels || !jpeg.openRAM(photoBuf, length, photoDraw)) return false;
  jpeg.setPixelType(RGB565_LITTLE_ENDIAN);
  memset(photoPixels, 0, SCREEN * SCREEN * 2);
  const bool ok = jpeg.decode(0, 0, 0);
  jpeg.close();
  return ok;
}

// Lines from the phone app over Bluetooth (the same lines as USB, and these).
void bleLine(char *line) {
  if (!strncmp(line, "HELLO ", 6)) {
    strlcpy(phoneName, line + 6, sizeof phoneName);
    ble.nameConnected(phoneName);
    appUp = true;
    dirty = true;
  } else if (!strcmp(line, "CAMREADY") || !strcmp(line, "CAMLAUNCHED")) {  // the phone's answer to a shutter press
    if (cameraAsking) {
      cameraAsking = false;
      if (!strcmp(line, "CAMREADY")) cameraShutterGo();
      dirty = true;
    }
  } else if (!strncmp(line, "PHOTO ", 6)) {
    const long n = atol(line + 6);
    if (n > 0 && n <= (long)PHOTO_MAX && photoBuf) photoLeft = n, photoGot = 0;
  } else {
    parseLine(line);
  }
}

void readBle() {
  Stream *s = ble.line();
  if (!s) return;
  static char line[1500];
  static size_t len = 0;
  while (s->available()) {
    if (photoLeft) {  // the picture: bytes, not lines
      const size_t want = min(photoLeft, (size_t)s->available());
      const size_t got = s->readBytes((char *)photoBuf + photoGot, want);
      photoGot += got;
      photoLeft -= got;
      if (!photoLeft) {
        photoHave = photoDecode(photoGot);
        cameraCountEnd = 0;
        if (photoHave && page == PAGE_CAMERA) cameraReview = true;
        dirty = true;
      }
      continue;
    }
    const char c = s->read();
    if (c == '\n') {
      line[len] = 0;
      bleLine(line);
      len = 0;
    } else if (c != '\r' && len < sizeof line - 1) {
      line[len++] = c;
    }
  }
}

void readSerial() {
  static char line[300];
  static size_t len = 0;
  while (Serial.available()) {
    if (putLeft) {  // a file: bytes, not lines
      uint8_t chunk[512];
      const size_t want = min(min((size_t)putLeft, sizeof chunk), (size_t)Serial.available());
      const size_t got = Serial.readBytes(chunk, want);
      if (putFile) putFile.write(chunk, got);
      putLeft -= got;
      putSinceAck += got;
      if (!putLeft) {
        putFile.close();
        Serial.println("PUT: ok");
      } else if (putSinceAck >= 4096) {
        putSinceAck = 0;
        Serial.print('.');
      }
      continue;
    }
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
  ui.animMs = millis();  // the weather icons play their loops
  if (p == PAGE_HOME && timerView)
    ui.timer(timerSeconds(), timerTotalS ? timerTotalS : timerSetS, timerTotalS > 0, timerRunning);
  else if (p == PAGE_HOME && forecastView) ui.forecast(wall, forecast);
  else if (p == PAGE_DICE) drawDice(ui);
  else if (p == PAGE_CAMERA && cameraReview && photoHave) ui.photo(photoPixels, true);
  else if (p == PAGE_CAMERA) {
    Ui::CameraView v = cam;
    if (cameraCountEnd) v.countdown = max(1, (int)((cameraCountEnd - millis() + 999) / 1000));
    v.taken = millis() < cameraTakenUntil;
    ui.camera(v, cameraPressed);
  }
  else if (p == PAGE_SCROLL && pcKeys) {
    ui.noEye = true;
    ui.keyboard("Typing on the PC", typed, false, keyGroup, keyMode, keyHot, "Enter");
  } else if (p == PAGE_SCROLL) ui.scroll(padKeyPressed);
  else if (p == PAGE_MEMO && memoView != MV_RECORD && millis() - hpShownAt < 1500) ui.volume(headphoneVolume, false, "", "", true);
  else if (p == PAGE_MEMO && memoView == MV_LIST) {
    const char *titles[MEMO_LIST_MAX];
    for (int i = 0; i < memoListCount; i++) memoTitle(memoNames[i], memoTitles[i], sizeof memoTitles[i], net.is24Hour()), titles[i] = memoTitles[i];
    ui.memoList(memoScroll, titles, memoLengths, memoListCount, millis() - hpShownAt < 1500 ? headphoneVolume : 0, memoRevealNow);
  } else if (p == PAGE_MEMO && memoView == MV_PLAY) {
    ui.memoPlayer(memoTitles[playingIndex], playSamples / MEMO_RATE, playTotal / MEMO_RATE, !playPaused, millis() - hpShownAt < 1500 ? headphoneVolume : 0);
  } else if (p == PAGE_MEMO) ui.memo(memoState, memoSamples / MEMO_RATE, memoLevel, memoCount, memoFreeMinutes, memoNote, millis() - hpShownAt < 1500 ? headphoneVolume : 0, (const float *)memoBands);
  else if (p == PAGE_SETTINGS && flow == FLOW_SCAN) ui.message("Looking for networks");
  else if (p == PAGE_SETTINGS && flow == FLOW_WIFI) {
    const bool on = net.isEnabled();
    const NetState st = net.state();
    MenuRow rows[3];
    const int n = wifiRowCount();
    for (int i = 0; i < n; i++) {
      if (wifiRowIds[i] == 0) rows[i] = {"Wi-Fi", on ? "On" : "Off", MI_WIFI, on ? MK_SWITCH_ON : MK_SWITCH_OFF};
      else if (wifiRowIds[i] == 1) rows[i] = {st == NET_ONLINE ? "Connected" : st == NET_CONNECTING ? "Connecting" : st == NET_FAILED ? "Can't connect" : "Saved network", net.network(), MI_WIFI, MK_FORGET};
      else rows[i] = {"Join a network", "", MI_PLUS, MK_PLAIN};
    }
    ui.menu(listScroll, "Wi-Fi", rows, n, memoRevealNow);
  } else if (p == PAGE_SETTINGS && flow == FLOW_BT) {
    const bool on = ble.enabled();
    MenuRow rows[3 + BLE_BONDS_MAX];
    static char names[BLE_BONDS_MAX][24], pairing[16];
    const int n = btRowCount();
    snprintf(pairing, sizeof pairing, "Visible %d:%02d", ble.pairingSecondsLeft() / 60, ble.pairingSecondsLeft() % 60);
    for (int i = 0; i < n; i++) {
      const int id = btRowIds[i];
      if (id == 0) rows[i] = {"Bluetooth", on ? "On" : "Off", MI_BLUETOOTH, on ? MK_SWITCH_ON : MK_SWITCH_OFF};
      else if (id == 1) rows[i] = {"Pairing mode", ble.pairing() ? pairing : "Off", MI_NONE, ble.pairing() ? MK_SWITCH_ON : MK_SWITCH_OFF};
      else if (id == 2) rows[i] = {"Connects to", ble.phoneMode() ? "Phone" : "Computer", ble.phoneMode() ? MI_PHONE : MI_PC, MK_PLAIN};
      else {
        ble.bondLabel(id - 10, names[id - 10], sizeof names[0]);
        rows[i] = {names[id - 10], ble.bondIsConnected(id - 10) ? "Connected" : "Remembered", MI_PHONE, MK_FORGET};
      }
    }
    ui.menu(listScroll, "Bluetooth", rows, n, memoRevealNow);
  } else if (p == PAGE_SETTINGS && flow == FLOW_PAIRCODE) {
    uint32_t pin = 0;
    ble.confirmWanted(pin);
    char code[12], title[40];
    snprintf(code, sizeof code, "%03u %03u", (unsigned)(pin / 1000 % 1000), (unsigned)(pin % 1000));
    snprintf(title, sizeof title, "Pair with %s?", ble.peer());
    ui.clear();
    ui.centered(kTiny, 100, title, GREY);
    ui.centered(kNumber, 200, code, WHITE);
    ui.centered(kTiny, 250, "Same code on the other device?", GREY);
    ui.centered(kTiny, 274, "Tap to pair", GREY);
  } else if (p == PAGE_SETTINGS && flow == FLOW_SECURITY) {
    const MenuRow rows[2] = {{"Password", "", MI_NONE, MK_PLAIN}, {"Open", "no password", MI_NONE, MK_PLAIN}};
    ui.menu(listScroll, "Security of the network", rows, 2);
  } else if (p == PAGE_SETTINGS && flow == FLOW_LIST) {
    const char *names[FOUND_MAX + 1];
    int bars[FOUND_MAX + 1];
    bool locked[FOUND_MAX + 1];
    const int found = net.foundCount();
    for (int i = 0; i < found; i++) names[i] = net.foundAt(i).ssid, bars[i] = net.foundAt(i).bars, locked[i] = net.foundAt(i).locked;
    names[found] = "Hidden network", bars[found] = -1, locked[found] = false;
    ui.wifiList(listScroll, names, bars, locked, found + 1);
  } else if (p == PAGE_SETTINGS && flow == FLOW_NAME) {
    ui.noEye = true;  // a network's name is not a secret
    ui.keyboard("Network name", typed, false, keyGroup, keyMode, keyHot, "Next");
  } else if (p == PAGE_SETTINGS && flow == FLOW_PASSWORD) {
    char title[48];
    snprintf(title, sizeof title, "Password for %s", chosen >= 0 ? net.foundAt(chosen).ssid : hiddenName);
    ui.keyboard(title, typed, !keyShow, keyGroup, keyMode, keyHot);
  } else if (p == PAGE_SETTINGS) {
    const NetState s = net.state();
    char status[40];
    uint16_t color = GREY;
    if (s == NET_ONLINE) snprintf(status, sizeof status, "%s", net.network()), color = MINT;
    else snprintf(status, sizeof status, "%s", s == NET_OFF ? "Off" : s == NET_NO_NETWORK ? "Not set up" : s == NET_CONNECTING ? "Connecting" : "Can't connect");
    (void)color;
    ui.settings(settingsScroll, status, net.place()[0] ? net.place() : "Automatic", net.fahrenheitUnits(), net.is24Hour(), usbOnTop, showUsage, linkName(), linkUp, bluetoothFirst, !ble.enabled() ? "Off" : ble.connected() ? ble.peer() : ble.bondCount() ? "Not connected" : "Not paired");
  } else if (!haveData && !(p == PAGE_HOME && net.timeReady())) ui.message("Waiting for PC");
  else if (p == PAGE_MEDIA && scrubView) {
    const Art art = {artReady ? artPixels : nullptr, artW, artH};
    ui.scrub(title, artist, mediaSeconds(), mediaLength, mediaCanSeek, &art, mediaLive);
  } else if (p == PAGE_MEDIA) ui.media(title, artist, mediaPlaying, mediaSeconds(), mediaLength, mediaCanSeek, mediaLive);
  else if (p == PAGE_HOME) wall.windDeg = windDegrees(wall.wind), ui.clock(wall, timerTotalS ? timerSeconds() : -1, timerTotalS, timerRunning, showUsage && (usage.fiveHour >= 0 || usage.sevenDay >= 0) ? &usage : nullptr);
  else ui.stats(stats);
  ui.topLine(unread, haveData && p == PAGE_STATS ? wall.time : "", p == PAGE_STATS);
}

void drawPanel(uint16_t *into, Panel which) {
  Ui ui(into);
  if (which == PANEL_QUICK && adjusting) ui.adjust("Brightness", brightness, true, CREAM);
  else if (which == PANEL_QUICK) ui.quickPanel(notes, unread, vibrate, quiet, linkName(), linkUp);
  else {
    int list[PAGE_COUNT];
    const int n = shownPages(list);
    ui.radial(launcherSelected, list, n);
  }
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
  if (panel) {
    drawPanel(frame, panel);
  } else if (showVolume) {
    if (volume >= 0) ui.volume(volume, muted, mediaPlaying ? title : "", artist);
    else ui.message("Volume");  // the PC has not reported a level
    ui.topLine(unread, "");
  } else {
    drawPage(frame, page);
  }
  lcd->draw16bitRGBBitmap(0, 0, frame, SCREEN, SCREEN);
}

// Which way (-1 = down, 1 = up) the screen may be dragged: open a panel, or put it back.
bool panelStepAllowed(int step) { return !panel || (panel == PANEL_QUICK ? step > 0 : step < 0); }

uint32_t mix(uint32_t h, const char *s) {
  for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
  return h;
}

// What a side frame should hold right now, as a number; the same number means the same picture. 0: nothing is needed there.
// The notification panel and the app menu are kept drawn while idle, so a swipe never waits for a drawing. Behind an open panel is
// the page, drawn once when the panel opens.
uint32_t sideWant(int side) {
  if (panel) return side == (panel == PANEL_QUICK ? 1 : 0) ? 0x80000000u | panelSerial : 0;
  if (side) return 0x40000000u | page << 8 | linkUp << 4 | 1;
  uint32_t h = 2166136261u;
  h = (h ^ (uint32_t)unread) * 16777619u;
  h = (h ^ (vibrate | quiet << 1 | adjusting << 2 | linkUp << 3)) * 16777619u;
  if (adjusting) h = (h ^ (uint32_t)brightness) * 16777619u;
  for (int i = 0; i < 2 && i < unread && i < NOTES_KEPT; i++) h = mix(mix(h, notes[i].app), notes[i].title);
  return h | 1;
}

bool sideIsReady(int side) {
  const uint32_t want = sideWant(side);
  return want && sideKey[side] == want;
}

void drawSide(int side) {
  if (panel) return drawPage(sideFrame[side], page);
  if (side) launcherSelected = page;
  drawPanel(sideFrame[side], side ? PANEL_LAUNCHER : PANEL_QUICK);
}

void slideBegin() {
  slideSideways = false;
  sliding = slideHeld = true;
  slideX = slideTarget = 0;
  showVolume = showNote = false;
}

// Swiping the forecast or the timer away: it follows the finger either way, and the clock is revealed where it was.
void slideBeginSideways() {
  sliding = slideHeld = slideSideways = true;
  slideX = slideTarget = 0;
  showVolume = showNote = false;
}

// The clock, drawn without the forecast or timer on top of it.
void drawClockUnder(uint16_t *into) {
  if (page == PAGE_CAMERA) {  // under the photo: the camera
    const bool review = cameraReview;
    cameraReview = false;
    drawPage(into, PAGE_CAMERA);
    cameraReview = review;
    return;
  }
  const bool forecast = forecastView, timer = timerView;
  forecastView = timerView = false;
  drawPage(into, PAGE_HOME);
  forecastView = forecast, timerView = timer;
}

// Let go: settle on what is right or below (1), left or above (-1), or back (0).
void slideRelease(int step) {
  slideHeld = false;
  slideTarget = -step * SCREEN;
  if (step) haptic(EFFECT_TICK);
}

void slideTo(int step) {
  if (ringing || sliding) return;
  if (!panelStepAllowed(step)) return;
  slideBegin();
  slideRelease(step);
}

void slideFinish() {
  if (slideSideways) {
    if (slideTarget != 0) forecastView = timerView = cameraReview = false;  // away: the clock (or the camera) is what is left
    if (slideToPage) page = slidePage, slideToPage = false, clockUnderReady = false;
    slideSideways = false;
    sliding = false;
    dirty = true;
    return;
  }
  if (slideTarget != 0) {
    const int step = slideTarget < 0 ? 1 : -1, side = step > 0;
    const bool ready = sideIsReady(side);
    panel = panel ? PANEL_NONE : step > 0 ? PANEL_LAUNCHER : PANEL_QUICK;
    if (panel) panelSerial++;
    if (ready) {
      std::swap(frame, sideFrame[side]);
      sideKey[side] = 0;  // that buffer now holds the screen that was just left
    }
  }
  sliding = false;
  dirty = true;  // with what changed meanwhile
}

void slideDraw() {
  if (!frame || !sideFrame[0] || !sideFrame[1] || !clockFrame) return;
  const uint32_t t0 = micros();
  if (slideSideways) {  // the page slides off to one side, the clock stays put and shows where it left
    const int shift = constrain((int)lroundf(slideX), -SCREEN, SCREEN);
    if (!clockUnderReady) {  // it is normally drawn ahead of time, while idle; this is only if it was not
      drawClockUnder(clockFrame);
      clockUnderReady = true;
    }
    constexpr int ROWS = 2;
    static uint16_t rows[ROWS * SCREEN];
    lcd->startWrite();
    lcd->writeAddrWindow(0, 0, SCREEN, SCREEN);
    for (int y = 0; y < SCREEN; y += ROWS) {
      for (int k = 0; k < ROWS; k++) {
        uint16_t *out = rows + k * SCREEN;
        const uint16_t *page = frame + (y + k) * SCREEN, *clock = clockFrame + (y + k) * SCREEN;
        if (shift >= 0) {
          memcpy(out, clock, shift * 2);
          memcpy(out + shift, page, (SCREEN - shift) * 2);
        } else {
          memcpy(out, page - shift, (SCREEN + shift) * 2);
          memcpy(out + SCREEN + shift, clock + SCREEN + shift, -shift * 2);
        }
      }
      bus->writePixels(rows, ROWS * SCREEN);
    }
    lcd->endWrite();
    slideUs = micros() - t0;
    return;
  }
  const int offset = constrain((int)lroundf(slideX), -SCREEN, SCREEN), side = offset < 0;
  if (offset && !sideIsReady(side)) {  // normally drawn ahead of time, while idle; this is only if it was not
    drawSide(side);
    sideKey[side] = sideWant(side);
  }
  // Both pages go straight to the screen, a few rows at a time.
  constexpr int ROWS = 2;
  static uint16_t rows[ROWS * SCREEN];
  lcd->startWrite();
  lcd->writeAddrWindow(0, 0, SCREEN, SCREEN);
  for (int y = 0; y < SCREEN; y += ROWS) {
    for (int k = 0; k < ROWS; k++) {
      uint16_t *out = rows + k * SCREEN;
      const int from = y + k - offset;
      memcpy(out, from < 0 ? sideFrame[0] + (from + SCREEN) * SCREEN
                  : from < SCREEN ? frame + from * SCREEN : sideFrame[1] + (from - SCREEN) * SCREEN, SCREEN * 2);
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
  if (useBle()) return ble.consumer(usage);
  if (!hid.ready()) return;
  consumer.press(usage);
  consumer.release();
}

// The touch chip is read every few milliseconds by its own task, so a quick tap is not missed while the screen is being redrawn (a
// full clock takes over 100 ms): the loop is told what the finger is doing now, and that it touched even if it has already lifted.
struct {
  volatile bool valid = false, down = false, sawDown = false;
  volatile int x = 0, y = 0, sawX = 0, sawY = 0;
  volatile bool swipe = false;  // the chip itself saw a vertical swipe during this touch (it keeps tracking when ours loses the start)
} touchNow;

bool readTouchChip(bool &down, int &x, int &y, uint8_t &gesture) {
  xSemaphoreTake(i2cLock, portMAX_DELAY);
  uint8_t d[6];
  bool ok = false;
  Wire.beginTransmission(TOUCH_ADDR);
  Wire.write(0x01);  // gesture, fingers, then the position
  if (Wire.endTransmission() == 0 && Wire.requestFrom(TOUCH_ADDR, (uint8_t)6) == 6) {
    for (uint8_t &b : d) b = Wire.read();
    ok = true;
  }
  xSemaphoreGive(i2cLock);
  if (!ok) return false;
  gesture = d[0];  // 1 and 2: a swipe up or down
  down = (d[1] & 0x0F) != 0;
  x = ((d[2] & 0x0F) << 8) | d[3];
  y = ((d[4] & 0x0F) << 8) | d[5];
  return true;
}

void touchTask(void *) {
  for (;;) {
    bool down;
    int x, y;
    uint8_t gesture;
    if (readTouchChip(down, x, y, gesture)) {
      if (gesture == 1 || gesture == 2) touchNow.swipe = true;
      if (down) {
        if (!touchNow.down) touchNow.sawX = x, touchNow.sawY = y, touchNow.sawDown = true, touchNow.swipe = false;  // where it first landed
        touchNow.x = x, touchNow.y = y;
      }
      touchNow.down = down;
      touchNow.valid = true;
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

bool readTouch(bool &down, int &x, int &y) {
  if (!touchNow.valid) return false;
  down = touchNow.down;
  x = touchNow.x, y = touchNow.y;
  static bool endPending = false;  // after such a short press, where the finger lifted, so a quick flick is still a flick
  if (!down && touchNow.sawDown) {
    down = true, x = touchNow.sawX, y = touchNow.sawY;  // it came and went between two looks: a short press
    endPending = abs(touchNow.x - x) + abs(touchNow.y - y) > 4;
  } else if (!down && endPending) {
    down = true;
    endPending = false;
  }
  if (down) touchNow.sawDown = false;
  if (usbOnTop) {
    x = SCREEN - 1 - x;
    y = SCREEN - 1 - y;
  }
  return true;
}

// The ring on a top level screen with no computer connected turns the pages: the next one (or the one before) slides in from the side.
bool ringTurnsPages() {
  if (linkUp || panel || sliding || ringing) return false;
  if (page == PAGE_HOME) return !timerView && !forecastView;
  if (page == PAGE_DICE) return true;
  if (page == PAGE_MEMO) return memoView == MV_RECORD && !memoBusy;
  return false;
}

void turnPage(int direction) {
  int list[PAGE_COUNT];
  const int n = shownPages(list);
  int at = 0;
  for (int k = 0; k < n; k++)
    if (list[k] == page) at = k;
  const int next = list[((at + direction) % n + n) % n];
  if (next == page) return;
  if (next == PAGE_MEMO && !memoBusy) memoCountFiles(), memoArrivalDone = true;
  const int was = page;
  page = next;  // draw the new page...
  drawPage(clockFrame, next);
  page = was;  // ...while the old one is still the one on screen
  slidePage = next;
  slideToPage = clockUnderReady = true;
  slideBeginSideways();
  slideRelease(direction);
}

void panelTap(int x, int y) {
  lastActivity = millis();
  if (panel == PANEL_LAUNCHER) {
    int list[PAGE_COUNT];
    const int shown = shownPages(list);
    int i = Ui::radialHit(x, y, shown);
    if (i < 0) return;
    i = i == shown ? launcherSelected : list[i];  // the middle: the one the knob is on
    haptic(EFFECT_CLICK);
    // Get the page ready first, so the slide back shows it finished: what it needs when it is arrived at, then its picture.
    if (i == PAGE_MEMO && page != PAGE_MEMO && !memoBusy) memoCountFiles(), memoArrivalDone = true;
    if (i == PAGE_CAMERA && page != PAGE_CAMERA) cameraReview = false;
    page = i;
    drawPage(sideFrame[0], page);  // the side the menu slides back to
    sideKey[0] = sideWant(0);
    slideTo(-1);
    return;
  }
  if (adjusting) {
    if (!Ui::okHit(x, y)) return;
    adjusting = false;
  } else {
    const int button = Ui::quickHit(x, y);
    if (button < 0) return;
    if (button == 0) adjusting = true;
    if (button == 1) settings.putBool("vibrate", vibrate = !vibrate);
    if (button == 2) settings.putBool("quiet", quiet = !quiet);
    if (button == QUICK_NOTES) {
      if (!unread) return;
      unread = 0;
    }
  }
  haptic(EFFECT_CLICK);
  dirty = true;
}

void pollTouch() {
  static bool wasDown = false, moved = false;
  static int startX, startY, lastX, lastY;
  static uint32_t startMs, lastMs;
  static enum { NO_DRAG, DRAG_PANEL, DRAG_NOTHING, DRAG_RING, DRAG_PAD, DRAG_KEYS, DRAG_AWAY, DRAG_MEMO, DRAG_LIST, DRAG_REVEAL } drag;
  static int listBase = 0;  // where the selection was when a finger started dragging a list
  static int dragY, dragX;  // where the drag began
  static float vx;
  static int padX, padY;  // the last place on the touchpad
  static float vy;   // pixels a second
  static int fallbackStep = 0;  // a touch that began in a panel band: -1 the notifications, 1 the menu; the chip's own swipe can still open it
  static uint32_t fallbackUntil = 0, settleUntil = 0;
  bool down;
  int x, y;
  if (!readTouch(down, x, y)) return;
  fingerDown = down;
  if (!down) edgeTouch = false;
  else if (!wasDown) {  // a band is switched off while its own panel is showing: the notifications have their own content at the top, the menu at the bottom
    edgeTouch = (y <= EDGE_TOP && panel != PANEL_QUICK) || (y >= EDGE_BOTTOM && panel != PANEL_LAUNCHER);
  }
  const uint32_t touchMs = millis();
  if (down && wasDown && touchMs > lastMs) {
    vy = vy * 0.6f + 0.4f * 1000 * (y - lastY) / (touchMs - lastMs);
    vx = vx * 0.6f + 0.4f * 1000 * (x - lastX) / (touchMs - lastMs);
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
    moved = false;
    drag = NO_DRAG;
    vy = vx = 0;
    if (sliding) slideFinish();
    fallbackStep = 0;
    if (!panel && !ringing) {
      if (y <= EDGE_TOP) fallbackStep = -1;
      else if (y >= EDGE_BOTTOM) fallbackStep = 1;
    }
    // Right at the rim the chip's first readings jump about: the touch starts from the first steady one.
    settleUntil = hypotf(x - 180, y - 180) > 160 ? millis() + 60 : 0;
    if (page == PAGE_MEDIA && scrubView && !panel && mediaCanSeek && title[0] && y > EDGE_TOP && y < EDGE_BOTTOM && Ui::scrubTouch(x, y, mediaLength) >= 0) drag = DRAG_RING;  // a finger on the ring moves the position
  }
  if (down && wasDown && drag == NO_DRAG && millis() < settleUntil) startX = x, startY = y;
  if (down && !wasDown && page == PAGE_CAMERA && !cameraReview && !panel && !ringing && !edgeTouch) {  // a wedge lights as the finger lands
    const int w = Ui::cameraShutterHit(x, y) ? 4 : Ui::cameraTimerHit(x, y) ? 0 : -1;
    if (w >= 0) cameraPressed = w, dirty = true;
  }
  if (down && !wasDown && drag == NO_DRAG && page == PAGE_SCROLL && !pcKeys && !panel && !ringing && y > EDGE_TOP && y < EDGE_BOTTOM && hypotf(x - 180, y - 180) < PAD_RADIUS) {
    drag = DRAG_PAD;  // a finger on the touchpad: the swipes for the panel and menu start outside it
    padX = x;
    padY = y;
  }
  if (down && !wasDown && drag == NO_DRAG && page == PAGE_MEMO && memoView == MV_RECORD && !panel && !ringing && !memoBusy && y > EDGE_TOP && y < EDGE_BOTTOM && Ui::memoHit(x, y)) {
    drag = DRAG_MEMO;  // a finger on the button: it records until it lifts
    memoStart();
    haptic(EFFECT_CLICK);
    dirty = true;
  }
  if (down && !wasDown && drag == NO_DRAG && ((page == PAGE_SETTINGS && typingFlow()) || (page == PAGE_SCROLL && pcKeys)) && !panel && !ringing &&
      Ui::keyHit(x, y) >= 0) {
    drag = DRAG_KEYS;  // a finger on the keys: the wedge under it is picked when it lifts
    if (keyGroup < 0) keyGroup = Ui::keyHit(x, y);  // the group under the finger opens at once
    edgeTouch = false;  // the lower keys are in the menu's band, but a finger on a key is for typing: draw at once, and no menu from the chip's swipe
    fallbackStep = 0;
  }
  if (down && drag == DRAG_MEMO) {
    lastActivity = millis();
  } else if (down && drag == DRAG_KEYS) {
    const int hot = Ui::keyHit(x, y);
    if (hot != keyHot) keyHot = hot, dirty = true;
    if (max(abs(x - startX), abs(y - startY)) > DRAG_START_MOVE) moved = true;
    lastActivity = millis();
  } else if (down && drag == DRAG_PAD) {
    if (canSend() && wasDown) {
      const int dx = (x - padX) * 2, dy = (y - padY) * 2;
      if (dx || dy) sendMouse(dx, dy, 0);
    }
    padX = x;
    padY = y;
    if (max(abs(x - startX), abs(y - startY)) > DRAG_START_MOVE) moved = true;
    const bool pressing = !moved && Ui::padKeyHit(startX, startY);
    if (pressing != padKeyPressed) padKeyPressed = pressing, dirty = true;
    lastActivity = millis();
  } else if (down && drag == DRAG_RING) {
    const int at = Ui::scrubTouch(x, y, mediaLength);
    if (at >= 0) {
      const uint32_t now = millis();
      mediaAt = constrain(at, 0, max(mediaLength - 1, 0));
      mediaAtMs = now;
      scrubMs = now | 1;
      scrubSent = false;
      moved = true;
      lastActivity = now;
      dirty = true;
    }
  } else if (down && !wasDown) {
  } else if (down && drag == DRAG_LIST) {
    // a finger dragging a list: the entry under it follows
    int *sel = page == PAGE_MEMO ? &memoSelected : listFlow() ? &listSelected : &settingsSelected;
    const int count = page == PAGE_MEMO ? memoListCount : listFlow() ? flowCount() : Ui::SETTING_COUNT;
    const int to = constrain(listBase - (int)lroundf((y - startY) / (float)Ui::SETTING_STEP), 0, max(count - 1, 0));
    if (to != *sel) *sel = to, haptic(EFFECT_TICK), dirty = true;
    moved = true;
    lastActivity = millis();
  } else if (down) {
    if (drag == NO_DRAG && !ringing && !panel && max(abs(x - startX), abs(y - startY)) > DRAG_START_MOVE && abs(y - startY) > abs(x - startX) &&
        startY > EDGE_TOP && startY < EDGE_BOTTOM &&
        ((page == PAGE_SETTINGS && (flow == FLOW_NONE || listFlow())) || (page == PAGE_MEMO && memoView == MV_LIST))) {
      drag = DRAG_LIST;  // from the middle of a list, up and down moves along it; the panels come from the edges
      listBase = page == PAGE_MEMO ? memoSelected : listFlow() ? listSelected : settingsSelected;
      memoRevealed = false;  // scrolling puts a revealed delete button away
      moved = true;
    }
    if (drag == NO_DRAG && !ringing && (edgeTouch ? (abs(y - startY) >= 8 || abs(x - startX) >= 36)  // along the edge a finger first slides sideways a little: wait for a real direction
                                                                                              : max(abs(x - startX), abs(y - startY)) > DRAG_START_MOVE)) {
      dragY = edgeTouch ? startY : y;  // the panel follows from where the finger first touched
      // From an edge, a swipe that goes the right way and is at least half as much up or down as sideways counts: a finger often
      // starts a little crooked, and a round screen's edge curves away.
      const bool toPanel = (startY >= EDGE_BOTTOM && y < startY) || (startY <= EDGE_TOP && y > startY);
      const bool crooked = edgeTouch && toPanel && abs(y - startY) * 2 >= abs(x - startX);
      if (abs(x - startX) > abs(y - startY) && !crooked) {
        if (!panel && !edgeTouch && (memoRevealed || x < startX) &&
            ((page == PAGE_MEMO && memoView == MV_LIST && memoListCount && Ui::listHit(startY, memoSelected, memoListCount) == memoSelected) ||
             (page == PAGE_SETTINGS && flow == FLOW_WIFI && wifiRowIds[listSelected] == 1 && Ui::listHit(startY, listSelected, wifiRowCount()) == listSelected) ||
             (page == PAGE_SETTINGS && flow == FLOW_BT && btRowIds[listSelected] >= 10 && Ui::listHit(startY, listSelected, btRowCount()) == listSelected))) {
          drag = DRAG_REVEAL;  // the memo slides with the finger, off the red delete layer under it
          revealDragging = true;
        } else if (((page == PAGE_HOME && (forecastView || timerView)) || (page == PAGE_CAMERA && cameraReview)) && !panel) {
          drag = DRAG_AWAY;  // swipe it off, either way, to the clock
          dragX = x;
          slideBeginSideways();
        } else {
          drag = DRAG_NOTHING;  // no page swipes: pages come from the menu
        }
      } else if (panel || (y < startY && startY >= EDGE_BOTTOM) || (y > startY && startY <= EDGE_TOP)) {
        drag = DRAG_PANEL;  // up from the bottom edge: the app menu; down from the top edge: notifications. The same on every screen
        slideBegin();
      } else {
        drag = DRAG_NOTHING;  // a vertical drag anywhere else is for the screen itself (a list, say), or nothing
      }
    }
    if (drag != NO_DRAG) {
      moved = true;
      lastActivity = millis();
    }
    if (drag == DRAG_REVEAL) {
      memoRevealNow = constrain((memoRevealed ? 1.0f : 0.0f) + (startX - x) / (float)MEMO_DELETE_ROOM, 0.0f, 1.0f);
      dirty = true;
    }
    if (drag == DRAG_AWAY && sliding) slideX = x - dragX;
    if (drag == DRAG_PANEL && sliding) {
      slideX = y - dragY;
      if (!panelStepAllowed(slideX < 0 ? 1 : -1)) slideX = 0;
    }
  } else if (wasDown) {
    if (cameraPressed >= 0) cameraPressed = -1, dirty = true;
    if (fallbackStep) fallbackUntil = millis() + 250;  // the chip may report its swipe a moment after the lift
    if (drag == DRAG_REVEAL) {  // let go: it settles open or shut, by where it is or where a flick was heading
      const bool open = vx < -300 ? true : vx > 300 ? false : memoRevealNow > 0.5f;
      if (open != memoRevealed) haptic(EFFECT_TICK);
      memoRevealed = open;
      revealDragging = false;
      lastActivity = millis();
      dirty = true;
    } else if (drag == DRAG_RING) {
      // the position was sent as it moved
    } else if (drag == DRAG_KEYS) {
      const int length = strlen(typed), key = keyGroup >= 0 && keyHot >= 0 ? Ui::keyAtSlot(keyGroup, keyHot) : -1;
      if (key >= 0 && (length < 63 || page == PAGE_SCROLL)) {  // lifting over a key types it: a plain tap lands on the group's own first key
        const char c = Ui::keyChar(keyGroup, key, keyMode);
        if (page == PAGE_SCROLL) {
          sendType(c);
          if (length >= 40) memmove(typed, typed + 1, length), typed[40] = 0;  // the box only shows the last few characters
          typed[strlen(typed) + 1] = 0, typed[strlen(typed)] = c;
        } else {
          typed[length] = c, typed[length + 1] = 0;
        }
        if (keyMode == 1) keyMode = 0;  // shift is for one letter
      }
      keyGroup = -1;  // typed, or cancelled by lifting off the keys
      keyHot = -1;
      haptic(EFFECT_CLICK);
      lastActivity = millis();
      dirty = true;
    } else if (drag == DRAG_LIST) {
      // the selection followed the finger
    } else if (drag == DRAG_MEMO) {
      memoStop = true;
      haptic(EFFECT_CLICK);
      lastActivity = millis();
      dirty = true;
    } else if (drag == DRAG_PAD) {
      padKeyPressed = false;
      if (!moved && millis() - startMs <= TAP_MAX_MS) {
        haptic(EFFECT_CLICK);
        if (Ui::padKeyHit(startX, startY)) {  // a direct tap on the keyboard button
          pcKeys = true;
          typed[0] = 0, keyGroup = -1, keyMode = 0, keyHot = -1;
        } else if (canSend()) {
          sendClick();
        }
      }
      dirty = true;
    } else if (ringing) {
      stopRinging();
    } else if (panel && !showNote && drag == NO_DRAG && !moved) {
      panelTap(startX, startY);
    } else if (drag == DRAG_NOTHING && !panel && abs(lastX - startX) > SWIPE_BACK_MOVE && ((page == PAGE_MEDIA && scrubView) || (page == PAGE_SETTINGS && flow != FLOW_NONE) || (page == PAGE_MEMO && memoView != MV_RECORD) || (page == PAGE_SCROLL && pcKeys))) {
      if (page == PAGE_SCROLL) pcKeys = false, typed[0] = 0;
      if (page == PAGE_MEMO) {
        if (memoView == MV_PLAY) playStop = true;
        memoView = memoView == MV_PLAY ? MV_LIST : MV_RECORD;
        memoRevealed = false;
      }
      if (page == PAGE_SETTINGS) {  // a swipe either way goes back a step
        memoRevealed = false;
        if (flow == FLOW_PAIRCODE) ble.confirm(false), flow = FLOW_BT;  // refused: back to the list
        else flow = flow == FLOW_PASSWORD ? (chosen >= 0 ? FLOW_LIST : FLOW_SECURITY) : flow == FLOW_SECURITY ? FLOW_NAME : flow == FLOW_NAME || flow == FLOW_LIST ? (flow == FLOW_NAME ? FLOW_LIST : FLOW_WIFI) : FLOW_NONE;
        if (flow == FLOW_NAME) strlcpy(typed, hiddenName, sizeof typed);  // back to the name that was typed
      }
      forecastView = scrubView = false;  // ...or to the clock, or to now playing
      lastActivity = millis();
      dirty = true;
    } else if (drag == DRAG_AWAY) {
      const float reach = slideX + vx * 0.12f;  // where a flick would carry it
      if (sliding) {
        slideHeld = false;
        slideTarget = fabsf(reach) > SCREEN / 3 ? (slideX < 0 ? -SCREEN : SCREEN) : 0;
        if (slideTarget) haptic(EFFECT_TICK);
      }
    } else if (drag == DRAG_PANEL) {
      const float reach = slideX + vy * 0.12f;  // where a flick would carry it
      if (sliding) slideRelease(slideX < 0 && reach < -SCREEN / 3 ? 1 : slideX > 0 && reach > SCREEN / 3 ? -1 : 0);
    } else if (!moved && millis() - startMs <= TAP_MAX_MS) {
      haptic(EFFECT_CLICK);
      if (showNote) {  // the popup: seen that one
        unread--;
        showNote = false;
        lastActivity = millis();
        dirty = true;
      } else if (showVolume) {  // the volume screen, brought up by turning the knob: tap to mute (or unmute)
        sendKey(CONSUMER_CONTROL_MUTE);
        touchVolume();
      } else if (page == PAGE_HOME && timerView) {
        if (timerTotalS && startX < TIMER_CANCEL_MAX_X && startY > TIMER_BUTTONS_Y) {
          timerTotalS = 0;
          timerRunning = false;
        } else {
          timerTap();
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_HOME && !forecastView) {
        if ((haveData || net.timeReady()) && Ui::timeHit(startX, startY)) {
          showVolume = false;
          timerView = true;
          lastActivity = millis();
          dirty = true;
        } else if ((haveData || net.timeReady()) && Ui::weatherHit(wall, startX, startY)) {
          showVolume = false;
          forecastView = true;
          lastActivity = millis();
          dirty = true;
        } else {
          lastActivity = millis();  // a tap elsewhere on the clock does nothing
        }
      } else if (page == PAGE_SETTINGS && flow == FLOW_WIFI) {
        if (memoRevealed) {
          if (Ui::memoDeleteHit(startX, startY)) {  // the red button: swiping it into view was the asking
            net.setNetwork("", "");
            listSelected = constrain(listSelected, 0, wifiRowCount() - 1);
          }
          memoRevealed = false;  // any other tap puts the button away
        } else {
          const int hit = Ui::listHit(startY, listSelected, wifiRowCount());
          if (hit >= 0 && hit != listSelected) {
            listSelected = hit;
          } else if (hit >= 0) {
            if (wifiRowIds[hit] == 0) {
              net.setEnabled(!net.isEnabled());
              listSelected = constrain(listSelected, 0, wifiRowCount() - 1);
            } else if (wifiRowIds[hit] == 2) {
              net.requestScan();
              flow = FLOW_SCAN;
            }
          }
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_PAIRCODE) {
        ble.confirm(true);  // the same six digits on both: pair
        flow = FLOW_BT;
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_BT) {
        if (memoRevealed) {
          if (Ui::memoDeleteHit(startX, startY) && btRowIds[listSelected] >= 10) {
            ble.forget(btRowIds[listSelected] - 10);
            listSelected = constrain(listSelected, 0, btRowCount() - 1);
          }
          memoRevealed = false;
        } else {
          const int hit = Ui::listHit(startY, listSelected, btRowCount());
          if (hit >= 0 && hit != listSelected) {
            listSelected = hit;
          } else if (hit >= 0) {
            if (btRowIds[hit] == 0) {
              ble.setEnabled(!ble.enabled());
              listSelected = constrain(listSelected, 0, btRowCount() - 1);
            } else if (btRowIds[hit] == 1) {
              ble.setPairing(!ble.pairing());
            } else if (btRowIds[hit] == 2) {  // computer or phone: what the knob offers changes, so Bluetooth starts again, and the pairings go
              ble.setPhoneMode(!ble.phoneMode());
              haptic(EFFECT_CLICK);
              delay(300);
              ESP.restart();
            }
          }
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_SECURITY) {
        const int hit = Ui::listHit(startY, listSelected, 2);
        if (hit >= 0 && hit != listSelected) {
          listSelected = hit;
        } else if (hit == 0) {
          typed[0] = 0, keyGroup = -1, keyMode = 0, keyShow = false;
          flow = FLOW_PASSWORD;
        } else if (hit == 1) {  // open: no password
          net.setNetwork(hiddenName, "");
          flow = FLOW_NONE;
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_LIST) {
        const int hit = Ui::listHit(startY, listSelected, net.foundCount() + 1);
        if (hit >= 0 && hit != listSelected) {
          listSelected = hit;
        } else if (hit == net.foundCount()) {  // a network that is not in the list: its name first
          chosen = -1;
          hiddenName[0] = 0;
          typed[0] = 0, keyGroup = -1, keyMode = 0, keyShow = false;
          flow = FLOW_NAME;
        } else if (hit >= 0) {
          chosen = hit;
          typed[0] = 0, keyGroup = -1, keyMode = 0, keyShow = false;
          if (net.foundAt(hit).locked) {
            flow = FLOW_PASSWORD;
          } else {  // an open network: no password
            net.setNetwork(net.foundAt(hit).ssid, "");
            flow = FLOW_NONE;
          }
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SCROLL && pcKeys) {
        const int button = Ui::keyButtonHit(startX, startY), length = strlen(typed);
        if (button == 0) {
          sendType(KEY_BACKSPACE);
          if (length) typed[length - 1] = 0;
        } else if (button == 1) {
          sendType(' ');
          if (length < 40) typed[length] = ' ', typed[length + 1] = 0;
        } else if (button == 2) {  // shift: once for the next letter, twice (quickly) to lock, again to turn off
          static uint32_t shiftAt = 0;
          const uint32_t now = millis();
          keyMode = keyMode == 0 ? 1 : keyMode == 1 && now - shiftAt < 400 ? 2 : 0;
          shiftAt = now;
        } else if (button == 3) {  // Enter
          sendType(KEY_RETURN);
          typed[0] = 0;
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && typingFlow()) {
        const int button = Ui::keyButtonHit(startX, startY), length = strlen(typed);
        if (Ui::keyFieldHit(startX, startY)) keyShow = !keyShow;
        else if (button == 0 && length) typed[length - 1] = 0;
        else if (button == 1 && length < 63) typed[length] = ' ', typed[length + 1] = 0;
        else if (button == 2) {  // shift: once for the next letter, twice (quickly) to lock, again to turn off
          static uint32_t shiftAt = 0;
          const uint32_t now = millis();
          keyMode = keyMode == 0 ? 1 : keyMode == 1 && now - shiftAt < 400 ? 2 : 0;
          shiftAt = now;
        }
        else if (button == 3 && flow == FLOW_NAME) {  // Next: how the network is secured
          if (length) {
            strlcpy(hiddenName, typed, sizeof hiddenName);
            typed[0] = 0;
            flow = FLOW_SECURITY;
            listSelected = 0, listScroll = 0;
          }
        } else if (button == 3) {  // OK: join
          net.setNetwork(chosen >= 0 ? net.foundAt(chosen).ssid : hiddenName, typed);
          typed[0] = 0;
          flow = FLOW_NONE;
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS) {
        const int hit = Ui::settingsHit(startY, settingsSelected);
        if (hit >= 0 && hit != settingsSelected) {
          settingsSelected = hit;  // bring it to the middle
        } else if (hit >= 0) {
          switch (hit) {
            case 0:  // the Wi-Fi menu
              flow = FLOW_WIFI;
              listSelected = 0, listScroll = 0;
              memoRevealed = false, memoRevealNow = 0;
              break;
            case 1: net.refresh(); break;
            case 2: net.setFahrenheit(!net.fahrenheitUnits()); break;
            case 3: net.setClock24(!net.is24Hour()); break;
            case 4:  // turn the picture and touch half way round
              settings.putBool("usbOnTop", usbOnTop = !usbOnTop);
              lcd->setRotation(usbOnTop ? 2 : 0);
              break;
            case 5: settings.putBool("usage", showUsage = !showUsage); clockUnderReady = false; break;
            case 6: settings.putBool("btFirst", bluetoothFirst = !bluetoothFirst); break;
            case 7:  // the Bluetooth menu
              flow = FLOW_BT;
              listSelected = 0, listScroll = 0;
              memoRevealed = false, memoRevealNow = 0;
              break;
          }
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_MEDIA && !scrubView && title[0] && Ui::titleHit(startX, startY)) {
        scrubView = true;
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_MEDIA) {
        if (title[0]) {  // the PC tells the player, and sends back what happened
          hostf("MEDIA %s", scrubView ? "play" : startX < 138 ? "previous" : startX > 222 ? "next" : "play");
        } else {  // no player to tell: press the media key for whatever listens
          sendKey(startX < 138 ? CONSUMER_CONTROL_SCAN_PREVIOUS : startX > 222 ? CONSUMER_CONTROL_SCAN_NEXT : CONSUMER_CONTROL_PLAY_PAUSE);
        }
        lastActivity = millis();
      } else if (page == PAGE_CAMERA) {
        if (cameraReview) {
          // only a preview: nothing to tap
        } else {
          if (Ui::cameraShutterHit(startX, startY)) {
            if (cameraCountEnd) {
              cameraCountEnd = 0;  // a tap during the countdown cancels it
            } else if (cameraAsking) {
              // still waiting for the phone
            } else if (appUp) {  // the phone opens its camera if it is not open (and then the next press takes the picture)
              cameraAsking = true;
              cameraAskedAt = millis();
              hostf("CAMOPEN");
            } else {
              cameraShutterGo();  // no app on the phone to ask: the key, and hope
            }
            haptic(EFFECT_CLICK);
          } else if (Ui::cameraTimerHit(startX, startY) && !cameraCountEnd) {
            cam.timer = cam.timer == 0 ? 3 : cam.timer == 3 ? 10 : 0;
            settings.putInt("camTimer", cam.timer);
            haptic(EFFECT_CLICK);
          }
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_DICE) {
        diceTap(startX, startY);
        lastActivity = millis();
      } else if (page == PAGE_MEMO) {
        if (memoView == MV_LIST && memoRevealed) {
          if (Ui::memoDeleteHit(startX, startY) && !memoBusy && memoSelected < memoListCount) {  // the red button: swiping it into view was the asking
            char path[64];
            snprintf(path, sizeof path, "/memos/%s", memoNames[memoSelected]);
            SD_MMC.remove(path);
            loadMemoList();
            memoCountFiles();
            memoSelected = constrain(memoSelected, 0, max(memoListCount - 1, 0));
            memoScroll = memoSelected;
            if (!memoListCount) memoView = MV_RECORD;
          }
          memoRevealed = false;  // any other tap puts the button away
        } else if (memoView == MV_LIST) {
          const int hit = Ui::listHit(startY, memoSelected, memoListCount);
          if (hit >= 0 && hit == memoSelected) playMemo(hit);  // the middle one plays
          else if (hit >= 0) memoSelected = hit;
        } else if (memoView == MV_PLAY) {
          playPaused = !playPaused;
        } else if (!memoBusy && memoState == MEMO_READY && Ui::memoFooterHit(startX, startY)) {
          loadMemoList();  // the footer opens the list
          memoSelected = 0, memoScroll = 0;
          memoView = MV_LIST;
        }
        haptic(EFFECT_CLICK);
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SCROLL) {
        // a tap outside the pad does nothing
        lastActivity = millis();
      } else {
        lastActivity = millis();  // a tap on a screen with nothing to tap does nothing
      }
    }
  }
  if (fallbackStep && (drag == DRAG_PANEL || panel || ringing)) fallbackStep = 0;
  else if (fallbackStep && !down && millis() > fallbackUntil) fallbackStep = 0;
  else if (fallbackStep && touchNow.swipe && (drag == NO_DRAG || drag == DRAG_NOTHING) && !sliding && panelStepAllowed(fallbackStep) &&
           (fallbackStep < 0 ? y > startY - 10 : y < startY + 10)) {  // not heading for the edge it started at
    slideTo(fallbackStep);
    drag = DRAG_NOTHING;
    fallbackStep = 0;
    touchNow.swipe = false;
  }
  wasDown = down;
}

void setup() {
  Serial.setRxBufferSize(8192);  // the covers arrive as a burst of text
  pinMode(PIN_KNOB_CW, INPUT_PULLUP);
  pinMode(PIN_KNOB_CCW, INPUT_PULLUP);

  pinMode(PIN_TOUCH_RST, OUTPUT);
  digitalWrite(PIN_TOUCH_RST, LOW);
  delay(10);
  digitalWrite(PIN_TOUCH_RST, HIGH);
  delay(60);
  i2cLock = xSemaphoreCreateMutex();
  Wire.begin(PIN_SDA, PIN_SCL, 400000);
  Wire.beginTransmission(TOUCH_ADDR);  // keep the touch chip awake for polling
  Wire.write(0xFE);
  Wire.write(0x01);
  Wire.endTransmission();

  hapticBegin();
  xTaskCreatePinnedToCore(touchTask, "touch", 4096, nullptr, 4, nullptr, 0);

  settings.begin("knob");
  srand(esp_random());
  brightness = constrain(settings.getInt("brightness", 80), 5, 100);
  headphoneVolume = constrain(settings.getInt("hpvol", 30), 0, 100);
  vibrate = settings.getBool("vibrate", true);
  quiet = settings.getBool("quiet", false);
  usbOnTop = settings.getBool("usbOnTop", true);
  showUsage = settings.getBool("usage", true);
  bluetoothFirst = settings.getBool("btFirst", false);

  net.begin(settings);
  photoBuf = (uint8_t *)ps_malloc(PHOTO_MAX);
  photoPixels = (uint16_t *)ps_malloc(SCREEN * SCREEN * 2);
  cam.timer = settings.getInt("camTimer", 0);
  ble.begin(settings);
  mountSd();
  lcd->begin(80000000);
  lcd->setRotation(usbOnTop ? 2 : 0);
  lcd->fillScreen(0);
  ledcAttach(PIN_BACKLIGHT, 20000, 8);
  for (uint16_t **f : {&frame, &sideFrame[0], &sideFrame[1], &clockFrame}) *f = (uint16_t *)ps_malloc(SCREEN * SCREEN * sizeof(uint16_t));
  loadWeather();  // the pictures on the SD card

  consumer.begin();
  pcKeyboard.begin();
  mouse.begin();
  USB.begin();
  xTaskCreate(knobTask, "knob", 2048, nullptr, 5, nullptr);
}

void loop() {
  memoPump();
  if (hid.ready()) {
    usbUp = true;
    linkSeenAt = millis();
  } else if (usbUp && millis() - linkSeenAt > 2500) {
    usbUp = false;
  }
  ble.tick();
  if (!ble.connected()) appUp = false;
  {  // a pairing wants its six digits compared: show them, wherever the knob is
    uint32_t pin;
    if (ble.confirmWanted(pin) && flow != FLOW_PAIRCODE && !panel && !sliding) {
      page = PAGE_SETTINGS;
      flow = FLOW_PAIRCODE;
      lastActivity = millis();
      dirty = true;
    } else if (flow == FLOW_PAIRCODE && !ble.confirmWanted(pin)) {
      flow = FLOW_BT;
      dirty = true;
    }
    static uint32_t secondsShown = 0;  // the pairing countdown, and the camera's, once a second
    if (page == PAGE_SETTINGS && flow == FLOW_BT && ble.pairing() && millis() - secondsShown > 500) secondsShown = millis(), dirty = true;
    if (page == PAGE_CAMERA && !cameraReview && cameraCountEnd && millis() - secondsShown > 250) secondsShown = millis(), dirty = true;
    if (cameraAsking && millis() - cameraAskedAt > 600) cameraAsking = false, cameraShutterGo(), dirty = true;  // no answer: carry on
    if (cameraCountEnd && (int32_t)(millis() - cameraCountEnd) >= 0) cameraCountEnd = 0, cameraShoot(), dirty = true;
    if (cameraTakenUntil && millis() > cameraTakenUntil) cameraTakenUntil = 0, dirty = true;
    if (cameraNoteUntil && millis() > cameraNoteUntil) cameraNoteUntil = 0, dirty = true;
  }
  const bool computer = usbUp || (ble.connected() && !ble.phoneMode()), phone = ble.connected() && ble.phoneMode();
  if (computer != linkUp || phone != phoneUp || ble.takeChange()) dirty = true;
  linkUp = computer;
  phoneUp = phone;
  if (!pageShown(page) && !sliding) {  // the computer went away: its pages go with it
    page = PAGE_HOME;
    pcKeys = false;
    dirty = true;
  }
  if (!pageShown(launcherSelected)) launcherSelected = PAGE_HOME;
  static uint32_t brightnessChangedAt = 0;
  int steps = knobSteps.exchange(0);
  if (steps) {
    haptic(EFFECT_TICK);
    if (ringing) {
      stopRinging();
      steps = 0;
    } else if (panel) {
      if (panel == PANEL_QUICK) {
        if (adjusting) {
          brightness = constrain(brightness + steps * 5, 5, 100);
          brightnessChangedAt = millis() | 1;
        }  // otherwise the knob does nothing here
        steps = 0;
      } else {
        int list[PAGE_COUNT];
        const int n = shownPages(list);
        int at = 0;
        for (int k = 0; k < n; k++)
          if (list[k] == launcherSelected) at = k;
        launcherSelected = list[((at + steps) % n + n) % n];
        steps = 0;
      }
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_CAMERA) {
      steps = 0;  // the ring has no job here
      lastActivity = millis();
    } else if (ringTurnsPages()) {
      turnPage(steps > 0 ? 1 : -1);
      steps = 0;
      lastActivity = millis();
    } else if (page == PAGE_MEDIA && scrubView && mediaCanSeek && title[0] && !showVolume) {
      mediaScrub(steps);
      steps = 0;
      showNote = false;
      lastActivity = millis();
    } else if (page == PAGE_HOME && timerView) {
      timerTurn(steps);
      steps = 0;
      showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_SETTINGS && typingFlow()) {
      steps = 0;  // nothing to turn on the keyboard
      lastActivity = millis();
    } else if (page == PAGE_SETTINGS && listFlow()) {
      listSelected = constrain(listSelected + steps, 0, max(flowCount() - 1, 0));
      memoRevealed = false;
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_SETTINGS && flow == FLOW_SCAN) {
      steps = 0;
    } else if (page == PAGE_SETTINGS) {
      settingsSelected = constrain(settingsSelected + steps, 0, Ui::SETTING_COUNT - 1);  // the knob goes through the list
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_MEMO && memoView != MV_RECORD) {  // the list and the player: the ring is the headphone volume
      headphoneVolume = constrain(headphoneVolume + steps * 2, 0, 100);  // the ring is the headphone volume while one plays
      hpShownAt = millis();
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
      hpSaveAt = millis() | 1;
    } else if (page == PAGE_SCROLL && pcKeys) {
      steps = 0;  // nothing to turn on the keyboard
      lastActivity = millis();
    } else if (page == PAGE_SCROLL) {
      sendMouse(0, 0, -steps);  // clockwise = down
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
  if (panel != PANEL_QUICK) adjusting = false;
  if (page != PAGE_HOME) timerView = forecastView = false;
  if (page != PAGE_CAMERA) cameraReview = false;
  if (page != PAGE_MEDIA || !title[0]) scrubView = false;
  if (page != PAGE_SETTINGS) flow = FLOW_NONE, typed[0] = 0;
  static int lastPage = -1;
  if (page == PAGE_MEMO) {
    static uint32_t drawnAt = 0;
    if (lastPage != PAGE_MEMO && !memoBusy && !memoArrivalDone) memoCountFiles(), dirty = true;  // arriving: look at the card
    if (lastPage != PAGE_MEMO) memoArrivalDone = false;
    if (memoState == MEMO_RECORDING && !panel && millis() - drawnAt > 60) drawnAt = millis(), dirty = true;
    if ((memoState == MEMO_SAVED || memoState == MEMO_PROBLEM) && !memoBusy && millis() - memoDoneAt > 2000) {
      memoState = MEMO_READY;
      memoCountFiles();
      dirty = true;
    }
  } else {
    if (!memoBusy && memoState != MEMO_READY) memoState = MEMO_READY;
    if (playBusy) playStop = true;  // leaving the page stops it
    memoView = MV_RECORD;
    if (!(page == PAGE_SETTINGS && (flow == FLOW_WIFI || flow == FLOW_BT))) {  // the same delete layer is on the Wi-Fi and Bluetooth lists
      memoRevealed = false;
      revealDragging = false;
      memoRevealNow = 0;
    }
  }
  static bool hpWasShown = false;
  if (page == PAGE_MEMO && hpShownAt) {  // the volume screen goes after a moment
    const bool shown = millis() - hpShownAt < 1500;
    if (hpWasShown && !shown) dirty = true;
    hpWasShown = shown;
  }
  if (hpSaveAt && millis() - hpSaveAt > 2000) settings.putInt("hpvol", headphoneVolume), hpSaveAt = 0;
  if (page == PAGE_MEMO && memoView == MV_PLAY) {
    static uint32_t playDrawnAt = 0;
    if (playFinished) {
      playFinished = false;
      memoView = MV_LIST;
      dirty = true;
    } else if (!panel && millis() - playDrawnAt > 250) {
      playDrawnAt = millis();
      dirty = true;
    }
  }
  if (((page == PAGE_MEMO && memoView == MV_LIST) || (page == PAGE_SETTINGS && (flow == FLOW_WIFI || flow == FLOW_BT))) && !revealDragging && memoRevealNow != (memoRevealed ? 1.0f : 0.0f)) {
    const float goal = memoRevealed ? 1.0f : 0.0f;
    memoRevealNow += (goal - memoRevealNow) * 0.4f;
    if (fabsf(goal - memoRevealNow) < 0.02f) memoRevealNow = goal;
    if (!panel) dirty = true;
  }
  if (page == PAGE_MEMO && memoView == MV_LIST && memoScroll != memoSelected) {
    memoScroll += (memoSelected - memoScroll) * 0.35f;
    if (fabsf(memoSelected - memoScroll) < 0.01f) memoScroll = memoSelected;
    if (!panel) dirty = true;
  }
  if (page != PAGE_SCROLL && pcKeys) pcKeys = false, typed[0] = 0;  // leaving the touchpad closes its keyboard
  lastPage = page;
  if (flow == FLOW_SCAN && net.scanDone()) {
    flow = FLOW_LIST;
    listSelected = 0;
    listScroll = 0;
    dirty = true;
  }
  if (panel && !sliding && !ringing && millis() - lastActivity > PANEL_CLOSE_MS) slideTo(panel == PANEL_QUICK ? 1 : -1);

  static uint32_t lastTouch = 0;
  if (millis() - lastTouch >= 15) {
    lastTouch = millis();
    pollTouch();
  }

  readSerial();
  readBle();
  static uint32_t netCheckedAt = 0;
  if (millis() - netCheckedAt > 1000) {  // what the knob's own WiFi knows fills in whatever the PC is not sending
    netCheckedAt = millis();
    net.take(netWeather);
    if (!haveData) {
      Clock fresh = wall;
      if (net.wallTime(fresh)) {
        if (strcmp(fresh.time, wall.time) || strcmp(fresh.ampm, wall.ampm)) dirty |= page == PAGE_HOME && !showVolume;
        strlcpy(wall.time, fresh.time, sizeof wall.time);
        strlcpy(wall.ampm, fresh.ampm, sizeof wall.ampm);
        strlcpy(wall.date, fresh.date, sizeof wall.date);
        strlcpy(wall.day, fresh.day, sizeof wall.day);
        strlcpy(wall.city, fresh.city, sizeof wall.city);
      }
      if (net.weatherReady() && (strcmp(wall.temp, netWeather.temp) || strcmp(wall.sky, netWeather.sky) || strcmp(wall.wind, netWeather.wind) || wall.icon != netWeather.icon)) {
        strlcpy(wall.temp, netWeather.temp, sizeof wall.temp);
        strlcpy(wall.sky, netWeather.sky, sizeof wall.sky);
        strlcpy(wall.range, netWeather.range, sizeof wall.range);
        strlcpy(wall.wind, netWeather.wind, sizeof wall.wind);
        wall.icon = netWeather.icon;
        for (int i = 0; i < FORECAST_DAYS; i++) forecast[i] = netWeather.days[i];
        dirty |= page == PAGE_HOME && !showVolume;
      }
    }
  }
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
    hostf("SEEK %d", mediaSeconds());
    scrubSent = true;
  }
  if (scrubMs && millis() - scrubMs > SCRUB_HOLD_MS) scrubMs = 0;
  if (page == PAGE_MEDIA && !panel && !showVolume) {
    static int shownAt = -1;
    if (mediaSeconds() != shownAt) dirty = true;
    shownAt = mediaSeconds();
  }
  if (page == PAGE_HOME && forecastView && !panel && !showVolume && !timerView && Ui::iconFrames(wall.icon) > 1) {  // the forecast icons move: about 12 frames a second
    static uint32_t animatedAt = 0;
    if (millis() - animatedAt >= 80) animatedAt = millis(), dirty = true;
  }
  diceStep();
  if (listScroll != listSelected) {  // the networks glide the same way
    static uint32_t listGlideMs = 0;
    const uint32_t now = millis();
    const float dt = listGlideMs ? min((now - listGlideMs) / 1000.0f, 0.05f) : 0.016f;
    listGlideMs = now;
    listScroll += (listSelected - listScroll) * (1 - expf(-dt * 16));
    if (fabsf(listSelected - listScroll) < 0.01f) listScroll = listSelected, listGlideMs = 0;
    if (page == PAGE_SETTINGS && listFlow() && !panel) dirty = true;
  }
  if (settingsScroll != settingsSelected) {  // glides to the chosen one
    static uint32_t glideMs = 0;
    const uint32_t now = millis();
    const float dt = glideMs ? min((now - glideMs) / 1000.0f, 0.05f) : 0.016f;
    glideMs = now;
    settingsScroll += (settingsSelected - settingsScroll) * (1 - expf(-dt * 16));
    if (fabsf(settingsSelected - settingsScroll) < 0.01f) settingsScroll = settingsSelected, glideMs = 0;
    if (page == PAGE_SETTINGS && !panel) dirty = true;
  }
  if (timerRunning) {
    static int shown = -1;
    int left = timerSeconds();
    if (left != shown) {
      shown = left;
      if (page == PAGE_HOME) dirty = true;
    }
    if (left == 0) {
      timerRunning = false;
      timerTotalS = 0;
      timerView = false;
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
  static uint32_t lastStep = 0;
  uint32_t now = millis();
  const float dt = min(now - lastStep, (uint32_t)50) / 1000.0f;
  if (sliding && ringing) {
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
  if (!forecastView && !timerView && !cameraReview && !slideToPage) clockUnderReady = false;  // drawn afresh each time one of them opens
  if (dirty && !sliding && !edgeTouch) {
    dirty = false;
    draw();
    frameMs = millis() - now;
  } else if (!sliding && !dirty && !edgeTouch && !panel && ((page == PAGE_HOME && (forecastView || timerView)) || (page == PAGE_CAMERA && cameraReview)) && !showVolume && !ringing &&
             (!clockUnderReady || strcmp(clockUnderTime, wall.time) || (timerView && millis() - clockUnderMs > 5000))) {
    // Idle: draw the clock that is revealed when this is swiped away, so the swipe can follow the finger straight away.
    drawClockUnder(clockFrame);
    clockUnderReady = true;
    clockUnderMs = millis();
    strlcpy(clockUnderTime, wall.time, sizeof clockUnderTime);
  }
  else if (!sliding && !dirty && !fingerDown && !edgeTouch && !showVolume && !showNote && !ringing) {
    // Idle: keep the notification panel and the app menu drawn, so a swipe can follow the finger straight away.
    for (int side = 0; side < 2; side++) {
      if (sideWant(side) && !sideIsReady(side) && sideFrame[side]) {
        drawSide(side);
        sideKey[side] = sideWant(side);
        break;  // one a turn, so touches and the ring are still looked at
      }
    }
  }
  updateBacklight();
  delay(1);
}
