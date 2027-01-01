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
#include "storage.h"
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
#include "display.h"
#include "motion.h"
#include "power.h"
#include <driver/gpio.h>
#include <esp_core_dump.h>
#include <soc/gpio_struct.h>
#include <esp_sleep.h>
#include <tusb.h>
#include "claude.h"
#include "remote.h"
#include "lan.h"
#include "usage.h"
#include "adpcm.h"
#include "speaker.h"
#include <JPEGDEC.h>

// Pins from the board schematic.
constexpr int PIN_KNOB_CW = 8;
constexpr int PIN_KNOB_CCW = 7;
constexpr int PIN_TOUCH_RST = 10, PIN_TOUCH_INT = 9;
constexpr int PIN_SDA = 11;
constexpr int PIN_SCL = 12;
constexpr int PIN_LCD_CS = 14, PIN_LCD_SCK = 13, PIN_LCD_RST = 21, PIN_BACKLIGHT = 47;
constexpr int PIN_LCD_D0 = 15, PIN_LCD_D1 = 16, PIN_LCD_D2 = 17, PIN_LCD_D3 = 18;
constexpr int PIN_BATTERY = 1;  // half the battery's voltage
constexpr uint8_t WAKERS[] = {PIN_TOUCH_INT, PIN_KNOB_CW, PIN_KNOB_CCW};  // what sleep may have set up; only a touch wakes it now, the ring did before
constexpr uint8_t TOUCH_ADDR = 0x15;   // CST816
constexpr uint8_t HAPTIC_ADDR = 0x5A;  // DRV2605

constexpr uint32_t VOLUME_SHOW_MS = 2500;
constexpr uint32_t NOTE_SHOW_MS = 6000;
constexpr uint32_t DATA_STALE_MS = 5000;
constexpr uint32_t DIM_AFTER_MS = 60000;
constexpr int LIGHT_BITS = 11, LIGHT_MOST = (1 << LIGHT_BITS) - 1, LIGHT_HZ = 19500;  // the backlight, in fine steps for the darkest: LIGHT_HZ << LIGHT_BITS has to stay under its clock's 40 MHz, or there is no light at all
static_assert((LIGHT_HZ << LIGHT_BITS) < 40000000, "the backlight would stay off");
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
    new Arduino_ESP32QSPI(PIN_LCD_CS, PIN_LCD_SCK, PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3, true);
bool volumeControl = true;  // the ring changes the computer's volume, and the volume screen comes up
bool showUsage = true;  // the Claude limits as bars round the clock
bool usbOnTop = true;  // turns the picture and touch half way round
Arduino_TFT *lcd = new Arduino_ST77916(bus, PIN_LCD_RST, 0, true, SCREEN, SCREEN, 0, 0, 0, 0,
                                       st77916_150_init_operations, sizeof(st77916_150_init_operations));
Display screen;  // sends the pictures, once lcd has started the display
uint16_t *frame = nullptr;

int page = PAGE_HOME;
Preferences settings;
Stats stats;
Clock wall;
Day forecast[FORECAST_DAYS];
Hours hours;
int forecastPage = 0;       // under the forecast's line: 0 the rest of today, 1 the next days, 2 the moon
float forecastSlide = 0, forecastBase = 0;  // where they are, on the way between them too
Glide forecastGlide;
uint32_t weatherSeen = 0;  // when the weather shown was last told, in seconds since 1970; it stays until there is newer
uint32_t weatherToldAt = 0;  // the same in millis(), until the time is known; 0 = done
struct SavedWeather {      // kept through a restart
  uint32_t seen;
  Clock clock;  // only its weather and city are used
  Day days[FORECAST_DAYS];
  Hours hours;
};
uint32_t weatherSaved = 0;  // the weatherSeen that was saved
Usage usage;             // as shown
UsageKnown usageKnown;   // the last report, kept through a restart
bool usageSaved = true;
uint32_t usageSavedAt = 0, computerEpoch = 0, computerEpochAt = 0;

// Seconds since 1970, from the internet or else the last computer that said so; 0 if neither has.
uint32_t epochNow() {
  const time_t own = time(nullptr);
  return own > 1700000000 ? (uint32_t)own : computerEpoch ? computerEpoch + (millis() - computerEpochAt) / 1000 : 0;
}
Net net;
NetWeather netWeather;  // the latest from the knob's own WiFi

constexpr int TIMER_MAX_S = 99 * 60;
int timerSetS = 5 * 60;    // what an unstarted timer shows
int timerTotalS = 0;       // 0 = not started
int timerLeftS = 0;        // while paused
uint32_t timerEndMs = 0;   // while running
bool timerRunning = false;
bool timerView = false;    // the timer is showing in place of the clock
// Beside the timer: the alarms, which the knob keeps and rings. A sideways swipe goes between the two.
Alarms alarms;
bool alarmTab = false;      // the list of them is showing, in place of the timer
bool alarmEditing = false;  // on top of the list, one is being set
Alarm alarmDraft;
int alarmField = 0;  // what the ring turns: 0 the hour, 1 the minutes
int alarmSelected = 0;  // the row in the middle; the last one adds an alarm
float alarmScroll = 0;
enum AwayTo { AWAY_CLOCK, AWAY_TAB, AWAY_LIST } awayTo = AWAY_CLOCK;  // what is under the screen that is swiped off
uint16_t *tabFrame = nullptr;  // the other of the two, drawn ahead of time while one is shown
uint16_t *tabStrip = nullptr;  // the rows with their names, while they slide
bool tabReady = false;
uint32_t tabAt = 0;
int awaySign = 0;  // the only way it may go: -1 left, 1 right, 0 either
bool forecastView = false;  // so is the forecast
bool calendarView = false;  // and the calendar
int calendarMonth = 0;      // months from the one of today
float calendarScroll = 0;
Glide calendarGlide;
bool overClock() { return timerView || forecastView || calendarView; }  // one of them is
struct {  // how quickly the pictures are drawn, for tests: the forecast's pages moving, and only its icons
  struct Times {
    uint32_t count = 0, us = 0, most = 0, late = 0;  // late: longer than a 60th of a second from one picture to the next
    void add(uint32_t took, uint32_t whole) { count++, us += took, most = max(most, took), late += whole > 16700; }
  } pages, icons, moving;  // moving: every other picture that follows another one closely, such as of a list that scrolls
  float slide = 0;
  uint32_t at = 0, last = 0;
} forecastTimes;
int settingsSelected = 0;  // the setting the knob has chosen
enum Flow { FLOW_NONE, FLOW_SCAN, FLOW_LIST, FLOW_PASSWORD, FLOW_WIFI, FLOW_SECURITY, FLOW_NAME, FLOW_BT, FLOW_PAIRCODE, FLOW_BATTERY,
            FLOW_PLACE, FLOW_PLACEFIND, FLOW_PLACEWAIT, FLOW_PLACES, FLOW_COMPUTER, FLOW_LINKS, FLOW_SPEAKER, FLOW_SPEAKERVOL };  // the menus opened from the settings page. PLACE: where the weather is for; typing a city or ZIP code, the search, what it found
Flow flow = FLOW_NONE;
Speaker speaker;
int listSelected = 0, chosen = 0;  // listSelected: Ui::LIST_BACK (-1) is the entry that goes back, before the first;  chosen: the network picked from the list, -1 for one typed in (hidden)
char hiddenName[33] = "";  // the name typed for a hidden network
float listScroll = 0;
Glide alarmGlide, listGlide, settingsGlide, memoGlide, liftGlide, volumeGlide;
float listLift = 0;      // a list on its way in
float volumeRing = -1;   // the volume ring on its way to the volume
char rollFrom[8] = "";   // the time before the last change
uint32_t rollAt = 0;     // when it changed, 0 = not changing
char typed[64] = "";
uint32_t placeAskedAt = 0;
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

// On battery it sleeps after this long without use; 0: never.
constexpr struct { int seconds; const char *text; } WAITS[] = {{30, "30 seconds"}, {60, "1 minute"}, {120, "2 minutes"}, {300, "5 minutes"}, {600, "10 minutes"}, {1800, "30 minutes"}, {0, "Never"}};
int sleepAfterS = 300;
int dimAfterS = 60;   // without a touch or a turn: what the computer sends does not count
uint32_t usedAt = 0;  // the last touch or turn
struct { int times = 0, failed = 0, looks = 0; const char *why = "not yet"; uint32_t ms = 0, stopMs = 0, wakeMs = 0; } nap;  // the last sleep, for tests
uint32_t wokeAt = 0;
// Now and then a sleeping knob turns its radios on for some seconds, with the screen still off: for the time, the weather, the usage, and
// the notifications that the computer kept for it.
constexpr uint32_t CHECK_EVERY_MS = 15 * 60000, CHECK_MOST_MS = 25000;
bool checking = false, checkBuzzed = false;
uint32_t sleepAskedAt = 0;  // the button for it was tapped
bool dark = false;          // only the screen is off: it was asked to sleep with a cable in, or while it does something
int backlight = -1;         // as it is now
uint32_t checkAt = 0, checkOnlineAt = 0, checkLinkAt = 0;
uint32_t napTestEnd = 0, checkEveryMs = CHECK_EVERY_MS;  // for tests: asleep until then, cable or not
struct { int times = 0; uint32_t ms = 0, onlineMs = 0; bool weather = false, computer = false; } lastCheck;
bool wakeTouch = false;  // the finger that woke it does nothing else

uint32_t frameMs = 0;  // how long the last picture took
// Pages sliding under the finger, or settling after it.
bool clockUnderReady = false;  // the clock is drawn in sideFrame[0] for when the forecast or timer is swiped off it
char clockUnderTime[8] = "";
uint32_t clockUnderMs = 0;
bool slideToPage = false;  // the sideways slide is a page change with the ring: the new page is in clockFrame, and is the page once it lands
int slidePage = 0;
bool sliding = false, slideHeld = false, slideSideways = false;  // sideways: the forecast or timer being swiped away off the clock
float slideX = 0, slideTarget = 0;  // offset of what is on screen, right or down
float slideSpeed = 0;  // pixels a second, once let go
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
Lan lan;  // a computer over Wi-Fi, while there is no cable
bool lanTest = false;
Power power;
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
JPEGDEC &jpeg = *new (ps_malloc(sizeof(JPEGDEC))) JPEGDEC;  // 18 KB, in the slower memory
// Which link to a computer goes first when there are more: a setting. The mouse and the keyboard only go over USB and Bluetooth.
const char *const LINK_IDS[] = {"", "usb", "wifi", "bluetooth"}, *const LINK_NAMES[] = {"", "USB", "Wi-Fi", "Bluetooth"};
LinkKind linkOrder[3] = {LINK_USB, LINK_BLUETOOTH, LINK_WIFI};
bool before(LinkKind a, LinkKind b) {
  for (LinkKind k : linkOrder)
    if (k == a || k == b) return k == a;
  return false;
}
const char *linkOrderText() {
  static char text[32];
  snprintf(text, sizeof text, "%s %s %s", LINK_IDS[linkOrder[0]], LINK_IDS[linkOrder[1]], LINK_IDS[linkOrder[2]]);
  return text;
}
bool setLinkOrder(const char *text) {  // "usb wifi bluetooth"; each once, or it is refused
  LinkKind order[3];
  char word[3][12];
  if (sscanf(text, "%11s %11s %11s", word[0], word[1], word[2]) != 3) return false;
  unsigned seen = 0;
  for (int i = 0; i < 3; i++)
    for (int k = LINK_USB; k <= LINK_BLUETOOTH; k++)
      if (!strcmp(word[i], LINK_IDS[k])) order[i] = (LinkKind)k, seen |= 1 << k;
  if (seen != 0b1110) return false;
  memcpy(linkOrder, order, sizeof linkOrder);
  return true;
}
void keepLinkOrder() { settings.putString("links", linkOrderText()); }
bool useBle() { return ble.connected() && !ble.phoneMode() && (!usbUp || before(LINK_BLUETOOTH, LINK_USB)); }
// The computer over Wi-Fi is the one shown and controlled. With a cable in, only if Wi-Fi goes before it: the cable may just be the power.
bool useLan() { return lan.linked() && (!usbUp || lanTest || before(LINK_WIFI, LINK_USB)); }
bool keysByBle() { return useBle() && !(useLan() && before(LINK_WIFI, LINK_BLUETOOTH)); }  // volume and media keys, which go over all three
bool canSend() { return useBle() ? true : hid.ready(); }
char usbHost[32] = "";  // the name of the computer on the cable, once its program has said it
LinkKind linkKind() {
  if (phoneUp && !usbUp) return LINK_BLUETOOTH;
  return !linkUp ? LINK_NONE : keysByBle() ? LINK_BLUETOOTH : useLan() ? LINK_WIFI : LINK_USB;
}
const char *linkName() {  // who is on the other end
  switch (linkKind()) {
    case LINK_NONE: return "Not connected";
    case LINK_BLUETOOTH: return appUp && phoneName[0] ? phoneName : ble.peer();
    case LINK_WIFI: return lan.peer();
    default: return usbHost[0] ? usbHost : "USB";
  }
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
  else if (hid.ready()) pcKeyboard.write(c);
}
// A line to whoever is on the other end: the USB serial port, and the phone app over Bluetooth.
void hostf(const char *format, ...) {
  char text[160];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  const bool forShown = !strncmp(text, "MEDIA", 5) || !strncmp(text, "SEEK", 4) || !strncmp(text, "RING", 4) || !strncmp(text, "STOP", 4) || !strncmp(text, "KEY", 3);
  if (!forShown || !useLan() || lanTest) Serial.println(text);  // not to a computer that only gives power
  if (Stream *line = ble.line()) line->println(text);
  if (lan.linked()) lan.send(text);
}
volatile uint32_t touchSignalUs = 0, touchSignals = 0;  // when the touch chip last had something to say, and how often it has

// Drawing (see canvas.h): a page is recorded, compared with what its buffer holds, and the changed areas are drawn by both cores.
Recorder recorder;
struct DrawState {  // in the big memory: the fast one is needed for Wi-Fi and Bluetooth
  Tiles onScreen;  // what the display shows
  struct { uint16_t *pixels; Tiles tiles; } holding[5];  // what each buffer holds
  Area areas[AREAS_MAX];
} *state = nullptr;
struct {
  int count = 0;
  std::atomic<int> next{0};
  uint16_t *into = nullptr;
  bool live = false;  // each area goes straight to the display, and not into the picture
  TaskHandle_t helper = nullptr;
  SemaphoreHandle_t done = nullptr;
} work;
uint32_t pictures = 0;
uint32_t slowUs = 0, slowAt = 0;  // the slowest, and when
uint32_t recordUs = 0, drawUs = 0, sendUs = 0, changedPixels = 0;  // the last picture

Tiles &tilesOf(uint16_t *pixels) {
  for (auto &h : state->holding)
    if (h.pixels == pixels) return h.tiles;
  return state->holding[0].tiles;  // not reached: every buffer is listed at the start
}

void sendArea(const Area &a) {
  screen.picture(work.into, a.x, a.y, a.w, a.h);
  changedPixels += a.w * a.h;
}

void drawAreas() {
  Ui ui(work.into);
  for (int i; (i = work.next++) < work.count;) {
    const Area &a = state->areas[i];
    const int b = screen.grab();
    uint16_t *fast = screen.of(b);
    ui.piece(fast, a), ui.play(recorder, a);
    if (work.live) Display::swap(fast, a.w * a.h), screen.show(b, a.x, a.y, a.w, a.h);
    else {
      for (int k = 0; k < a.h; k++) memcpy(work.into + (a.y + k) * SCREEN + a.x, fast + k * a.w, a.w * 2);
      screen.release(b);
    }
  }
}

// Draws what differs between the record and what held says, with both cores.
void drawChanges(Tiles &held) {
  work.count = changedAreas(recorder.tiles, held, state->areas, 8);
  work.next = 0;
  const bool both = work.count > 1 && work.helper;
  if (both) xTaskNotifyGive(work.helper);
  drawAreas();
  if (both) xSemaphoreTake(work.done, portMAX_DELAY);
  held = recorder.tiles;
}

// While a page moves it only goes to the display; its picture in the large, slow memory (frame) is then behind. This draws it there, from
// the last record, before anything needs it: another record, a fade, a slide.
bool frameBehind = false;
uint32_t drawnMs = 0;  // when the last picture was drawn
void catchUp() {
  if (!frameBehind) return;
  frameBehind = false;
  work.into = frame, work.live = false;
  drawChanges(tilesOf(frame));
}

// A picture of a fade: each core makes every other strip of it.
struct Blending {
  static constexpr int AHEAD = 2;
  uint16_t *strips[AHEAD] = {};  // the other core's, until they are sent
  const uint16_t *from = nullptr, *to = nullptr;
  uint32_t k = 0;
  bool on = false;
  std::atomic<int> made{0}, sent{0};
} blending;
constexpr int STRIP = SCREEN * 4, STRIPS = SCREEN / 4;
void blendHelp() {
  for (int i = 0; i < STRIPS / 2; i++) {
    while (i - blending.sent.load() >= blending.AHEAD) delayMicroseconds(5);
    const int at = (2 * i + 1) * STRIP;
    Display::blend(blending.strips[i % blending.AHEAD], blending.from + at, blending.to + at, STRIP, blending.k);
    blending.made = i + 1;
  }
}
void blendShow(const uint16_t *from, const uint16_t *to, uint32_t k) {
  const bool both = work.helper && blending.strips[0] && blending.strips[1];
  blending.from = from, blending.to = to, blending.k = k, blending.made = 0, blending.sent = 0;
  if (both) blending.on = true, xTaskNotifyGive(work.helper);
  screen.area(0, 0, SCREEN, SCREEN);
  for (int i = 0; i < STRIPS; i++) {
    uint16_t *out = screen.buffer();
    if (both && i & 1) {
      while (blending.made.load() <= i / 2) delayMicroseconds(5);
      memcpy(out, blending.strips[i / 2 % blending.AHEAD], STRIP * 2);
      blending.sent = i / 2 + 1;
    } else Display::blend(out, from + i * STRIP, to + i * STRIP, STRIP, k);
    screen.send(STRIP);
  }
  if (both) xSemaphoreTake(work.done, portMAX_DELAY);
  screen.wait();
}

void drawHelper(void *) {  // the other core's share
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    if (blending.on) blending.on = false, blendHelp();
    else drawAreas();
    xSemaphoreGive(work.done);
  }
}

// Draw into ui; the picture is in the buffer once this goes out of scope.
int pressX = -1, pressY = -1;  // where a finger is, before it drags anything
bool pressHeld = false;
float pressNow = 0;  // 0 to 1
struct Drawing {
  uint16_t *into;
  uint32_t startUs = micros();
  const bool kept = into == frame || (catchUp(), true);  // before the record is used for another picture
  Ui ui{recorder};
  explicit Drawing(uint16_t *buffer) : into(buffer) {
    const bool shown = into == frame;  // the others are drawn ahead: as they are when all is still
    if (shown) ui.pressX = pressX, ui.pressY = pressY, ui.press = pressNow;
    switches.now = millis(), switches.still = !shown;
  }
  ~Drawing() {
    const uint32_t t0 = micros();
    Tiles &held = tilesOf(into);
    const bool shown = into == frame && (frameBehind || !memcmp(&held, &state->onScreen, sizeof held));  // the display has the last picture
    work.into = into, work.live = shown && !recorder.borrowed && !recorder.full;
    drawChanges(work.live ? state->onScreen : held);
    if (into == frame) frameBehind = work.live, drawnMs = millis();
    if (recorder.full) held.forget(), Serial.println("DRAW: the page has more shapes than there is room for");
    changedPixels = 0;
    for (int i = 0; work.live && i < work.count; i++) changedPixels += state->areas[i].w * state->areas[i].h;
    pictures++;
    recordUs = t0 - startUs;
    if (recordUs > slowUs) slowUs = recordUs, slowAt = millis();
    drawUs = micros() - t0;
  }
};

// Sends what differs from what the display shows (nothing, if it went out as it was drawn).
void present() {
  const uint32_t t0 = micros();
  if (frameBehind && !memcmp(&recorder.tiles, &state->onScreen, sizeof(Tiles))) return screen.wait(), (void)(sendUs = micros() - t0);  // it went there as it was drawn
  catchUp();
  const Tiles &now = tilesOf(frame);
  const int n = changedAreas(now, state->onScreen, state->areas);
  work.into = frame;
  for (int i = 0; i < n; i++) {
    Area a = state->areas[i];
    while (i + 1 < n && state->areas[i + 1].x == a.x && state->areas[i + 1].w == a.w && state->areas[i + 1].y == a.y + a.h) a.h += state->areas[++i].h;  // whole blocks in one go
    sendArea(a);
  }
  screen.wait();
  state->onScreen = now;
  sendUs = micros() - t0;
}

bool claudeThere();
int viewShown = 0;      // see viewNow()
uint32_t fadeOther = 0, fadeDraws = 0;
uint32_t fadeUs = 0, fadePictures = 0;  // of the last fade: the slowest picture, and how many
bool frameOld = false;  // a slide went over the screen without frame: that still has what was there before
bool pageShown(int p) { return p == PAGE_CAMERA ? phoneUp : p == PAGE_MEDIA ? linkUp || appUp : p == PAGE_STATS ? linkUp : p == PAGE_SCROLL ? useBle() || (usbUp && (!useLan() || !strcmp(usbHost, lan.peer()))) : p == PAGE_CLAUDE ? claudeThere() : true; }
uint8_t pageOrder[PAGE_COUNT];  // the menu's order, which holding and dragging changes; kept
void loadPageOrder() {
  uint8_t kept[PAGE_COUNT];
  const size_t had = min(settings.getBytesLength("pageOrder"), sizeof kept);
  if (had) settings.getBytes("pageOrder", kept, had);
  int n = 0;
  auto add = [&](int p) {
    if (p < PAGE_COUNT && !memchr(pageOrder, p, n)) pageOrder[n++] = p;
  };
  for (size_t i = 0; i < had; i++) add(kept[i]);
  for (int p = 0; p < PAGE_COUNT; p++) add(p);  // the ones a newer version brought
}
int shownPages(int *list) {
  int n = 0;
  for (const uint8_t p : pageOrder)
    if (pageShown(p)) list[n++] = p;
  return n;
}
// A shortcut held on the menu and dragged onto another: they change places. The others glide to where they would be.
Ui::RadialDrag dial;  // dial.page -1: none
bool dialHeld = false;  // the finger is still down
int dialX = 0, dialY = 0;
void dialTake(int p, int slot, int x, int y) {
  int list[PAGE_COUNT];
  const int n = shownPages(list);
  for (int i = 0; i < n; i++) Ui::radialPlace(i, n, dial.x[list[i]], dial.y[list[i]]);
  dial.page = p, dial.over = slot, dial.grown = 0;
  dialHeld = true;
  dialX = x, dialY = y;
}
const char *sessionsFoot();
void dialDrop();
void dialSwap(uint8_t *order, int a, int b) {
  uint8_t *pa = (uint8_t *)memchr(order, a, PAGE_COUNT), *pb = (uint8_t *)memchr(order, b, PAGE_COUNT);
  if (pa && pb) *pa = b, *pb = a;
}
int brightness = 80;       // percent
int fullLight() { return max(brightness * LIGHT_MOST / 100, 64); }  // as bright as it is set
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
Note *const notes = new (ps_malloc(sizeof(Note) * NOTES_KEPT)) Note[NOTES_KEPT];  // newest first; 32 KB, in the slower memory
int noteCount = 0, unread = 0;  // unread: of those, the ones not seen
int noteTop = 0;  // in the panel: the row at the top
float noteScroll = 0;
Glide noteGlide;
int noteSwiped = -1;  // the row that is moved aside, off its delete button
bool noteOpen = false;  // one is open to be read: a copy, as the list moves when another arrives
Note &openNote = *new (ps_malloc(sizeof(Note))) Note;
Ui::Line noteLines[Ui::NOTE_LINES];
int noteLineCount = 0, noteLineTop = 0;
float noteLineScroll = 0;
Glide noteLineGlide;
bool showNote = false;  // a new notification is shown over the page
uint32_t noteShownAt = 0;
int noteAway = -1;  // the one that is being swiped off the page it came over
bool notePopup() { return showNote || noteAway >= 0; }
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
bool notifyWanted = true;  // show the computer's notifications: kept here, the computer leaves them out
bool hostWeather = false;  // the computer sends weather
int scanFor = 0;  // a computer or phone asked which networks are near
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
  if (panel || timerView || !volumeControl) return;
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
bool covered();
void panelTap(int x, int y);
void slideBeginSideways();
void noteAwayBegin();
bool alarmTap(int x, int y);
extern bool clockUnderReady;
struct { uint32_t startedMs = 0, shownMs = 0, doneMs = 0, pictures = 0, slowest = 0; } boot;
bool alarmListShown() { return page == PAGE_HOME && timerView && alarmTab && !alarmEditing; }
void alarmsChanged(int row = -1) {  // saved, and the list stands on that one
  if (alarms.count) settings.putBytes("alarms", &alarms.at, sizeof(Alarm) * alarms.count);
  else settings.remove("alarms");  // nothing is written for a length of 0, which would leave the last one there
  if (row >= 0) alarmSelected = row, alarmScroll = row, alarmGlide = Glide();
  alarmSelected = constrain(alarmSelected, 0, alarms.count);
  clockUnderReady = tabReady = false;
  dirty = true;
}
void alarmsLoad() {
  const size_t had = settings.isKey("alarms") ? settings.getBytesLength("alarms") : 0;
  if (had && had % sizeof(Alarm) == 0 && had <= sizeof alarms.at && settings.getBytes("alarms", &alarms.at, had) == had) alarms.count = had / sizeof(Alarm);
}
void alarmOpen(int row) {  // to set it; the last row is a new one
  if (row >= alarms.count && alarms.count >= Alarms::MOST) return;
  alarmDraft = row < alarms.count ? alarms.at[row] : Alarm();
  alarmField = 0;
  alarmEditing = true;
}
void alarmTurn(int steps) {
  static uint32_t turnedAt = 0;
  if (alarmField == 0) alarmDraft.hour = ((alarmDraft.hour + steps) % 24 + 24) % 24;
  else {
    int m = alarmDraft.minute;
    if (millis() - turnedAt < 60) m = steps > 0 ? (m / 5 + 1) * 5 : (m + 4) / 5 * 5 - 5;  // turned quickly: five at a time
    else m += steps;
    alarmDraft.minute = (m % 60 + 60) % 60;
  }
  turnedAt = millis();
}
void startRinging(const char *label) {
  strlcpy(ringLabel, label, sizeof ringLabel);
  ringing = dirty = true;
  ringStart = lastActivity = millis();
  ringBuzz = 0;
  speaker.alarm(true);
  if (haveData) hostf("ALARM %s", label), hostf("RING");
}

void stopRinging() {
  ringing = false;
  speaker.alarm(false);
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
Storage storage;  // while the computer has the card, sdReady is false

// The weather pictures, from /weather/<line|fill>-<name>.wxi into PSRAM (tools/make_weather.py makes them, tools/sd_put.py copies them).
void loadWeather() {
  static const char *const names[10] = {"clear-day", "clear-night", "partly-cloudy-day", "partly-cloudy-night", "cloudy",
                                        "fog", "rain", "sleet", "snow", "thunderstorms"};
  if (!sdReady) {
    weatherWhy = "no card";
    return;
  }
  weatherWhy = "ok";
  for (int style = 1; style < 2; style++) {  // 0 is the outlines, which no page uses now
    for (int i = 0; i < 10; i++) {
      if ((style ? kWeatherFlat : kWeatherLine)[i].color) continue;  // it is here already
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
constexpr int MEMO_RATE = 16000, MEMO_GAIN = 10, MEMO_MAX_S = 20 * 60;
enum MemoState { MEMO_READY, MEMO_RECORDING, MEMO_SAVED, MEMO_PROBLEM };
volatile MemoState memoState = MEMO_READY;
volatile bool memoStop = false, memoBusy = false;  // memoBusy: the recording task is running
volatile float memoLevel = 0;  // the average of the sound, 1 at 0 VU
float vuAt = 0;  // where its needle stands
constexpr float VU_REFERENCE = 1000;  // what counts as 0 VU: a voice with the knob at chest height swings up to about it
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

// Runs while the finger is down: the microphone to the file. Its own task so the screen never makes it miss sound.
// Reads the microphone, louder, and measures it for the screen. Returns the bytes read.
size_t micRead(int16_t *buf, size_t size) {
  const size_t got = pdm.readBytes((char *)buf, size) & ~1u;
  if (!got) return 0;
  // The microphone's signal sits well off zero: follow that slowly and take it away, or it would use up the room for loud sounds.
  static float rest = 0;
  if (!memoSamples) {
    long sum = 0;
    for (size_t i = 0; i < got / 2; i++) sum += buf[i];
    rest = (float)sum / (got / 2);
  }
  int64_t sum = 0;
  for (size_t i = 0; i < got / 2; i++) {
    rest += (buf[i] - rest) * 0.004f;  // about 10 Hz
    const int v = constrain((int)((buf[i] - rest) * MEMO_GAIN), -32768, 32767);
    buf[i] = v;
    sum += abs(v);
  }
  memoLevel = sum / (float)(got / 2) / VU_REFERENCE;
  return got;
}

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
      const size_t got = micRead(buf, sizeof buf);
      if (!got) continue;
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
  memoBusy = false;
  vTaskDelete(nullptr);
}

// Claude: what the finger's button hears goes to the computer as it is spoken, through a store that the loop empties.
Claude *claude = nullptr;
Remote remote;
bool awayTest = false;
enum ClaudeVia { VIA_NONE, VIA_USB, VIA_LAN, VIA_TAILSCALE } claudeVia = VIA_NONE;  // USB when it is there
uint8_t *talkStore = nullptr;
constexpr size_t TALK_ROOM = 256 * 1024;  // 8 seconds the computer may lag behind
std::atomic<size_t> talkIn{0}, talkOut{0};
volatile bool talking = false, talkEnded = false, talkFailed = false;
bool talkOpen = false;  // KA was sent
uint32_t talkSince = 0;
int readTop = 0, askTop = 0;      // the line at the top of the answer, and of a request
float readScroll = 0, askScroll = 0;
Glide readGlide, askGlide;
bool askShown = false, askEnd = false;  // a request is over everything; all of it has been on the screen
uint32_t askSince = 0;

void talkTask(void *) {
  pdm.setPinsPdmRx(45, 46);
  if (!pdm.begin(I2S_MODE_PDM_RX, MEMO_RATE, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO)) {
    talkFailed = true;
  } else {
    static int16_t buf[512];
    while (!memoStop && memoSamples < (uint32_t)MEMO_RATE * 115) {
      const size_t got = micRead(buf, sizeof buf);
      if (talkIn - talkOut + got > TALK_ROOM) break;  // the computer stopped listening
      for (size_t i = 0; i < got; i++) talkStore[(talkIn + i) % TALK_ROOM] = ((uint8_t *)buf)[i];
      talkIn += got;
      memoSamples = memoSamples + got / 2;
    }
    pdm.end();
  }
  memoLevel = 0;
  talkEnded = true;
  memoBusy = false;
  vTaskDeleteWithCaps(nullptr);
}

extern volatile bool readStop;
void talkStart() {
  readStop = true;  // an answer being read is cut short
  if (memoBusy || talking || !claude->online) return;
  if (speaker.aloud) speaker.prepare();  // the answer will want it
  memoStop = talkEnded = talkFailed = false;
  memoLevel = 0;
  memoSamples = 0;
  talkIn = talkOut = 0;
  talkSince = millis();
  memoBusy = talking = true;
  if (xTaskCreatePinnedToCoreWithCaps(talkTask, "talk", 6144, nullptr, 3, nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) talkFailed = talkEnded = true, memoBusy = false;
}

void claudeSend(const char *line) {
  if (claudeVia == VIA_TAILSCALE) remote.send(line);
  else if (claudeVia == VIA_LAN) lan.send(line);
  else Serial.println(line);
}
// Whether another long line may go out over USB in this turn of the loop. The buffer is only 64 bytes, so a line never fits in it: a write
// waits while the computer reads, about a millisecond for 500 bytes. A full buffer means that nobody is reading.
bool usbTakes(uint32_t since);
bool claudeTakes(uint32_t since) { return claudeVia == VIA_TAILSCALE ? remote.room() > 600 : claudeVia == VIA_LAN ? lan.room() > 600 : usbTakes(since); }
bool usbTakes(uint32_t since) { return Serial.availableForWrite() > 0 && millis() - since < 8; }

int encode64(const uint8_t *raw, size_t got, char *to) {
  static const char *const digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  int n = 0;
  for (size_t i = 0; i < got; i += 3) {
    const uint32_t v = raw[i] << 16 | (i + 1 < got ? raw[i + 1] << 8 : 0) | (i + 2 < got ? raw[i + 2] : 0);
    to[n++] = digits[v >> 18 & 63], to[n++] = digits[v >> 12 & 63];
    to[n++] = i + 1 < got ? digits[v >> 6 & 63] : '=', to[n++] = i + 2 < got ? digits[v & 63] : '=';
  }
  to[n] = 0;
  return n;
}

// What the Claude page shows: the button and the answers; the sessions; one of them; the limits.
enum ClaudeView { CV_TALK, CV_LIST, CV_SESSION, CV_ABOUT, CV_USAGE } claudeView = CV_TALK;  // CV_SESSION: what was said in it; CV_ABOUT: its cost and so on
bool sessionView() { return claudeView == CV_SESSION || claudeView == CV_ABOUT; }
int histTop = 0;
float histScroll = 0;
Glide histGlide;
uint32_t histNoteAt = 0;
char sessionOpen[9] = "";
int sessSelected = 0;
float sessScroll = 0;
Glide sessGlide;
uint32_t stopAskedAt = 0;  // the stop button of a session wants a second tap
bool usageRow() { return !strcmp(claude->agent, "claude") && (usageKnown.five >= 0 || usageKnown.seven >= 0); }  // the list starts with the limits, if they are known
int sessRows() { return claude->sessionCount + usageRow(); }

void talkPump() {
  if (!talking) return;
  if (!talkOpen) {
    char start[16];
    snprintf(start, sizeof start, sessionView() ? "KI %s" : "KA", sessionOpen);
    claudeSend(start);
    talkOpen = true;
  }
  char line[3 + 512 + 1] = "KD ";
  uint8_t raw[384];
  const uint32_t since = millis();
  while (claudeTakes(since)) {
    const size_t waiting = talkIn - talkOut;
    if (!waiting || (waiting < sizeof raw && !talkEnded)) break;
    const size_t got = min(waiting, sizeof raw);
    for (size_t i = 0; i < got; i++) raw[i] = talkStore[(talkOut + i) % TALK_ROOM];
    talkOut += got;
    encode64(raw, got, line + 3);
    claudeSend(line);
  }
  if (talkEnded && talkIn == talkOut) {
    claudeSend(memoSamples < MEMO_RATE / 2 || talkFailed ? "KX" : "KE");  // under half a second: a stray touch
    if (memoSamples >= MEMO_RATE / 2 && !talkFailed) claudeView = sessionView() ? CV_SESSION : CV_TALK;  // where the answer comes
    talking = talkOpen = false;
    dirty = true;
  }
}

// A line from the computer's Claude.
void notesChanged() {
  unread = 0;
  for (int i = 0; i < noteCount; i++) unread += !notes[i].seen;
  noteTop = constrain(noteTop, 0, Ui::scrollRange(noteCount + 1, 2));
  clockUnderReady = false;  // it may show the list
  dirty = true;
}
void noteRoom() {  // for a new one, in notes[0]
  memmove(notes + 1, notes, sizeof(Note) * (NOTES_KEPT - 1));
  noteCount = min(noteCount + 1, NOTES_KEPT);
  notes[0].seen = false;
  if (noteSwiped >= 0) noteSwiped++;
  if (noteAway >= 0) noteAway++;
  if (noteTop) noteTop++, noteScroll++;  // the list that is looked at stays where it is
}
void noteDelete(int i) {
  if (i < 0 || i >= noteCount) return;
  memmove(notes + i, notes + i + 1, sizeof(Note) * (--noteCount - i));
  noteSwiped = -1;
  notesChanged();
}
void noteRead(int i) {  // opens it
  notes[i].seen = true;
  openNote = notes[i];
  noteLineCount = Ui::wrap(kSmall, openNote.title, Ui::NOTE_WIDTH, noteLines, Ui::NOTE_LINES, 1);
  noteLineCount += Ui::wrap(kSmall, openNote.body, Ui::NOTE_WIDTH, noteLines + noteLineCount, Ui::NOTE_LINES - noteLineCount, 0);
  noteLineTop = 0, noteLineScroll = 0, noteLineGlide = Glide();
  noteOpen = true;
  notesChanged();
}
void noteCame() {
  notesChanged();
  dirty = true;
  if (quiet) return;
  static uint32_t cameAt = 0;
  const bool burst = cameAt && millis() - cameAt < 1500;  // several at once: one vibration
  cameAt = millis() | 1;
  if (checking) {  // the screen stays off
    if (!checkBuzzed) checkBuzzed = true, haptic(EFFECT_NOTE);
    return;
  }
  lastActivity = noteShownAt = millis();
  showNote = true;
  if (!burst) haptic(EFFECT_NOTE);
}

bool agentChosen = false;  // an assistant was chosen on the computer: kept, for the Tailscale login while away
// An answer read aloud: the computer makes the sound and sends it as it is asked for, and a task hands it to the speaker.
constexpr size_t READ_BLOCK = 720, READ_ROOM = 1456 * READ_BLOCK;  // a line's worth, by a number of its own; a line that is lost is a moment of silence
uint32_t READ_ASK() { return (claudeVia == VIA_USB ? 3 : 24) * READ_BLOCK; }  // half of what may be on its way. Over the air nothing is lost, and the sooner it is all here the less the Wi-Fi disturbs the Bluetooth. By USB more than the USB buffer (8 KB of text) holds would be lost while the screen is drawn
unsigned readLost = 0;
const char *volatile readHow = "";  // how it went: played, stopped (here), failed (no speaker, or the sound stayed away)
uint8_t *readStore = nullptr;
volatile uint32_t readIn = 0, readOut = 0;
uint32_t readAsked = 0;
volatile int readRate = 0;
volatile bool reading = false, readEnded = false, readStop = false;
extern volatile bool playBusy;  // a memo is being played
void readTask(void *) {
  static uint8_t *block = (uint8_t *)malloc(1024);
  bool good = block;
  uint32_t began = 0, moved = millis(), was = 0;
  // A second in hand before it starts, if it comes clearly faster than it is spoken; on a weak Wi-Fi all of it, or as much as there is room for
  auto enough = [&] {
    if (readIn != was) was = readIn, moved = millis();
    if (readEnded) return true;
    if (!readRate) return false;
    if (!began) began = millis() | 1;
    const uint32_t second = readRate * 2, waiting = readIn - readOut;
    if (waiting < second) return false;
    return waiting + 2 * READ_ASK() > READ_ROOM || (uint64_t)readIn * 1000 > (uint64_t)second * 2 * (millis() - began);
  };
  auto gather = [&] {
    while (good && !enough() && !readStop) {
      delay(10);
      if (millis() - moved > 15000) good = false;
    }
  };
  gather();
  if (good && !readStop) good = speaker.open(readRate, 1, readStop, true);
  if (good && !readStop) {
    while (good && !readStop) {
      const uint32_t waiting = readIn - readOut;
      if (!waiting && readEnded) break;
      const size_t n = min<uint32_t>(waiting, 1024) & ~1u;
      if (!n) {
        if (readEnded) break;
        gather();  // it ran dry: one pause instead of many
        continue;
      }
      for (size_t i = 0; i < n; i++) block[i] = readStore[(readOut + i) % READ_ROOM];
      good = speaker.write(block, n, readStop);
      readOut = readOut + n;
    }
    speaker.close(readStop || !good);
  }
  readHow = readStop ? "stopped" : good ? "played" : "failed";
  readStop = true;
  reading = false;
  vTaskDeleteWithCaps(nullptr);
}
void readAloud() {
  if (reading || !speaker.ready() || !speaker.aloud || memoBusy || playBusy || ringing) return;
  if (!readStore) readStore = (uint8_t *)ps_malloc(READ_ROOM);
  if (!readStore) return;
  speaker.report[0] = 0, readLost = 0, readIn = readOut = readAsked = readRate = 0, readEnded = readStop = false;
  reading = true;
  if (xTaskCreatePinnedToCoreWithCaps(readTask, "read", 6144, nullptr, 3, nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    reading = false;
    return;
  }
  claudeSend(claudeVia == VIA_USB ? "KP" : "KP small");  // small: packed, for a weak Wi-Fi
}
void readTick() {
  static bool told = true;
  if (reading) told = false;
  if (!reading) {
    if (!told) {
      char line[140];
      snprintf(line, sizeof line, "KP 0 %s, %u lost%s, wifi %d dBm", readHow, readLost, speaker.report, net.state() == NET_ONLINE ? WiFi.RSSI() : 0);
      told = true, claudeSend(line);
    }
    return;
  }
  if (memoBusy || playBusy || ringing || !speaker.aloud || !claude->online) readStop = true;
  static uint32_t movedAt = 0, was = 0;
  if (readIn != was || !readRate) was = readIn, movedAt = millis();
  if (millis() - movedAt > 700 && readAsked != readIn) readAsked = readIn, movedAt = millis();  // what was asked for was lost
  if (readRate && !readEnded && !readStop && readAsked - readOut + READ_ASK() <= READ_ROOM && readAsked - readIn + READ_ASK() <= 2 * READ_ASK()) {
    char line[16];
    snprintf(line, sizeof line, "KP %u", (unsigned)READ_ASK());
    claudeSend(line);
    readAsked += READ_ASK();
  }
}
void readLine(const char *line) {  // KP <rate>, KP end <blocks>, KP 0 (it can't), KW <number> <sound>
  if (!strcmp(line, "KP go")) return readAloud();  // something else to be said
  if (!reading) return;
  if (line[1] == 'P') {
    if (!strncmp(line + 3, "end", 3)) readEnded = true;
    else if (atoi(line + 3) >= 8000) readRate = atoi(line + 3);
    else readStop = true;
    return;
  }
  const char *p = strchr(line + 3, ' ');
  if (!p || line[3] < '0' || line[3] > '9') return;
  const uint32_t from = strtoul(line + 3, nullptr, 10) * READ_BLOCK;
  if (from < readIn || from - readOut + READ_BLOCK > READ_ROOM) return;
  static uint8_t raw[READ_BLOCK];
  static int16_t samples[READ_BLOCK / 2];
  const bool small = *++p == '*';
  if (small) p++;
  const bool whole = strlen(p) % 4 == 0;
  uint32_t bits = 0, n = 0;
  int have = 0;
  for (; *p && *p != '=' && n < READ_BLOCK; p++) {
    const int v = *p >= 'A' && *p <= 'Z' ? *p - 'A' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 26 : *p >= '0' && *p <= '9' ? *p - '0' + 52 : *p == '+' ? 62 : *p == '/' ? 63 : -1;
    if (v < 0) break;
    bits = bits << 6 | v, have += 6;
    if (have >= 8) have -= 8, raw[n++] = bits >> have;
  }
  const uint8_t *sound = raw;
  if (small && whole) n = 2 * adpcmUnpack(raw, n, samples, READ_BLOCK / 2), sound = (const uint8_t *)samples;
  if (!whole || !n || (n & 1)) n = 0, readLost++;  // damaged: silence, so that the next one begins where it should
  if (from > readIn) readLost += (from - readIn) / READ_BLOCK;
  for (uint32_t at = readIn; at < from; at++) readStore[at % READ_ROOM] = 0;
  for (uint32_t i = 0; i < READ_BLOCK; i++) readStore[(from + i) % READ_ROOM] = i < n ? sound[i] : 0;  // the last one may be short
  readIn = from + READ_BLOCK;
}

void claudeLine(char *line) {
  if (Claude::isSound(line)) return readLine(line);
  const bool busy = claude->state == Claude::THINKING || claude->state == Claude::WORKING;
  if (line[1] == 'Z' && agentChosen) settings.putBool("agent", agentChosen = false);
  const Claude::News news = claude->line(line);
  if (news == Claude::STATE && busy && claude->state == Claude::IDLE && claude->answer[0] && !claude->note[0]) usedAt = millis(), readAloud();  // asked for here: time to read it
  if (news == Claude::TEXT_NEW) readTop = 0, readScroll = 0, readGlide = Glide();
  if (news == Claude::TEXT_MORE) {
    lastActivity = millis();
    if (page != PAGE_CLAUDE) haptic(EFFECT_NOTE);  // an answer while the knob is elsewhere
  }
  if (news == Claude::LIST)
    if (const char *name = claude->finished(millis()); name && page != PAGE_CLAUDE) {
      noteRoom();
      notes[0].hasIcon = false;
      strlcpy(notes[0].app, claude->name, sizeof notes[0].app);
      strlcpy(notes[0].title, name, sizeof notes[0].title);
      snprintf(notes[0].body, sizeof notes[0].body, "Finished after %u min", (unsigned)claude->finishedMinutes);
      noteCame();
    }
  if (news == Claude::NOTE) histNoteAt = millis(), lastActivity = millis();
  if (news == Claude::HISTORY) {
    static char was[9] = "";
    static int lines = 0;
    const int last = Ui::scrollRange(claude->history.lineCount, Ui::READ_LINES);
    if (strcmp(was, claude->history.key) || !lines) strlcpy(was, claude->history.key, sizeof was), histTop = last, histScroll = last, histGlide = Glide();
    else if (histTop >= Ui::scrollRange(lines, Ui::READ_LINES)) histTop = last;  // at the end: it goes along
    histTop = min(histTop, last);
    lines = claude->history.lineCount;
  }
  if (news == Claude::LIST) sessSelected = constrain(sessSelected, 0, max(sessRows() - 1, 0));
  if (news == Claude::AGENT) {
    if (!agentChosen) settings.putBool("agent", agentChosen = true);
    strlcpy(Ui::agentName, claude->name, sizeof Ui::agentName);
    Ui::agentColor = rgb(claude->color >> 16 & 255, claude->color >> 8 & 255, claude->color & 255);
    Ui::agentPrompt = strcmp(claude->agent, "claude");
  }
  if (news != Claude::NOTHING) dirty = true;
}

// Whether a request for permission is over the page. It comes up when no finger is down, so a tap meant for something else can't answer it.
void askTick() {
  static char showing[9] = "";
  Asking *a = claude->first();
  if (askShown && (!a || strcmp(a->id, showing))) askShown = false, showing[0] = 0, dirty = true;
  if (a && !askShown && !fingerDown && !memoBusy && !ringing) {
    strlcpy(showing, a->id, sizeof showing);
    askShown = dirty = true;
    askTop = 0, askScroll = 0, askGlide = Glide();
    askEnd = false;
    askSince = lastActivity = millis();
    haptic(EFFECT_ALARM);
  }
  if (askShown && !askEnd && askScroll > Ui::scrollRange(a->lineCount, Ui::ASK_LINES) - 0.2f) askEnd = dirty = true;
}

// Asks for the history of the session that is open, and for no more of it once it is left.
void historyTick() {
  static char told[9] = "";
  const char *want = claude->online && page == PAGE_CLAUDE && sessionView() ? sessionOpen : "";
  if (!claude->online) told[0] = 0;
  else if (strcmp(told, want) && !talking) {
    char line[16];
    snprintf(line, sizeof line, want[0] ? "KR %s" : "KR", want);
    strlcpy(told, want, sizeof told);
    if (want[0]) claude->history.open(want), histTop = 0, histScroll = 0, histGlide = Glide(), dirty = true;
    claudeSend(line);
  }
  if (claude->history.note[0] && millis() - histNoteAt > 6000) claude->history.note[0] = 0, dirty = true;
}

bool claudeThere() { return claude && (claude->online || (agentChosen && remote.state == Remote::LOGIN)); }

void claudeGone() {
  if (talking) memoStop = true, talkOut = talkIn.load(), talking = talkOpen = false;
  claude->offline();
  claudeVia = VIA_NONE;
  dirty = true;
}

// Reaches the computer over Tailscale while USB does not.
void remoteTick() {
  static uint32_t usbAt = 0;
  if ((claudeVia == VIA_USB && !usbUp) || (claudeVia == VIA_LAN && !lan.linked())) claudeGone();
  if (claudeVia == VIA_USB && useLan()) claudeGone();  // the other computer's goes on
  if (claudeVia == VIA_USB || claudeVia == VIA_LAN || (usbUp && !awayTest)) usbAt = millis();
  remote.want(claudeVia != VIA_USB && claudeVia != VIA_LAN && millis() - usbAt > 8000 && net.state() == NET_ONLINE);
  if (claudeVia == VIA_TAILSCALE && remote.state != Remote::LINKED) claudeGone();
  static bool loginShown = false;
  if (remote.state == Remote::LOGIN && !loginShown) {
    char a[] = "KU To reach your computer from here, let the knob into your Tailscale network. Open this address:", c[] = "KE 1";
    char b[MICROLINK_AUTH_URL_MAX + 8];
    snprintf(b, sizeof b, "KT 0\t%s", remote.login);
    claude->line(a), claude->line(b), claude->line(c);
    loginShown = dirty = true;
  } else if (remote.state != Remote::LOGIN && loginShown) {
    loginShown = false;
    claude->clearText();
  }
  static char *line = (char *)ps_malloc(1500);
  static size_t len = 0;
  char got[256];
  for (size_t n; (n = remote.read(got, sizeof got)) > 0;)
    for (size_t i = 0; i < n; i++) {
      if (got[i] != '\n') {
        if (len < 1499) line[len++] = got[i];
        continue;
      }
      line[len] = 0;
      len = 0;
      if (line[0] != 'K' || claudeVia == VIA_USB || claudeVia == VIA_LAN) continue;
      claudeVia = VIA_TAILSCALE;
      claudeLine(line);
    }
}

bool covered() { return ringing || askShown; }

void askAnswer(bool allow) {
  Asking *a = claude->first();
  if (!askShown || !a || (allow && (!a->whole || !askEnd))) return;
  char line[16];
  snprintf(line, sizeof line, "KY %s %d", a->id, allow);
  claudeSend(line);
  char id[9];
  strlcpy(id, a->id, sizeof id);
  claude->forget(id);
  askShown = false;
  dirty = true;
}

void memoStart() {
  if (!sdReady) {
    memoFail(storage.lent() ? "The PC has the card" : "No card in the slot");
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

bool fromLan = false;  // the line being handled came over Wi-Fi
bool memoByLan = false;  // so did the last question about memos: that is where the answers go
void memoSay(const char *format, ...) {
  char text[120];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  if (memoByLan) lan.send(text);
  else Serial.println(text);
}

void memoCommand(char kind, const char *name) {
  memoByLan = fromLan;
  if (kind == 'L') {
    File dir = sdReady ? SD_MMC.open("/memos") : File();
    if (dir && dir.isDirectory())
      for (File f = dir.openNextFile(); f; f = dir.openNextFile())
        if (!f.isDirectory()) memoSay("ML: %s %u", f.name(), (unsigned)f.size());
    memoSay("ML: end");
  } else if (kind == 'G') {
    char path[64];
    snprintf(path, sizeof path, "/memos/%s", name);
    if (memoSending) memoSending.close();
    memoSending = memoNameOk(name) && sdReady && !memoBusy ? SD_MMC.open(path) : File();
    if (!memoSending) memoSay("MG: no %s", name);
    else memoSay("MG: %s %u", name, (unsigned)memoSending.size());
  } else if (kind == 'X') {
    char path[64];
    snprintf(path, sizeof path, "/memos/%s", name);
    const bool ok = memoNameOk(name) && sdReady && !memoBusy && SD_MMC.remove(path);
    memoSay("MX: %s %s", ok ? "ok" : "no", name);
    if (ok) memoCountFiles();
  }
}

// Sends the next piece of a memo being fetched, if the port has room. Called from the loop, so the screen carries on.
void memoPump() {
  if (!memoSending) return;
  if (memoByLan && !lan.linked()) return memoSending.close();
  static const char *const digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  uint8_t raw[384];
  char line[3 + 512 + 2];
  const uint32_t since = millis();
  while (memoByLan ? lan.room() > 600 : usbTakes(since)) {
    const size_t got = memoSending.read(raw, sizeof raw);
    if (!got) {
      memoSending.close();
      memoSay("MG: end");
      return;
    }
    int n = 0;
    line[n++] = 'M', line[n++] = 'D', line[n++] = ' ';
    for (size_t i = 0; i < got; i += 3) {
      const uint32_t v = raw[i] << 16 | (i + 1 < got ? raw[i + 1] << 8 : 0) | (i + 2 < got ? raw[i + 2] : 0);
      line[n++] = digits[v >> 18 & 63], line[n++] = digits[v >> 12 & 63];
      line[n++] = i + 1 < got ? digits[v >> 6 & 63] : '=', line[n++] = i + 2 < got ? digits[v & 63] : '=';
    }
    line[n] = 0;
    if (memoByLan) lan.send(line);
    else line[n++] = '\n', Serial.write((const uint8_t *)line, n);
  }
}

// Listening: the memos on the card as a list, and playing one through the headphone output. The output is a DAC (PCM5100A) on I2S (bit
// clock 39, word select 40, data 41) behind a switch (GPIO0, high for this chip) that picks which of the board's two chips feeds it. GPIO0 is also the BOOT button, so it is only ever
// pulled up, never driven.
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
bool listFlow() { return flow == FLOW_LIST || flow == FLOW_WIFI || flow == FLOW_SECURITY || flow == FLOW_BT || flow == FLOW_BATTERY || flow == FLOW_PLACE || flow == FLOW_PLACES || flow == FLOW_COMPUTER || flow == FLOW_LINKS || flow == FLOW_SPEAKER; }  // flows that are a scrolling list (listSelected)
bool typingFlow() { return flow == FLOW_PASSWORD || flow == FLOW_NAME || flow == FLOW_PLACEFIND; }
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
int spRowIds[6 + Speaker::FOUND];  // the Speaker menu's rows: 0 the switch, 1 the speaker, 2 its volume, 3 look for one, 4 whether answers are read aloud, 10 and up those found
int spRowCount() {
  int n = 0;
  spRowIds[n++] = 0;
  if (!speaker.enabled()) return n;
  if (speaker.known()) {
    spRowIds[n++] = 1, spRowIds[n++] = 2;
    if (agentChosen) spRowIds[n++] = 4;
  }
  spRowIds[n++] = 3;
  for (int i = 0; i < speaker.foundCount; i++)
    if (strcmp(speaker.found[i].address, speaker.addressNow())) spRowIds[n++] = 10 + i;
  return n;
}
bool spOnKnown() { return flow == FLOW_SPEAKER && listSelected >= 0 && listSelected < spRowCount() && spRowIds[listSelected] == 1; }  // the row that a swipe forgets
Lan::Pc pcs[Lan::ROWS];  // the Computer menu: "Automatic", then these
int pcCount = 0;
char rowMoving[17] = "";  // the one that a finger holds and moves in the list
char rowPushed[17] = "";  // the one that last made room for it, sliding to its new place
bool rowLinks = false;  // it is one of the links, not a computer
bool rowHeld = false;  // the finger is still down
float rowGrown = 0, rowOffset = 0, rowPushedBy = 0;  // how far they are from their places, in rows
int rowFingerY = 0, rowGrab = 0;  // where the finger is, and how far from the row's middle it took hold
int pcPaired() {
  int n = 0;
  while (n < pcCount && pcs[n].paired) n++;
  return n;
}
void reportSettings();
// The lists whose rows can be held and moved: the computers (under "Automatic") and the links.
int rowFirst() { return flow == FLOW_LINKS ? 0 : 1; }
int rowLast() { return flow == FLOW_LINKS ? 2 : flow == FLOW_COMPUTER ? pcPaired() : 0; }
const char *rowId(int row) { return flow == FLOW_LINKS ? LINK_IDS[linkOrder[row]] : pcs[row - 1].id; }
int rowOf(const char *id) {  // its row in the menu, or -1
  for (int i = rowFirst(); i <= (flow == FLOW_LINKS ? 2 : pcCount); i++)
    if (!strcmp(rowId(i), id)) return i;
  return -1;
}
bool rowShift(const char *id, int by) {
  if (flow != FLOW_LINKS) {
    const bool moved = lan.move(id, by);
    pcCount = lan.list(pcs);
    return moved;
  }
  const int row = rowOf(id);
  if (row < 0 || row + by < 0 || row + by > 2) return false;
  std::swap(linkOrder[row], linkOrder[row + by]);
  return true;
}
void rowPutDown() {  // put down where it is
  if (!rowMoving[0]) return;
  rowMoving[0] = rowPushed[0] = 0;
  rowHeld = false;
  if (rowLinks) keepLinkOrder(), reportSettings();
  else lan.keepOrder();
  dirty = true;
}
void rowTake(int row, int y) {
  rowLinks = flow == FLOW_LINKS;
  strlcpy(rowMoving, rowId(row), sizeof rowMoving);
  rowPushed[0] = 0;
  rowHeld = true;
  rowFingerY = y;
  rowGrab = y - 180 - lroundf((row - listScroll) * Ui::SETTING_STEP);
  rowOffset = rowGrown = 0;
  haptic(EFFECT_CLICK);
  dirty = true;
}
// While one is held it follows the finger and changes places with those it passes; let go, it settles.
void rowDrag() {
  static uint32_t scrolledAt = 0;
  static Settle grown, offset, pushed;
  if (!rowMoving[0]) return;
  const int first = rowFirst(), last = rowLast();
  int row = rowOf(rowMoving);
  if (row < first) return rowPutDown();
  const float goal = rowHeld ? 1 : 0;
  if (grown.step(rowGrown, goal, millis())) dirty = true;
  if (rowHeld) {
    const int way = rowFingerY < 95 ? -1 : rowFingerY > 265 ? 1 : 0;  // near the top or bottom the list moves on
    if (way && millis() - scrolledAt > 350 && listSelected + way >= first && listSelected + way <= last) listSelected += way, scrolledAt = millis();
    const float at = constrain(listScroll + (rowFingerY - 180 - rowGrab) / (float)Ui::SETTING_STEP, first - 0.3f, last + 0.3f);
    while (fabsf(at - row) > 0.55f) {
      const int by = at > row ? 1 : -1;
      if (row + by < first || row + by > last) break;
      strlcpy(rowPushed, rowId(row + by), sizeof rowPushed);
      if (!rowShift(rowMoving, by)) break;
      rowPushedBy = by, pushed = Settle();
      haptic(EFFECT_TICK);
      row += by;
    }
    if (rowOffset != at - row) rowOffset = at - row, dirty = true;
    offset = Settle();
    lastActivity = millis();
  } else {
    offset.step(rowOffset, 0, millis());
    dirty = true;
    if (!rowOffset && !rowGrown) return rowPutDown();
  }
  if (rowPushed[0]) {
    pushed.step(rowPushedBy, 0, millis());
    if (!rowPushedBy) rowPushed[0] = 0;
    dirty = true;
  }
}
void rowDrop() {
  if (!rowHeld) return;
  rowHeld = false;
  listSelected = max(rowOf(rowMoving), 0);
  haptic(EFFECT_TICK);
}
int flowCount() { return flow == FLOW_LINKS ? 3 : flow == FLOW_COMPUTER ? pcCount + 1 : flow == FLOW_LIST ? net.foundCount() + 1 : flow == FLOW_WIFI ? wifiRowCount() : flow == FLOW_BT ? btRowCount() : flow == FLOW_SPEAKER ? spRowCount() : flow == FLOW_BATTERY ? (int)Power::ROWS : flow == FLOW_PLACES ? net.placeCount() : 2; }  // the last network row is "Hidden network"
uint32_t hpShownAt = 0, hpSaveAt = 0;  // the volume is kept two seconds after the last change
int headphoneVolume = 30;  // 0 to 100, kept
volatile bool playStop = false, playPaused = false, playBusy = false, playFinished = false;
volatile uint32_t playSamples = 0;
volatile uint32_t playTotal = 0;
volatile bool playOnSpeaker = false, playWaits = false;  // a memo goes to the Bluetooth speaker; it is being connected
int soundVolume() { return playOnSpeaker || (!playBusy && speaker.ready()) ? speaker.volume : headphoneVolume; }  // the one the ring turns on the memo pages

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
    static int16_t in[512], stereo[1024];
    size_t got;
    playOnSpeaker = playWaits = speaker.ready();
    if (playOnSpeaker && !speaker.open(rate, 1, playStop)) playOnSpeaker = false;  // not there: the headphone output
    playWaits = false;
    if (playOnSpeaker) {
      bool whole = true;
      while (!playStop && whole) {
        if (playPaused) {
          delay(20);
          continue;
        }
        got = f.read((uint8_t *)in, sizeof in);
        if (!got) break;
        whole = speaker.write((uint8_t *)in, got, playStop);
        playSamples = speaker.heard() / 2;
      }
      speaker.close(playStop || !whole);
      f.close();
      playFinished = true, playBusy = playOnSpeaker = false;
      return vTaskDelete(nullptr);
    }
    pinMode(0, INPUT_PULLUP);
    I2SClass out;
    out.setPins(39, 40, 41);
    const bool begun = out.begin(I2S_MODE_STD, rate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    Serial.printf("PLAY: %u Hz, output %s, volume %d, switch %d\n", (unsigned)rate, begun ? "started" : "FAILED", headphoneVolume, digitalRead(0));
    if (begun) {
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
    Serial.println(storage.lent() ? "SD: lent to the computer" : "SD: no card, or it could not be mounted (is it FAT32?)");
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

// USB storage, in Settings: the card lent to the computer. What stands in the way is told in the row for a few seconds.
const char *storageNote = "";
uint32_t storageNoteAt = 0;
void storageBack() {
  storage.takeBack();
  SD_MMC.end();  // what it knew of the card is old
  mountSd();
  loadWeather();
  memoCountFiles();
  dirty = true;
}
const char *storageProblem() {
  if (storage.lent()) return storage.inUse() ? "Eject on the PC first" : nullptr;
  if (!usbUp) return "Plug into a PC first";
  if (memoBusy || playBusy || putFile || memoSending) return "Card is busy";
  if (!sdReady) SD_MMC.end(), mountSd();  // one that was put in since
  return sdReady ? nullptr : "No card";
}
void storageSwitch() {
  const char *problem = storageProblem();
  if (problem) storageNote = problem, storageNoteAt = millis();
  else if (storage.lent()) storageNote = "", storageBack();
  else if (storage.lend()) storageNote = "", sdReady = false;
  else storageNote = "Can't share this card", storageNoteAt = millis();
  dirty = true;
}
const char *storageText() { return storageNote[0] ? storageNote : !storage.lent() ? "Off" : storage.inUse() ? "On, in use" : "On"; }
void storageTick() {
  if (storageNote[0] && millis() - storageNoteAt > 3000) storageNote = "", dirty = true;
  static bool used = false;
  if (used != storage.inUse()) used = !used, dirty = true;
  // ejected there, or unplugged. A computer that sleeps leaves the power on, and keeps the card
  if (storage.lent() && (storage.wasEjected() || (!usbUp && !power.external))) storageBack();
}

uint8_t pendingIcon[NOTE_ICON * NOTE_ICON];  // an icon that came ahead of its notification
uint16_t pendingColor = 0;
bool iconWaiting = false;

void setUsbOnTop(bool top) {
  settings.putBool("usbOnTop", usbOnTop = top);
  screen.turn(usbOnTop), state->onScreen.forget();
}

// The settings live here; a computer or phone reads them ("CFG?") and asks for changes ("SET <name>\t<value>"). See docs/settings.md.
void reportSettings() {
  auto flag = [](const char *name, bool value, const char *key) { hostf("CFG %s\t%d\t%d", name, value, settings.isKey(key)); };  // the last: was it ever chosen
  flag("time24", net.is24Hour(), "clock24");
  flag("fahrenheit", net.fahrenheitUnits(), "fahrenheit");
  flag("usbtop", usbOnTop, "usbOnTop");
  flag("usage", showUsage, "usage");
  flag("volume", volumeControl, "volume");
  flag("notify", notifyWanted, "notify");
  hostf("CFG sleep\t%d\t%d", sleepAfterS, settings.isKey("sleep"));
  hostf("CFG dim\t%d\t%d", dimAfterS, settings.isKey("dim"));
  flag("btfirst", before(LINK_BLUETOOTH, LINK_USB), "links");  // for programs from before "links"
  for (int i = 0; i < alarms.count; i++) {
    const Alarm &a = alarms.at[i];
    hostf("CFG alarm\t%d %02d:%02d %d %d\t%s", a.id, a.hour, a.minute, a.on, a.days, a.label);
  }
  hostf("CFG alarms\t%d\t%d", alarms.count, settings.isKey("alarms"));
  hostf("CFG links\t%s\t%d", linkOrderText(), settings.isKey("links"));
  hostf("CFG place\t%s\t%d", net.chosenPlace(), settings.isKey("place"));
  hostf("CFG found\t%s\t1", net.place());  // the name of the place in use, also when it is found automatically
  hostf("CFG wifi\t%d %d\t%s", net.isEnabled(), net.state(), net.network());
  hostf("CFG bt\t%d %d %d\t%s", ble.enabled(), ble.phoneMode(), ble.pairingSecondsLeft(), ble.connected() ? ble.peer() : "");
  for (int i = 0; ble.enabled() && i < ble.bondCount() && i < BLE_BONDS_MAX; i++) {
    char address[20], label[24];
    ble.bondAddress(i, address, sizeof address);
    ble.bondLabel(i, label, sizeof label);
    hostf("CFG bond\t%s %d\t%s", address, ble.bondIsConnected(i), label);
  }
  hostf("CFG end");
}

void setWait(const char *key, int &wait, int seconds) {  // until it sleeps, or dims
  for (const auto &c : WAITS)
    if (c.seconds == seconds) settings.putInt(key, wait = seconds);
  dirty = true;
}
void nextWait(const char *key, int &wait) {
  int at = 0;
  while (at < (int)std::size(WAITS) - 1 && WAITS[at].seconds != wait) at++;
  setWait(key, wait, WAITS[(at + 1) % std::size(WAITS)].seconds);
}
const char *waitText(int wait) {
  for (const auto &c : WAITS)
    if (c.seconds == wait) return c.text;
  return "";
}

void setVolumeControl(bool on) {
  settings.putBool("volume", volumeControl = on);
  if (!on) showVolume = false;
  dirty = true;
}

void changeSetting(const char *name, const char *value) {
  const bool on = value[0] == '1';
  auto is = [&](const char *n) { return !strcmp(name, n); };
  if (is("time24")) net.setClock24(on);
  else if (is("fahrenheit")) net.setFahrenheit(on);
  else if (is("usbtop")) setUsbOnTop(on);
  else if (is("usage")) settings.putBool("usage", showUsage = on), clockUnderReady = false;
  else if (is("volume")) setVolumeControl(on);
  else if (is("notify")) settings.putBool("notify", notifyWanted = on);
  else if (is("sleep")) setWait("sleep", sleepAfterS, atoi(value));
  else if (is("dim")) setWait("dim", dimAfterS, atoi(value));
  else if (is("alarm")) {
    Alarm a;
    if (Alarms::parse(value, a) && alarms.put(a) >= 0) alarmsChanged();
  } else if (is("alarmdel")) {
    if (alarms.remove(atoi(value))) memoRevealed = memoRevealed && !alarmListShown(), alarmsChanged();
  } else if (is("links")) {
    if (setLinkOrder(value)) keepLinkOrder();
  } else if (is("btfirst")) {
    if (on != before(LINK_BLUETOOTH, LINK_USB)) {
      for (LinkKind &k : linkOrder) k = k == LINK_USB ? LINK_BLUETOOTH : k == LINK_BLUETOOTH ? LINK_USB : k;
      keepLinkOrder();
    }
  }
  else if (is("place")) net.setPlace(value);
  else if (is("wifi")) net.setEnabled(on);
  else if (is("scan")) net.requestScan(), scanFor = 1;
  else if (is("easy")) net.requestEasy(value[0] == '1');
  else if (is("bt")) ble.setEnabled(on);
  else if (is("pairing")) ble.setPairing(on);
  else if (is("unbond")) {
    for (int i = 0; i < ble.bondCount() && i < BLE_BONDS_MAX; i++) {
      char address[20];
      ble.bondAddress(i, address, sizeof address);
      if (!strcmp(address, value)) {
        ble.forget(i);
        break;
      }
    }
  } else if (is("btphone") && on != ble.phoneMode()) {  // what the knob offers changes, so Bluetooth starts again, and the pairings go
    ble.setPhoneMode(on);
    reportSettings();
    delay(300);
    ESP.restart();
  }
  if (page == PAGE_SETTINGS && listFlow()) listSelected = constrain(listSelected, Ui::LIST_BACK, flowCount() - 1), memoRevealed = false;
  dirty = true;
  reportSettings();
}

void sleepNow();
void parseLine(char *line) {
  if (!strcmp(line, "CFG?")) return reportSettings();
  if (!strncmp(line, "SET ", 4)) {
    char *value = strchr(line, '\t');
    if (value) *value++ = 0, changeSetting(line + 4, value);
    return;
  }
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
  if (!strncmp(line, "STORAGE", 7)) {  // for testing: "STORAGE!" is a tap on its row
    if (line[7] == '!') storageSwitch();
    Serial.printf("STORAGE lent %d, held %d, moved %u sectors, %s, card %d, memos %d, weather %d\n", storage.lent(), (int)Storage::held, (unsigned)storage.moved(), storageText(), sdReady, memoCount, weatherLoaded);
  } else if (!strcmp(line, "WX")) {
    Serial.printf("WX: %d of 20 weather pictures loaded (%s), card %s\n", weatherLoaded, weatherWhy, sdReady ? "mounted" : "not mounted");
    return;
  }
  if (!strncmp(line, "PUT ", 4)) return startPut(line + 4);
  if (line[0] == 'S') {
    Stats s;
    if (sscanf(line + 1, "%d %d %d %d %d %d", &s.cpu, &s.cpuTemp, &s.ram, &s.ramTenthsGb, &s.gpu, &s.gpuTemp) != 6) return;
    memcpy(s.at, stats.at, sizeof s.at);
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
    reportSettings();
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
    if (changed && !first && volumeControl) touchVolume();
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
  } else if (line[0] == 'F' && line[1] == 'H') {  // the coming hours: "FH <start>\t<feels like>\t<humidity>\t<temperature> <icon> <chance>..."
    if (net.ownWeather()) return;
    Hours h;
    char *rest = line + 3;
    char start[16] = "";
    takeField(rest, start, sizeof start);
    h.start = strtoul(start, nullptr, 10);
    takeField(rest, h.feels, sizeof h.feels);
    takeField(rest, h.humidity, sizeof h.humidity);
    for (char *p = rest; p && h.count < Hours::MOST;) {
      int temp, icon, chance, used = 0;
      if (sscanf(p, "%d %d %d%n", &temp, &icon, &chance, &used) != 3) break;
      h.temp[h.count] = temp, h.icon[h.count] = icon, h.chance[h.count++] = chance;
      p += used;
    }
    if (h.count) hours = h;
    if (page == PAGE_HOME && forecastView && !showVolume) dirty = true;
  } else if (line[0] == 'F' && line[1] == ' ') {
    if (net.ownWeather() || !hostWeather) return;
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
  } else if (line[0] == 'Z' && line[1] == ' ') {  // the computer's clock: "Z <seconds since 1970> <seconds east of UTC>"
    unsigned epoch;
    int offset;
    if (sscanf(line + 2, "%u %d", &epoch, &offset) == 2) net.setTime(epoch, offset);
  } else if (line[0] == 'U' && line[1] == 'L') {
    if (usageKnown.parse(line, computerEpoch)) usageSaved = false;
    computerEpochAt = millis();
  } else if (line[0] == 'A' && line[1] == ' ') {
    startRinging(line + 2);
  } else if (line[0] == 'T' && line[1] == ' ') {
    int seconds = atoi(line + 2);
    if (seconds <= 0) return;
    timerRun(timerTotalS = min(seconds, TIMER_MAX_S));
    sliding = false;
    panel = PANEL_NONE;
    page = PAGE_HOME, timerView = true, forecastView = calendarView = false;
    showVolume = showNote = false;
    lastActivity = millis();
    dirty = true;
  } else if (line[0] == 'X' && line[1] == ' ') {  // for testing: slide a panel (u, d)
    lastActivity = millis();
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
  } else if (line[0] == 'B' && !line[1]) {  // for testing: draw and send all of it again
    catchUp(), tilesOf(frame).forget(), state->onScreen.forget();
    dirty = true;
  } else if (line[0] == '?') {
    Serial.printf("DRAW fade: %lu redraws took %lu us\n", (unsigned long)fadeDraws, (unsigned long)fadeOther);
    Serial.printf("DRAW fade: the slowest picture of the last one %lu us, %lu pictures, view %d\n", (unsigned long)fadeUs, (unsigned long)fadePictures, viewShown);
    Serial.printf("DRAW record %lu us, draw %lu us, send %lu us, %lu%% changed, %d shapes, touch signals %lu, free %u (least %u) + %u, helper stack %u, network %d, bluetooth %s, slowest record %lu us at %lu ms\n", (unsigned long)recordUs, (unsigned long)drawUs, (unsigned long)sendUs,
                  (unsigned long)(changedPixels * 100 / (SCREEN * SCREEN)), recorder.count, (unsigned long)touchSignals, (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap(), (unsigned)ESP.getFreePsram(), work.helper ? (unsigned)uxTaskGetStackHighWaterMark(work.helper) : 0, (int)net.state(), ble.enabled() ? "on" : "off", (unsigned long)slowUs, (unsigned long)slowAt);
    Serial.printf("FRAME %lu ms, usb %s, sliding %lu us, page %d panel %d\n", (unsigned long)frameMs, usbOnTop ? "top" : "bottom",
                  (unsigned long)slideUs, page, (int)panel);
    Serial.printf("BOOT shown at %lu ms, %lu pictures, slowest %lu ms, the rest ready at %lu ms, done at %lu ms\n", (unsigned long)boot.shownMs, (unsigned long)boot.pictures, (unsigned long)boot.slowest, (unsigned long)boot.startedMs, (unsigned long)boot.doneMs);
    Serial.printf("SLEEP %d times, failed %d, last %lu ms with %d looks, woken by %s, stopping took %lu ms, waking %lu ms, after %d s, wifi %d, bluetooth %d\n", nap.times, nap.failed, (unsigned long)nap.ms, nap.looks, nap.why, (unsigned long)nap.stopMs, (unsigned long)nap.wakeMs, sleepAfterS, net.state(), ble.enabled());
    if (auto *crash = (esp_core_dump_summary_t *)malloc(sizeof(esp_core_dump_summary_t))) {  // where it last went wrong, for addr2line
      Serial.printf("RESET reason %d", esp_reset_reason());
      if (esp_core_dump_get_summary(crash) == ESP_OK) {
        Serial.printf(", crash kept: task %s, firmware %.8s, cause %lu, at %08lx:", crash->exc_task, (const char *)crash->app_elf_sha256, (unsigned long)crash->ex_info.exc_cause, (unsigned long)crash->exc_pc);
        for (uint32_t i = 0; i < crash->exc_bt_info.depth; i++) Serial.printf(" %08lx", (unsigned long)crash->exc_bt_info.bt[i]);
      }
      Serial.println();
      free(crash);
    }
    Serial.printf("PINS touch %d %d, ring %d %d, %d %d\n", (int)GPIO.pin[PIN_TOUCH_INT].int_type, (int)GPIO.pin[PIN_TOUCH_INT].int_ena, (int)GPIO.pin[PIN_KNOB_CW].int_type, (int)GPIO.pin[PIN_KNOB_CW].int_ena, (int)GPIO.pin[PIN_KNOB_CCW].int_type, (int)GPIO.pin[PIN_KNOB_CCW].int_ena);  // the ring's: always 0 0
    Serial.printf("CHECK %d times, last %lu ms, online after %lu ms, weather %d, computer %d, now %d, unread %d\n", lastCheck.times, (unsigned long)lastCheck.ms, (unsigned long)lastCheck.onlineMs, lastCheck.weather, lastCheck.computer, checking, unread);
    Serial.printf("USAGE 5h %d%% %s, 7d %d%% %s, %s\n", usage.fiveHour, usage.fiveReset, usage.sevenDay, usage.sevenReset, usage.live > 0.5f ? "live" : "grey");
    Serial.printf("WEATHER %s, told %ld s ago\n", wall.temp, weatherSeen ? (long)(epochNow() - weatherSeen) : -1L);
    Serial.printf("CLOCK %s, web %d, largest block %u, weather %s from %s, time from %s\n", wall.time, net.lastAnswer(), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL), wall.temp, net.ownWeather() ? "wifi" : haveData && hostWeather ? "the computer" : "the knob itself", net.ownTime() ? "wifi" : haveData ? "the computer" : "the knob itself");
    Serial.printf("POWER %s, pin %d mV, battery %d%% (%d mV, %lu s ago), usb %d, bluetooth %d, up %lu s\n", power.external ? "cable" : "battery", power.pinMv,
                  power.percent, power.batteryMv, power.batteryMv ? (unsigned long)(millis() - power.batteryAt) / 1000 : 0, usbUp, ble.connected(), (unsigned long)millis() / 1000);
  } else if (!strncmp(line, "TALK ", 5)) {  // for testing: as if the button of the Claude page was held (1) or let go (0)
    if (line[5] == '1') page = PAGE_CLAUDE, talkStart(), dirty = true;
    else memoStop = true;
    Asking *a = claude->first();
    Serial.printf("CLAUDE %s, state %d, heard '%s', answer %d bytes in %d lines, asked: %s, over the page: %d, read to the end: %d, note '%s'\n", claude->online ? "there" : "not there", claude->state, claude->heard, (int)strlen(claude->answer), claude->lineCount, a ? a->text : "nothing", askShown, askEnd, claude->note);
    Serial.printf("REMOTE via %d, state %d, key %s, refused %lu\n", claudeVia, remote.state, remote.known() ? "known" : "none", (unsigned long)remote.refused);
  } else if (!strncmp(line, "LAN S", 5)) {  // for testing the speaker: "LAN S" opens its page; "LAN S!" tests; "LAN S=30" its volume; "LAN S/file" updates the second chip from the card; "LAN S text" says that to it
    speaker.echo = true;
    if (!line[5]) page = PAGE_SETTINGS, flow = FLOW_SPEAKER, listSelected = 0, dirty = true;
    if (line[5] == '!') speaker.chime();
    if (line[5] == '=') speaker.setVolume(atoi(line + 6));
    if (line[5] == '+' && strlen(line) > 24) {  // "LAN S+<address> <name>"
      Speaker::Found f;
      strlcpy(f.address, line + 6, sizeof f.address), strlcpy(f.name, line + 24, sizeof f.name);
      speaker.choose(f);
    } else if (line[5] == '+' && speaker.foundCount) speaker.choose(speaker.found[0]);
    if (line[5] == '-') speaker.forget();
    if (line[5] == '?') speaker.scan();
    if (line[5] == 'm') loadMemoList(), page = PAGE_MEMO, playMemo(0);
    if (line[5] == 'a') readAloud();
    if (line[5] == 'l') Serial.printf("SPEAKER last read: %u bytes, %u pieces lost\n", (unsigned)readIn, readLost);
    if (line[5] == 'r') ringing ? stopRinging() : startRinging("Test");
    if (line[5] == ' ') speaker.command(line + 6);
    if (line[5] == '/') {
      File f = SD_MMC.open(line + 5);
      const char *problem = speaker.update(f, [](int percent) { Serial.printf("SPEAKER update %d%%\n", percent); });
      Serial.printf("SPEAKER update %s\n", problem ? problem : "ok");
    }
    Serial.printf("SPEAKER link %d, on %d, known %d, missing %d, version %d, found %d, playing %d, free %u\n", speaker.link, speaker.enabled(), speaker.known(), speaker.missing, speaker.version, speaker.foundCount, speaker.playing(), (unsigned)ESP.getFreeHeap());
  } else if (!strcmp(line, "LAN U") || !strcmp(line, "LAN U!")) {  // for testing: a socket nobody reads, and "!" the Wi-Fi off while it holds messages
    static WiFiUDP unread;
    if (!line[5]) Serial.printf("UNREAD %d %s\n", unread.begin(47899), WiFi.localIP().toString().c_str());
    else {
      net.sleep(true);
      for (const uint32_t t = millis(); !net.asleep() && millis() - t < 15000;) delay(10);
      Serial.printf("UNREAD off %d, closing\n", net.asleep()), Serial.flush(), delay(100);
      unread.stop();
      Serial.println("UNREAD closed, still here");
      net.sleep(false);
    }
  } else if (!strncmp(line, "LAN o", 5)) {  // for testing: the sleep button, "LAN oo" a turn of the ring, and either way what the screen does
    if (line[5] == 'o') knobSteps = 1;
    else if (line[5] == 'b') sleepAskedAt = millis() | 1;
    Serial.printf("DARK %d, light %d, unused %lu s, volume %d, panel %d\n", dark, backlight, (unsigned long)(millis() - usedAt) / 1000, volume, panel);
  } else if (!strncmp(line, "LAN Z", 5)) {  // for testing: sleeps for that many seconds, cable or not
    const char *every = strchr(line, ' ') ? strchr(strchr(line, ' ') + 1, ' ') : nullptr;  // and a second number: checks for news that often
    napTestEnd = (millis() + atoi(line + 5) * 1000) | 1;
    if (every) checkEveryMs = max(atoi(every), 1) * 1000;
    sleepNow();
  } else if (!strncmp(line, "LAN s", 5)) {  // for testing: opens the list (0), the limits (1), or the first session (2), and tells what is there
    page = PAGE_CLAUDE;
    claudeView = line[5] == '0' ? CV_LIST : line[5] == '1' ? CV_USAGE : line[5] == '3' ? CV_ABOUT : CV_SESSION;
    if (claude->sessionCount) strlcpy(sessionOpen, claude->sessions[0].id, sizeof sessionOpen);
    if (strlen(line) > 7) strlcpy(sessionOpen, line + 7, sizeof sessionOpen);  // or that one
    lastActivity = millis(), dirty = true;
    Serial.printf("VIEW %d, %d sessions, %d working, %d waiting, foot '%s'\n", claudeView, claude->sessionCount, claude->count(1), claude->count(2), sessionsFoot());
  } else if (!strcmp(line, "LAN H")) {  // for testing: what there is of the open session's history
    const History &h = claude->history;
    Serial.printf("HISTORY view %d, here %d, %d bytes, %d lines, at %d, note '%s', free %u\n", claudeView, h.here, (int)strlen(h.text), h.lineCount, histTop, h.note, (unsigned)ESP.getFreeHeap());
  } else if (!strncmp(line, "LAN ", 4)) {  // for testing: 1 as if there was no cable, 0 as it is; "LAN ?" tells; "LAN k" presses volume up
    if (line[4] == '1') lanTest = true;
    if (line[4] == '0') lanTest = false;
    if (line[4] == 'k') sendKey(CONSUMER_CONTROL_VOLUME_INCREMENT);
    if (line[4] == 'c') lan.choose(line + 5);
    if (line[4] == 'f') lan.forget(line + 5);
    if (line[4] == 'd' && line[5]) {  // "LAN d3 -70": a finger holds row 3 and goes up 70; "LAN d" lifts it
      int row = 0, by = 0;
      if (sscanf(line + 5, "%d %d", &row, &by) == 2 && row >= rowFirst() && row <= rowLast()) listScroll = listSelected = row, rowTake(row, 180), rowFingerY = 180 + by;
    } else if (line[4] == 'd') rowDrop();
    if (line[4] == 'p') page = PAGE_SETTINGS, flow = FLOW_LINKS, listSelected = 0, dirty = true, Serial.printf("LINKS %s\n", linkOrderText());
    if (line[4] == 'g') page = PAGE_SETTINGS, flow = FLOW_NONE, settingsSelected = constrain(atoi(line + 5), 0, Ui::SETTING_COUNT - 1), dirty = true;
    if (line[4] == 'm') page = PAGE_SETTINGS, flow = FLOW_COMPUTER, dirty = true;
    if (line[4] == 'h') page = PAGE_HOME, panel = PANEL_NONE, dirty = true;
    if (line[4] == 'n') page = PAGE_MEDIA, dirty = true;
    if (line[4] == 't') {  // "LAN t180 96": a tap in the panel
      int x = 0, y = 0;
      if (sscanf(line + 5, "%d %d", &x, &y) == 2 && panel) panelTap(x, y);
    }
    if (line[4] == 'v' && showNote && !covered()) {  // "LAN v": the notification that came goes off to one side; "LAN v0": let go too early
      noteAwayBegin();
      slideHeld = false, slideX = -90, slideTarget = line[5] == '0' ? 0 : -SCREEN;
    }
    if (line[4] == 'a' && noteOpen) {  // the open notification goes off to one side
      slideBeginSideways();
      slideHeld = false, slideTarget = -SCREEN;
    }
    if (line[4] == 'A') {  // "LAN A180 180": a tap on the timer's screens; "LAN A" says how they stand
      int x = 0, y = 0;
      if (sscanf(line + 5, "%d %d", &x, &y) == 2) page = PAGE_HOME, timerView = true, alarmTap(x, y);
      else Serial.printf("ALARMS %d, tab %d, editing %d, row %d, field %d, draft %d:%02d days %d\n", alarms.count, alarmTab, alarmEditing, alarmSelected, alarmField, alarmDraft.hour, alarmDraft.minute, alarmDraft.days);
    }
    if (line[4] == 'r') knobSteps += atoi(line + 5);
    if (line[4] == 'w' && panel == PANEL_QUICK) noteSwiped = atoi(line + 5), memoRevealed = true;
    if (line[4] == '#') Serial.printf("NOTES popup %d away %d view %d slide %u us\n", showNote, noteAway, viewShown, (unsigned)slideUs), Serial.printf("NOTES %d, unread %d, top %d, open %d, line %d of %d, moved aside %d\n", noteCount, unread, noteTop, noteOpen, noteLineTop, noteLineCount, noteSwiped);
    if (line[4] == 'q') panel = PANEL_QUICK, lastActivity = millis(), dirty = true;
    Serial.printf("LAN linked %d, link '%s' by %d, claude via %d, volume %d, song %d letters, cover %d, error %d, computers %d:", lan.linked(), linkName(), linkKind(), claudeVia, volume, (int)strlen(title), artReady, lan.lastFailure(), pcCount);
    for (int i = 0; i < pcCount; i++) Serial.printf(" [%s%s%s%s]", pcs[i].paired ? "paired " : "", pcs[i].seen ? "seen " : "", pcs[i].chosen ? "chosen " : "", pcs[i].connected ? "connected" : "");
    Serial.println();
  } else if (!strncmp(line, "DIAL", 4)) {  // for testing: "DIAL 0 3": a finger holds the first shortcut over the fourth place; "DIAL" lifts it and tells the order
    int from, to, list[PAGE_COUNT];
    const int n = shownPages(list);
    if (sscanf(line + 4, "%d %d", &from, &to) == 2 && from >= 0 && from < n && to >= 0 && to < n) {
      panel = PANEL_LAUNCHER;
      float x, y;
      Ui::radialPlace(to, n, x, y);
      dialTake(list[from], from, x, y);
    } else dialDrop();
    dirty = true;
    Serial.print("DIAL");
    for (const uint8_t p : pageOrder) Serial.printf(" %d", p);
    Serial.println();
  } else if (!strcmp(line, "NEEDLE")) {
    Serial.printf("NEEDLE level %.3f needle %.3f\n", memoLevel, vuAt);
  } else if (!strcmp(line, "AWAY")) {  // for testing: Claude over Tailscale although USB is plugged in, until a line about it comes over USB
    awayTest = true;
    claudeGone();
  } else if (!strcmp(line, "FORECAST ?")) {  // for testing: how long its pictures took since the last time
    for (auto *t : {&forecastTimes.pages, &forecastTimes.icons, &forecastTimes.moving}) {
      Serial.printf("FORECAST %s: %lu pictures, %lu us each, the slowest %lu us, %lu late\n", t == &forecastTimes.pages ? "pages" : t == &forecastTimes.icons ? "icons" : "moving", (unsigned long)t->count,
                    (unsigned long)(t->count ? t->us / t->count : 0), (unsigned long)t->most, (unsigned long)t->late);
      *t = {};
    }
  } else if (!strncmp(line, "FORECAST ", 9)) {  // for testing: opens the forecast on one of its pages; with -1 the clock
    page = PAGE_HOME, forecastView = line[9] != '-', forecastPage = constrain(atoi(line + 9), 0, Ui::FORECAST_PAGES - 1), dirty = true;
    Serial.printf("HOURS %d, feels %s, humidity %s, pictures drawn %lu\n", hours.count, hours.feels, hours.humidity, (unsigned long)pictures);
  } else if (!strncmp(line, "CALENDAR ", 9)) {  // for testing: opens it, that many months from now; with x the clock
    page = PAGE_HOME, calendarView = line[9] != 'x', forecastView = timerView = false, calendarMonth = atoi(line + 9), dirty = true;
  } else if (!strcmp(line, "RESTART")) {  // for testing
    ESP.restart();
  } else if (!strncmp(line, "FIND ", 5)) {  // for testing: search for a place as the Location menu does
    net.searchPlaces(line + 5);
    for (int i = 0; i < 250 && !net.placesDone(); i++) delay(100);
    for (int i = 0; net.placesDone() && i < net.placeCount(); i++) Serial.printf("PLACE %s, %s\n", net.placeAt(i).name, net.placeAt(i).region);
    Serial.printf("PLACE end%s\n", net.placesFailed() ? ", no answer" : "");
  } else if (line[0] == 'R' && line[1] == ' ') {
    const bool top = line[2] == '1';
    if (top == usbOnTop) return;
    setUsbOnTop(top);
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
    noteRoom();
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
    noteCame();
  } else if ((line[0] == 'C' || line[0] == 'W') && line[1] == ' ') {
    char *rest = line + 2;
    bool changed;
    if (line[0] == 'C') {
      Clock sent = wall;
      changed = takeField(rest, sent.time, sizeof sent.time);
      changed |= takeField(rest, sent.ampm, sizeof sent.ampm);
      changed |= takeField(rest, sent.date, sizeof sent.date);
      changed |= takeField(rest, sent.day, sizeof sent.day);
      changed |= takeField(rest, sent.city, sizeof sent.city);
      if (!sent.city[0]) strlcpy(sent.city, net.place(), sizeof sent.city);
      if (net.ownTime()) changed = strcmp(wall.city, sent.city), strlcpy(wall.city, sent.city, sizeof wall.city);  // the knob's own time goes first
      else wall = sent;
    } else if (hostWeather = *rest && *rest != '\t'; net.ownWeather() || !hostWeather) {
      changed = false;  // the knob's own weather goes first, and the last one stays if the computer has none
    } else {
      weatherToldAt = millis() | 1;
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

// The computer over Wi-Fi: used while there is no cable. The same lines, but keys are only taken over the cable.
void lanTick() {
  static uint32_t cableAt = 0, listedAt = 0;
  if (usbUp && !lanTest) cableAt = millis();
  const bool menu = page == PAGE_SETTINGS && flow == FLOW_COMPUTER;
  if (rowMoving[0] && !(page == PAGE_SETTINGS && flow == (rowLinks ? FLOW_LINKS : FLOW_COMPUTER))) rowPutDown();
  rowDrag();
  lan.want((!cableAt || millis() - cableAt > 3000 || before(LINK_WIFI, LINK_USB)) && net.state() == NET_ONLINE, menu);
  if (millis() - listedAt > (menu ? 500 : 5000) && !memoRevealed && !revealDragging) {
    static Lan::Pc now[Lan::ROWS];
    listedAt = millis();
    const int n = lan.list(now);
    if (n != pcCount || memcmp(now, pcs, n * sizeof now[0])) {
      memcpy(pcs, now, sizeof now);
      pcCount = n;
      if (menu) listSelected = constrain(listSelected, -1, pcCount), dirty = true;
    }
  }
  static char *line = (char *)ps_malloc(1500);
  static size_t len = 0;
  char got[256];
  const uint32_t since = millis();
  for (size_t n; millis() - since < 12 && (n = lan.read(got, sizeof got)) > 0;)
    for (size_t i = 0; i < n; i++) {
      if (got[i] != '\n') {
        if (len < 1499) line[len++] = got[i];
        continue;
      }
      line[len] = 0;
      len = 0;
      if (!strncmp(line, "KK ", 3) || !strncmp(line, "LK ", 3)) continue;
      if (line[0] == 'K') claudeVia = VIA_LAN, claudeLine(line);
      else {
        fromLan = true;
        parseLine(line);
        fromLan = false;
      }
    }
}

void readSerial() {
  constexpr size_t ROOM = 1500;
  static char *line = (char *)ps_malloc(ROOM);
  static size_t len = 0;
  static uint8_t some[512];
  static size_t at = 0, have = 0;
  for (const uint32_t since = millis(); (at < have || Serial.available()) && millis() - since < 8;) {  // not longer: sound for the speaker comes without a pause
    if (putLeft && at == have) {  // a file: bytes, not lines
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
    if (at == have) {
      at = 0, have = Serial.read(some, min((size_t)Serial.available(), sizeof some));
      if (!have) break;
    }
    if (putLeft) {  // the first bytes of a file, that came with its line
      const size_t got = min((size_t)putLeft, have - at);
      if (putFile) putFile.write(some + at, got);
      at += got, putLeft -= got, putSinceAck += got;
      if (!putLeft) putFile.close(), Serial.println("PUT: ok");
      continue;
    }
    char c = some[at++];
    if (c == '\n') {
      line[len] = 0;
      if (!strncmp(line, "KK ", 3)) remote.learn(line);  // the keys: over the cable only
      else if (!strncmp(line, "LK ", 3)) lan.learn(line);
      else if (!strncmp(line, "HOST ", 5)) strlcpy(usbHost, line + 5, sizeof usbHost), dirty = true;
      else if (useLan() && !lanTest && (line[0] == 'K' || !strncmp(line, "FH ", 3) || !strncmp(line, "UL ", 3) || (line[0] && line[1] == ' ' && strchr("SQVMJCZWFNUA", line[0])))) {}  // what this computer would show: the one over Wi-Fi goes first
      else if (line[0] == 'K') claudeVia = VIA_USB, awayTest = false, claudeLine(line);
      else parseLine(line);
      len = 0;
    } else if (len < ROOM - 1) {
      line[len++] = c;
    }
  }
}

// The Computer entry of the settings: which one is used, or was chosen.
const char *computerText() {
  static char text[48];
  if (lan.linked()) return lan.peer();
  if (!lan.chosen()[0]) return "Automatic";
  for (int i = 0; i < pcCount; i++)
    if (pcs[i].chosen) return snprintf(text, sizeof text, "%s", pcs[i].name), text;
  return "Automatic";
}

// The needle of a VU meter is slow by design: half a second to get up there, and longer to fall, so it does not drop between
// words.
float vuNeedle(bool on) {
  static float speed = 0, heard = 0;
  float &at = vuAt;
  static uint32_t ms = 0;
  const uint32_t passed = millis() - ms;
  ms = millis();
  if (!on || passed > 300) return at = speed = heard = 0;
  const float target = min(memoLevel * Ui::VU_ZERO, 1.2f);
  for (uint32_t i = 0; i < passed; i++) {
    heard += (target - heard) * (target > heard ? 0.012f : 0.004f);  // the sound comes in steps of a few hundredths of a second
    const float w = heard > at ? 10.0f : 6.5f;  // radians a second
    speed += (w * w * (heard - at) - 1.8f * w * speed) * 0.001f;
    at += speed * 0.001f;
    if (at > 1.03f) at = 1.03f, speed = min(speed, 0.0f);  // the pins at both ends
    if (at < 0) at = 0, speed = max(speed, 0.0f);
  }
  return at;
}

// The rings of the PC's page glide from one reading to the next, about as long as the time between two.
void statsGlide() {
  static Settle rings[3];
  static uint32_t ms = 0;
  const bool seen = page == PAGE_STATS && !panel && !covered();
  const uint32_t passed = millis() - ms;
  if (seen && passed < 25) return;
  ms = millis();
  const int to[3] = {stats.cpu, stats.ram, stats.gpu};
  for (int i = 0; i < 3; i++) {
    if (!seen || passed > 300) stats.at[i] = to[i], rings[i] = Settle();
    else if (rings[i].step(stats.at[i], to[i], millis(), 0.15f, CALM)) dirty = true;
  }
}

int wifiSign() { return useLan() ? 2 : net.state() == NET_ONLINE; }

const char *sessionsFoot() {  // along the bottom of the Claude page
  static char text[40];
  const int all = claude->sessionCount, waiting = claude->count(2);
  if (!all) return usageRow() ? "Usage" : "";
  if (waiting) snprintf(text, sizeof text, "%d session%s · %d waiting", all, all > 1 ? "s" : "", waiting);
  else snprintf(text, sizeof text, "%d session%s", all, all > 1 ? "s" : "");
  return text;
}

void drawPage(uint16_t *into, int p) {
  Drawing drawing(into);
  Ui &ui = drawing.ui;
  ui.lift = p == PAGE_SETTINGS ? listLift : 0;
  ui.onSpeaker = playOnSpeaker || (!playBusy && speaker.ready());
  if (rollAt) ui.rollFrom = rollFrom, ui.rollMs = millis() - rollAt;
  if (p == PAGE_HOME && timerView && alarmEditing) ui.alarmEdit(alarmDraft, alarmField, net.is24Hour());
  else if (p == PAGE_HOME && timerView && alarmTab) {
    MenuRow rows[Alarms::MOST + 1];
    char times[Alarms::MOST][12], notes[Alarms::MOST][80];
    for (int i = 0; i < alarms.count; i++) {
      const Alarm &a = alarms.at[i];
      char days[32];
      snprintf(notes[i], sizeof notes[i], "%s%s%s", Alarms::daysText(a.days, days, sizeof days), a.label[0] ? " \u00b7 " : "", a.label);
      rows[i] = {Alarms::timeText(a, net.is24Hour(), times[i], sizeof times[i]), notes[i], MI_NONE, a.on ? MK_SWITCH_ON : MK_SWITCH_OFF};
      rows[i].slides = rows[i].nameFirst = true;
    }
    rows[alarms.count] = {alarms.count < Alarms::MOST ? "Add alarm" : "No room for more", "", alarms.count < Alarms::MOST ? MI_PLUS : MI_NONE, MK_PLAIN};
    rows[alarms.count].nameFirst = true;
    ui.menu(alarmScroll, "", rows, alarms.count + 1, memoRevealNow, true);
  } else if (p == PAGE_HOME && timerView)
    ui.timer(timerSeconds(), timerTotalS ? timerTotalS : timerSetS, timerTotalS > 0, timerRunning);
  else if (p == PAGE_HOME && calendarView) ui.calendar(epochNow() + net.zoneSeconds(), calendarScroll);
  else if (p == PAGE_HOME && forecastView) ui.animMs = millis(), wall.windDeg = windDegrees(wall.wind), ui.forecast(wall, forecast, hours, epochNow() ? epochNow() + net.zoneSeconds() : 0, net.is24Hour(), forecastSlide, net.zoneSeconds(), net.southern());
  else if (p == PAGE_CLAUDE) {
    const Claude &c = *claude;
    if (!talking && claudeView == CV_LIST) {
      MenuRow rows[Claude::SESSIONS + 1];
      static char values[Claude::SESSIONS + 1][40];
      int n = 0;
      if (usageRow()) {
        if (usage.fiveHour >= 0 && usage.sevenDay >= 0) snprintf(values[n], sizeof values[n], "%d%% · %d%%", usage.fiveHour, usage.sevenDay);
        else snprintf(values[n], sizeof values[n], "%d%%", max(usage.fiveHour, usage.sevenDay));
        rows[n] = {"Usage", values[n], MI_NONE, MK_PLAIN}, n++;
      }
      for (int i = 0; i < c.sessionCount; i++, n++) {
        const Session &one = c.sessions[i];
        const char *state = one.state == 2 ? "Waiting for you" : one.state == 1 ? "Working" : "Idle";
        if (one.context >= 0 && one.state != 2) snprintf(values[n], sizeof values[n], "%s · %d%%", state, one.context);
        else strlcpy(values[n], state, sizeof values[n]);
        rows[n] = {one.name, values[n], MI_NONE, MK_PLAIN};
      }
      ui.menu(sessScroll, "Sessions", rows, n, 0, false, false);
      if (!n) ui.message("No sessions");
    } else if (const Session *one = c.session(sessionOpen); !talking && claudeView == CV_SESSION && one) {
      ui.history(one->name, one->state, c.history.note, c.history.here, c.history.lines, c.history.lineCount, histScroll);
    } else if (!talking && claudeView == CV_ABOUT && one) {
      ui.session(one->name, one->state, one->context, one->cents, one->model, !one->canStop ? 0 : stopAskedAt ? 2 : 1);
    } else if (!talking && claudeView == CV_USAGE) {
      Ui::Limit two[2];
      const uint32_t now = epochNow();
      const bool live = usageKnown.live(now);
      for (int i = 0; i < 2; i++) {
        two[i].percent = i ? usage.sevenDay : usage.fiveHour;
        strlcpy(two[i].reset, i ? usage.sevenReset : usage.fiveReset, sizeof two[i].reset);
        if (!live) continue;
        const UsageKnown::Pace p = UsageKnown::pace(two[i].percent, i ? usageKnown.sevenReset : usageKnown.fiveReset, i ? 7 * 86400 : 5 * 3600, now);
        if (p.outAt) {
          const uint32_t left = (p.outAt - now) / 60;
          two[i].over = true, two[i].heading = 100;
          if (left >= 1440) snprintf(two[i].pace, sizeof two[i].pace, "Used up in %ud %uh", (unsigned)(left / 1440), (unsigned)(left / 60 % 24));
          else if (left >= 60) snprintf(two[i].pace, sizeof two[i].pace, "Used up in %uh %um", (unsigned)(left / 60), (unsigned)(left % 60));
          else snprintf(two[i].pace, sizeof two[i].pace, "Used up in %um", (unsigned)left);
        } else if (p.percent >= 0 && two[i].percent < 100) two[i].heading = p.percent, snprintf(two[i].pace, sizeof two[i].pace, "On pace for %d%%", p.percent);
      }
      ui.limits(two, usage.live);
    } else if (talking || !c.hasText() || c.state == Claude::PROBLEM)
      ui.claudeTalk(talking, memoSamples / MEMO_RATE, vuNeedle(talking), talkFailed ? "Microphone did not start" : c.state == Claude::PROBLEM ? c.note : c.state == Claude::THINKING || c.state == Claude::WORKING ? "One moment" : "",
                    !talking && (c.state == Claude::THINKING || c.state == Claude::WORKING), millis(), sessionsFoot());
    else ui.claudeText(c.lines, c.lineCount, readScroll, c.state == Claude::THINKING || c.state == Claude::WORKING, c.note, millis());
  } else if (p == PAGE_DICE) drawDice(ui);
  else if (p == PAGE_CAMERA && cameraReview && photoHave) ui.photo(photoPixels, true);
  else if (p == PAGE_CAMERA) {
    Ui::CameraView v = cam;
    if (cameraCountEnd) v.countdown = max(1, (int)((cameraCountEnd - millis() + 999) / 1000));
    v.taken = millis() < cameraTakenUntil;
    ui.camera(v, cameraPressed);
  }
  else if (p == PAGE_SCROLL && pcKeys) {
    ui.keyboard("Typing on the PC", nullptr, false, keyGroup, keyMode, keyHot, "Enter");
  } else if (p == PAGE_SCROLL) ui.scroll(padKeyPressed);
  else if (p == PAGE_MEMO && memoView != MV_RECORD && millis() - hpShownAt < 1500) ui.volume(soundVolume(), false, "", "", true);
  else if (p == PAGE_MEMO && memoView == MV_LIST) {
    const char *titles[MEMO_LIST_MAX];
    for (int i = 0; i < memoListCount; i++) memoTitle(memoNames[i], memoTitles[i], sizeof memoTitles[i], net.is24Hour()), titles[i] = memoTitles[i];
    ui.memoList(memoScroll, titles, memoLengths, memoListCount, millis() - hpShownAt < 1500 ? soundVolume() : 0, memoRevealNow);
  } else if (p == PAGE_MEMO && memoView == MV_PLAY) {
    ui.memoPlayer(playWaits ? "Connecting to speaker" : memoTitles[playingIndex], playSamples / MEMO_RATE, playTotal / MEMO_RATE, !playPaused, millis() - hpShownAt < 1500 ? soundVolume() : 0);
  } else if (p == PAGE_MEMO) ui.memo(memoState, memoSamples / MEMO_RATE, vuNeedle(memoState == MEMO_RECORDING), memoCount, memoFreeMinutes, memoNote, millis() - hpShownAt < 1500 ? soundVolume() : 0);
  else if (p == PAGE_SETTINGS && flow == FLOW_SCAN) ui.message("Looking for networks"), ui.topTitle("Join a network");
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
  } else if (p == PAGE_SETTINGS && flow == FLOW_SPEAKER) {
    MenuRow rows[6 + Speaker::FOUND];
    static char level[8];
    snprintf(level, sizeof level, "%d%%", speaker.volume);
    const int n = spRowCount();
    for (int i = 0; i < n; i++) {
      const int id = spRowIds[i];
      if (id == 0) rows[i] = {"Speaker", speaker.enabled() ? "On" : "Off", MI_MUSIC, speaker.enabled() ? MK_SWITCH_ON : MK_SWITCH_OFF};
      else if (id == 1) rows[i] = {speaker.name(), speaker.link == Speaker::CONNECTED ? "Connected" : speaker.link == Speaker::CONNECTING ? "Connecting" : speaker.missing ? "No answer" : speaker.failed() ? "Can't connect" : "Tap to test", MI_MUSIC, MK_FORGET}, rows[i].nameFirst = true;
      else if (id == 2) rows[i] = {"Volume", level, MI_NONE, MK_PLAIN};
      else if (id == 4) rows[i] = {"Read answers", speaker.aloud ? "On" : "Off", MI_NONE, speaker.aloud ? MK_SWITCH_ON : MK_SWITCH_OFF};
      else if (id == 3) rows[i] = {speaker.scanning ? "Searching" : speaker.missing ? "No answer" : speaker.known() ? "Find another" : "Find a speaker", "", MI_PLUS, speaker.scanning ? MK_DIM : MK_PLAIN};
      else rows[i] = {speaker.found[id - 10].name, "Tap to connect", MI_MUSIC, MK_PLAIN}, rows[i].nameFirst = true;
    }
    ui.menu(listScroll, "Speaker", rows, n, memoRevealNow);
  } else if (p == PAGE_SETTINGS && flow == FLOW_SPEAKERVOL) {
    ui.onSpeaker = true;
    ui.volume(speaker.volume, false, "", "", true);
  } else if (p == PAGE_SETTINGS && flow == FLOW_COMPUTER) {
    MenuRow rows[1 + Lan::ROWS];
    const bool ranked = !lan.chosen()[0] && pcPaired() > 1;
    static char names[Lan::ROWS][40];
    rows[0] = {"Automatic", pcPaired() > 1 ? "In list order" : "Any paired PC", MI_NONE, lan.chosen()[0] ? MK_SWITCH_OFF : MK_SWITCH_ON};
    for (int i = 0; i < pcCount; i++) {
      const Lan::Pc &c = pcs[i];
      const bool moving = !strcmp(c.id, rowMoving);
      if (ranked && c.paired) snprintf(names[i], sizeof names[i], "%d · %s", i + 1, c.name);
      else strlcpy(names[i], c.name, sizeof names[i]);
      rows[i + 1] = {names[i], !c.paired ? "Pair by USB" : c.connected ? "Connected" : c.seen ? "Available" : net.state() == NET_ONLINE ? "Not found" : "Needs Wi-Fi", MI_PC,
                     !c.paired ? MK_DIM : c.chosen ? MK_SWITCH_ON : MK_SWITCH_OFF, c.paired, moving, moving ? rowOffset : !strcmp(c.id, rowPushed) ? rowPushedBy : 0, moving ? rowGrown : 0};
    }
    ui.menu(listScroll, "Computer", rows, pcCount + 1, memoRevealNow);
  } else if (p == PAGE_SETTINGS && flow == FLOW_LINKS) {
    MenuRow rows[3];
    for (int i = 0; i < 3; i++) {
      const LinkKind k = linkOrder[i];
      const char *id = LINK_IDS[k];
      const bool moving = !strcmp(id, rowMoving), there = k == LINK_USB ? usbUp : k == LINK_WIFI ? lan.linked() : ble.connected();
      rows[i] = {LINK_NAMES[k], linkKind() == k ? "In use" : there ? "Connected" : "Not connected", k == LINK_USB ? MI_USB : k == LINK_WIFI ? MI_WIFI : MI_BLUETOOTH, MK_PLAIN, false,
                 moving, moving ? rowOffset : !strcmp(id, rowPushed) ? rowPushedBy : 0, moving ? rowGrown : 0};
    }
    ui.menu(listScroll, "Hold and drag", rows, 3);
  } else if (p == PAGE_SETTINGS && flow == FLOW_BATTERY) {
    MenuRow rows[Power::ROWS];
    char values[Power::ROWS][32];
    for (int i = 0; i < Power::ROWS; i++) power.value(i, values[i], sizeof values[i]), rows[i] = {Power::name(i), values[i], MI_NONE, MK_PLAIN};
    ui.menu(listScroll, "Battery", rows, Power::ROWS);
  } else if (p == PAGE_SETTINGS && flow == FLOW_PAIRCODE) {
    uint32_t pin = 0;
    ble.confirmWanted(pin);
    char code[12];
    snprintf(code, sizeof code, "%03u %03u", (unsigned)(pin / 1000 % 1000), (unsigned)(pin % 1000));
    ui.pairCode(ble.peer(), code);
  } else if (p == PAGE_SETTINGS && flow == FLOW_PLACE) {
    const bool online = net.state() == NET_ONLINE, own = net.chosenPlace()[0];
    const MenuRow rows[2] = {{"Automatic", !online ? "Needs Wi-Fi" : own ? "From your Wi-Fi" : net.place()[0] ? net.place() : "Looking", MI_NONE, online ? MK_PLAIN : MK_DIM},
                             {"City or ZIP code", !online ? "Needs Wi-Fi" : own ? net.place() : "Search", MI_NONE, online ? MK_PLAIN : MK_DIM}};
    ui.menu(listScroll, "Location", rows, 2);
  } else if (p == PAGE_SETTINGS && flow == FLOW_PLACEFIND) {
    ui.noEye = true;
    ui.keyboard("City or ZIP", typed, false, keyGroup, keyMode, keyHot, "Find");
  } else if (p == PAGE_SETTINGS && flow == FLOW_PLACEWAIT) ui.message("Searching"), ui.topTitle("Location");
  else if (p == PAGE_SETTINGS && flow == FLOW_PLACES) {
    MenuRow rows[PLACES_MAX];
    const int n = net.placeCount();
    for (int i = 0; i < n; i++) rows[i] = {net.placeAt(i).name, net.placeAt(i).region, MI_NONE, MK_PLAIN};
    if (n) ui.menu(listScroll, "Choose a place", rows, n);
    else ui.message(net.placesFailed() ? "No answer" : "Nothing found"), ui.topTitle("Location");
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
    ui.keyboard("Password", typed, !keyShow, keyGroup, keyMode, keyHot);
  } else if (p == PAGE_SETTINGS) {
    const NetState s = net.state();
    char status[40];
    uint16_t color = GREY;
    if (s == NET_ONLINE) snprintf(status, sizeof status, "%s", net.network()), color = MINT;
    else snprintf(status, sizeof status, "%s", s == NET_OFF ? "Off" : s == NET_NO_NETWORK ? "Not set up" : s == NET_CONNECTING ? "Connecting" : "Can't connect");
    (void)color;
    ui.settings(settingsScroll, status, net.place()[0] ? net.place() : "Automatic", net.fahrenheitUnits(), net.is24Hour(), usbOnTop, showUsage, linkName(), linkKind(), linkOrder[0], !ble.enabled() ? "Off" : ble.connected() ? ble.peer() : ble.bondCount() ? "Not connected" : "Not paired", power.text(), power.percent, power.external, computerText(), volumeControl, waitText(sleepAfterS), !speaker.enabled() ? "Off" : speaker.known() ? speaker.name() : "Not set up", waitText(dimAfterS), storageText());
  } else if (!haveData && p != PAGE_HOME) ui.message("Waiting for PC");
  else if (p == PAGE_MEDIA && scrubView) {
    const Art art = {artReady ? artPixels : nullptr, artW, artH};
    ui.scrub(title, artist, mediaSeconds(), mediaLength, mediaCanSeek, &art, mediaLive);
  } else if (p == PAGE_MEDIA) ui.media(title, artist, mediaPlaying, mediaSeconds(), mediaLength, mediaCanSeek, mediaLive);
  else if (p == PAGE_HOME) wall.windDeg = windDegrees(wall.wind), ui.clock(wall, timerTotalS ? timerSeconds() : -1, timerTotalS, timerRunning, showUsage && (usage.fiveHour >= 0 || usage.sevenDay >= 0) ? &usage : nullptr),
      ui.linkSymbols(power.external, usbUp && !useLan(), ble.connected(), (unread > 0) + (claude->count(2) > 0), showUsage && (usage.fiveHour >= 0 || usage.sevenDay >= 0), wifiSign());
  else ui.stats(stats);
  if ((p != PAGE_SETTINGS || flow == FLOW_NONE) && !(p == PAGE_HOME && (timerView || calendarView))) ui.topLine(unread, haveData && p == PAGE_STATS ? wall.time : "", p == PAGE_STATS, p == PAGE_HOME && !overClock() ? claude->count(2) : 0, p == PAGE_HOME && forecastView);
}

void drawPanel(uint16_t *into, Panel which) {
  Drawing drawing(into);
  Ui &ui = drawing.ui;
  if (which == PANEL_QUICK && adjusting) ui.adjust("Brightness", brightness, true, CREAM);
  else if (which == PANEL_QUICK && noteOpen) ui.noteText(openNote, noteLines, noteLineCount, noteLineScroll);
  else if (which == PANEL_QUICK) ui.quickPanel(notes, noteCount, vibrate, quiet, linkName(), linkKind(), power.percent, power.external, noteScroll, noteSwiped, memoRevealNow);
  else {
    int list[PAGE_COUNT];
    const int n = shownPages(list);
    ui.radial(launcherSelected, list, n, dial.page >= 0 ? &dial : nullptr);
  }
}

// What the screen is about: when that changes in one go, the old view fades into the new one. What slides or glides in counts as the same.
int viewNow(bool over = true) {  // over: with what comes over a page
  if (over && ringing) return 1;
  if (over && askShown) return 2;
  if (over && showNote) return 3;
  if (panel) return 10 + panel + (panel == PANEL_QUICK ? adjusting ? 10 : noteOpen ? 20 : 0 : 0);
  if (over && showVolume) return 4;
  int part = 0;
  if (page == PAGE_HOME) part = timerView ? alarmEditing ? 3 : alarmTab ? 2 : 1 : forecastView ? 4 : calendarView ? 5 : 0;
  else if (page == PAGE_CLAUDE) part = talking ? 9 : claudeView != CV_TALK ? claudeView : claude->hasText() && claude->state != Claude::PROBLEM ? 8 : 0;
  else if (page == PAGE_SETTINGS) part = flow == FLOW_NONE || listFlow() ? 0 : 1 + flow;
  else if (page == PAGE_MEMO) part = memoView;
  else if (page == PAGE_MEDIA) part = haveData ? 1 + scrubView : 0;
  else if (page == PAGE_SCROLL) part = pcKeys;
  else if (page == PAGE_CAMERA) part = cameraReview;
  else if (page == PAGE_STATS) part = haveData;
  return 1000 * (page + 1) + part;
}
uint16_t *fadeFrame = nullptr;  // the view that is left
uint32_t fadeAt = 0;            // when it began, 0 = no fade. Odd, so it can be a moment from now
uint32_t fadeStep() { return min((uint32_t)(32 * easeOut(max((int32_t)(millis() - fadeAt), (int32_t)0) / (float)FADE_MS)), (uint32_t)32); }
void present();
bool comesOver(int view) { return view >= 2 && view <= 4; }  // a request, a notification, the volume
void fadeBegin() {  // before the new view is drawn
  const int now = viewNow();
  if (now != viewShown) catchUp();
  const bool old = frameOld;
  frameOld = false;
  if (now == viewShown) return;
  if (old && comesOver(now)) {  // something came during the slide: first the page it comes over
    if (panel) drawPanel(frame, panel);
    else drawPage(frame, page);
  }
  const bool jump = viewShown != 0;
  viewShown = now;
  switches.clear();
  pressX = pressY = -1;  // that was on the view before
  if (!jump || !fadeFrame) return;
  if (fadeAt) {  // in the middle of one: from what is seen now
    const uint32_t k = fadeStep();
    for (int i = 0; i < SCREEN * SCREEN; i++) fadeFrame[i] = Display::mixed(fadeFrame[i], frame[i], k);
  } else memcpy(fadeFrame, frame, SCREEN * SCREEN * 2);
  fadeAt = millis() | 1, fadeUs = fadePictures = fadeOther = fadeDraws = 0;
  state->onScreen.forget();  // so nothing goes out as it is drawn
}
void fadeDraw() {
  if (!fadeAt) return;
  const uint32_t t0 = micros(), k = fadeStep();
  if (k >= 32) {
    fadeAt = 0;
    state->onScreen.forget();
    return present();
  }
  blendShow(fadeFrame, frame, k);
  fadeUs = max(fadeUs, (uint32_t)(micros() - t0)), fadePictures++;
}

void draw() {
  if (!frame) return;
  const uint32_t fadeWas = fadeAt;
  fadeBegin();
  switches.moving = false;
  if (ringing || showNote || askShown) {
    Drawing drawing(frame);
    if (ringing) drawing.ui.ringing(ringLabel);
    else if (Asking *a = askShown ? claude->first() : nullptr) {
      int waiting = 0;
      for (const Asking &b : claude->asked) waiting += b.ready();
      drawing.ui.ask(a->session, a->why, a->lines, a->lineCount, askScroll, a->whole, askEnd, waiting);
    }
    else drawing.ui.notePopup(notes[0]);
  } else if (panel) {
    drawPanel(frame, panel);
  } else if (showVolume) {
    Drawing drawing(frame);
    if (volume >= 0) drawing.ui.volume(volume, muted, mediaPlaying ? title : "", artist, false, volumeRing);
    else drawing.ui.message("Volume");  // the PC has not reported a level
    drawing.ui.topLine(unread, "");
  } else {
    drawPage(frame, page);
  }
  if (switches.moving) dirty = true;
  if (fadeAt != fadeWas) fadeAt = millis() | 1;  // it starts now that the new view is there
  if (!fadeAt) present();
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
  if (side) return 0x40000000u | Ui::agentColor << 13 | page << 8 | linkUp << 4 | 1;
  uint32_t h = 2166136261u;
  h = (h ^ (uint32_t)noteCount) * 16777619u;
  h = (h ^ (vibrate | quiet << 1 | adjusting << 2 | linkUp << 3)) * 16777619u;
  if (adjusting) h = (h ^ (uint32_t)brightness) * 16777619u;
  h = (h ^ (uint32_t)(power.external ? 200 : power.percent)) * 16777619u;
  for (int i = 0; i < 2 && i < noteCount; i++) h = mix(mix(h, notes[i].app), notes[i].title) ^ notes[i].seen;
  return h | 1;
}

bool sideIsReady(int side) {
  const uint32_t want = sideWant(side);
  return want && sideKey[side] == want;
}

void drawSide(int side) {
  const uint32_t tick = Ui::tickMs;
  const bool ticking = Ui::ticking;
  Ui::tickMs = 0;  // it slides in with its long names at their start
  if (panel) drawPage(sideFrame[side], page);
  else {
    if (side) launcherSelected = page;
    drawPanel(sideFrame[side], side ? PANEL_LAUNCHER : PANEL_QUICK);
  }
  Ui::tickMs = tick, Ui::ticking = ticking;
}

void slideBegin() {
  slideSideways = false;
  sliding = slideHeld = true;
  slideX = slideTarget = slideSpeed = 0;
  showVolume = showNote = false;
}

// Swiping the forecast or the timer away: it follows the finger either way, and the clock is revealed where it was.
void slideBeginSideways() {
  sliding = slideHeld = slideSideways = true;
  slideX = slideTarget = slideSpeed = 0;
  showVolume = showNote = false;
}

// The notification that came over the page: the same, and what it came over is revealed.
void noteAwayBegin() {
  noteAway = 0;
  awaySign = 0;
  slideBeginSideways();
}

ClaudeView claudeUnder() { return claudeView == CV_LIST ? CV_TALK : claudeView == CV_ABOUT ? CV_SESSION : CV_LIST; }

// The clock, drawn without the forecast or timer on top of it.
void drawClockUnder(uint16_t *into) {
  if (notePopup()) {  // under a notification that came: what is open
    const uint32_t tick = Ui::tickMs;
    const bool ticking = Ui::ticking;
    Ui::tickMs = 0;
    if (panel) drawPanel(into, panel);
    else drawPage(into, page);
    Ui::tickMs = tick, Ui::ticking = ticking;
    return;
  }
  if (panel) {  // under an open notification: the list
    const uint32_t tick = Ui::tickMs;
    const bool ticking = Ui::ticking;
    Ui::tickMs = 0, noteOpen = false;
    drawPanel(into, PANEL_QUICK);
    Ui::tickMs = tick, Ui::ticking = ticking, noteOpen = true;
    return;
  }
  if (page == PAGE_CAMERA) {  // under the photo: the camera
    const bool review = cameraReview;
    cameraReview = false;
    drawPage(into, PAGE_CAMERA);
    cameraReview = review;
    return;
  }
  if (page == PAGE_CLAUDE) {  // under a view of it: the one before
    const ClaudeView view = claudeView;
    const uint32_t tick = Ui::tickMs;
    const bool ticking = Ui::ticking;
    Ui::tickMs = 0;
    claudeView = claudeUnder();
    drawPage(into, PAGE_CLAUDE);
    claudeView = view, Ui::tickMs = tick, Ui::ticking = ticking;
    return;
  }
  if (alarmEditing) {  // under an alarm that is being set: the list
    alarmEditing = false;
    drawPage(into, PAGE_HOME);
    alarmEditing = true;
    return;
  }
  const bool forecast = forecastView, timer = timerView, calendar = calendarView;
  forecastView = timerView = calendarView = false;
  drawPage(into, PAGE_HOME);
  forecastView = forecast, timerView = timer, calendarView = calendar;
}

void drawTab() {  // the alarms while the timer is shown, or the timer
  const uint32_t tick = Ui::tickMs;
  const bool ticking = Ui::ticking;
  Ui::tickMs = 0, alarmTab = !alarmTab;
  drawPage(tabFrame, PAGE_HOME);
  Ui::tickMs = tick, Ui::ticking = ticking, alarmTab = !alarmTab;
  tabReady = true, tabAt = millis();
}
void setAway(AwayTo to) {
  if ((to == AWAY_LIST) != (awayTo == AWAY_LIST)) clockUnderReady = false;
  awayTo = to;
}

// Let go: settle on what is right or below (1), left or above (-1), or back (0).
void slideRelease(int step) {
  slideHeld = false;
  slideTarget = -step * SCREEN;
  if (step) haptic(EFFECT_TICK);
}

void slideTo(int step) {
  if (covered() || sliding) return;
  if (!panelStepAllowed(step)) return;
  slideBegin();
  slideRelease(step);
}

void claudeBack();
void slideFinish() {
  catchUp();
  if (slideSideways && noteAway >= 0) {
    const bool away = slideTarget != 0, another = showNote;  // another: it came during the slide
    if (away && noteAway < noteCount) notes[noteAway].seen = true;
    if (!away) showNote = true, noteShownAt = millis();
    noteAway = -1;
    slideSideways = sliding = false;
    viewShown = viewNow(!away), frameOld = away;
    if (away || another) notesChanged();
    dirty = true;
    return;
  }
  if (slideSideways) {
    if (slideTarget != 0 && panel) noteOpen = false;  // a notification: the others are left
    else if (slideTarget != 0 && timerView && awayTo == AWAY_TAB) alarmTab = !alarmTab, std::swap(frame, tabFrame);  // that one now holds what was left
    else if (slideTarget != 0 && timerView && awayTo == AWAY_LIST) alarmEditing = false, clockUnderReady = false;
    else if (slideTarget != 0 && page == PAGE_CLAUDE) claudeBack();
    else if (slideTarget != 0) forecastView = timerView = calendarView = cameraReview = false;  // away: the clock (or the camera) is what is left
    if (slideToPage) page = slidePage, slideToPage = false, clockUnderReady = false;
    slideSideways = false;
    sliding = false;
    viewShown = viewNow(false), frameOld = true;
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
  viewShown = viewNow(false), frameOld = true;  // it came in by itself
  dirty = true;  // with what changed meanwhile
}

// Between the timer and the alarms: the two move side by side, under their names, which stay where they are.
void tabsDraw() {
  if (!tabFrame || !tabStrip) return;
  const uint32_t t0 = micros();
  if (!tabReady) drawTab();
  const int shift = constrain((int)lroundf(slideX), -SCREEN, SCREEN), n = abs(shift);
  const uint16_t *a = shift < 0 ? frame : tabFrame, *b = shift < 0 ? tabFrame : frame;  // the left one and the right one
  const int cut = shift < 0 ? n : SCREEN - n;  // how much of the left one is past the edge
  constexpr int TOP = Ui::TABS_TOP, ROWS = Ui::TABS_ROWS;
  const int from = Ui::tabsLeft() - 1, to = SCREEN - from;  // where the pages have the names
  for (int y = 0; y < ROWS; y++) {
    uint16_t *out = tabStrip + y * SCREEN;
    memcpy(out, a + (TOP + y) * SCREEN + cut, (SCREEN - cut) * 2);
    memcpy(out + SCREEN - cut, b + (TOP + y) * SCREEN, cut * 2);
    for (const int at : {from - cut, from - cut + SCREEN}) {
      const int x0 = max(at, 0), x1 = min(at + to - from, SCREEN);
      if (x1 > x0) memset(out + x0, 0, (x1 - x0) * 2);
    }
  }
  Ui names(tabStrip - TOP * SCREEN);
  names.onlyRows(TOP, TOP + ROWS);
  names.timerTabs(alarmTab ? 1 - shift / (float)SCREEN : -shift / (float)SCREEN);
  state->onScreen.forget();
  screen.area(0, 0, SCREEN, SCREEN);
  for (int y = 0; y < SCREEN; y += Display::ROWS) {
    uint16_t *out = screen.buffer();
    for (int k = y; k < y + Display::ROWS; k++, out += SCREEN) {
      if (k >= TOP && k < TOP + ROWS) {
        Display::put(out, tabStrip + (k - TOP) * SCREEN, SCREEN);
        continue;
      }
      Display::put(out, a + k * SCREEN + cut, SCREEN - cut);
      Display::put(out + SCREEN - cut, b + k * SCREEN, cut);
    }
    screen.send(Display::ROWS * SCREEN);
  }
  screen.wait();
  slideUs = micros() - t0;
}

void slideDraw() {
  if (!frame || !sideFrame[0] || !sideFrame[1] || !clockFrame) return;
  const uint32_t t0 = micros();
  catchUp();
  if (slideSideways && noteAway < 0 && timerView && !panel && awayTo == AWAY_TAB) return tabsDraw();
  if (slideSideways) {  // the page slides off to one side, the clock stays put and shows where it left
    const int shift = constrain((int)lroundf(slideX), -SCREEN, SCREEN);
    if (!clockUnderReady) {  // it is normally drawn ahead of time, while idle; this is only if it was not
      drawClockUnder(clockFrame);
      clockUnderReady = true;
    }
    state->onScreen.forget();
    screen.area(0, 0, SCREEN, SCREEN);
    for (int y = 0; y < SCREEN; y += Display::ROWS) {
      uint16_t *out = screen.buffer();
      for (int k = 0; k < Display::ROWS; k++, out += SCREEN) {
        const uint16_t *page = frame + (y + k) * SCREEN, *clock = clockFrame + (y + k) * SCREEN;
        if (shift >= 0) {
          Display::put(out, clock, shift);
          Display::put(out + shift, page, SCREEN - shift);
        } else {
          Display::put(out, page - shift, SCREEN + shift);
          Display::put(out + SCREEN + shift, clock + SCREEN + shift, -shift);
        }
      }
      screen.send(Display::ROWS * SCREEN);
    }
    screen.wait();
    slideUs = micros() - t0;
    return;
  }
  const int offset = constrain((int)lroundf(slideX), -SCREEN, SCREEN), side = offset < 0;
  if (offset && !sideIsReady(side)) {  // normally drawn ahead of time, while idle; this is only if it was not
    drawSide(side);
    sideKey[side] = sideWant(side);
  }
  // Both pages go straight to the screen, a few rows at a time.
  state->onScreen.forget();
  screen.area(0, 0, SCREEN, SCREEN);
  for (int y = 0; y < SCREEN; y += Display::ROWS) {
    uint16_t *out = screen.buffer();
    for (int k = 0; k < Display::ROWS; k++) {
      const int from = y + k - offset;
      Display::put(out + k * SCREEN, from < 0 ? sideFrame[0] + (from + SCREEN) * SCREEN
                                   : from < SCREEN ? frame + from * SCREEN : sideFrame[1] + (from - SCREEN) * SCREEN, SCREEN);
    }
    screen.send(Display::ROWS * SCREEN);
  }
  screen.wait();
  slideUs = micros() - t0;
}

void updateBacklight() {
  int &current = backlight;
  const int bright = fullLight();
  const bool asks = ringing || askShown || showNote || talking;  // it wants to be seen, for as long as it shows
  const bool lit = asks || !dimAfterS || millis() - usedAt < dimAfterS * 1000u;
  int target = checking || dark ? 0 : lit ? bright : max(bright / 25, 4);  // less cannot be read
  if (target != current) ledcWrite(PIN_BACKLIGHT, current = target);
}

void sendKey(uint16_t usage) {
  if (keysByBle()) return ble.consumer(usage);
  if (!hid.ready() || useLan()) {  // over Wi-Fi the knob is no keyboard: the computer's program does it
    if (lan.linked()) hostf("KEY %x", usage);
    return;
  }
  consumer.press(usage);
  consumer.release();
}

// The touch chip is read by its own task, when it signals a new reading, so a quick tap is not missed while the screen is being redrawn: the loop is told what the finger is doing now, and that it touched even if it has already lifted.
struct {
  volatile bool valid = false, down = false, sawDown = false;
  volatile int x = 0, y = 0, sawX = 0, sawY = 0;
  volatile bool swipe = false;  // the chip itself saw a vertical swipe during this touch (it keeps tracking when ours loses the start)
} touchNow;

FingerPath fingerPath;
portMUX_TYPE fingerLock = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t touchHandle = nullptr;

void IRAM_ATTR touchSignal() {
  touchSignalUs = micros();
  touchSignals = touchSignals + 1;
  BaseType_t woken = pdFALSE;
  if (touchHandle) vTaskNotifyGiveFromISR(touchHandle, &woken);
  if (woken) portYIELD_FROM_ISR();
}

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
  touchHandle = xTaskGetCurrentTaskHandle();
  pinMode(PIN_TOUCH_INT, INPUT_PULLUP);
  attachInterrupt(PIN_TOUCH_INT, touchSignal, FALLING);
  uint32_t readAt = millis();
  for (;;) {
    // It signals about every 10 ms while a finger is there. The waits are a safety net, short until the first signal shows that it works.
    const bool signalled = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(!touchSignals ? 5 : touchNow.down ? 15 : 30));
    const uint32_t us = signalled ? touchSignalUs : micros();
    bool down;
    int x, y;
    uint8_t gesture;
    if (readTouchChip(down, x, y, gesture)) {
      readAt = millis();
      portENTER_CRITICAL(&fingerLock);
      if (down && !touchNow.down) fingerPath.clear();
      if (down) fingerPath.add(us, x, y);
      portEXIT_CRITICAL(&fingerLock);
      if (gesture == 1 || gesture == 2) touchNow.swipe = true;
      if (down) {
        if (!touchNow.down) touchNow.sawX = x, touchNow.sawY = y, touchNow.sawDown = true, touchNow.swipe = false;  // where it first landed
        touchNow.x = x, touchNow.y = y;
      }
      touchNow.down = down;
      touchNow.valid = true;
    } else if (touchNow.down && millis() - readAt > 150) {
      touchNow.down = false;  // it stopped answering: the finger is not left on the screen
    }
  }
}

constexpr uint32_t FINGER_DELAY_US = 5000;
bool readTouch(bool &down, int &x, int &y, float &vx, float &vy) {  // vx, vy: pixels a second, left as they were once it lifts
  if (!touchNow.valid) return false;
  down = touchNow.down;
  x = touchNow.x, y = touchNow.y;
  if (down) {
    portENTER_CRITICAL(&fingerLock);
    const FingerPath path = fingerPath;
    portEXIT_CRITICAL(&fingerLock);
    float fx, fy;
    if (path.where(micros() - FINGER_DELAY_US, fx, fy)) x = constrain((int)lroundf(fx), 0, SCREEN - 1), y = constrain((int)lroundf(fy), 0, SCREEN - 1);
    path.speed(vx, vy);
    if (usbOnTop) vx = -vx, vy = -vy;
  }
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
  if (linkUp || panel || sliding || covered()) return false;
  if (page == PAGE_HOME) return !overClock();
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

// One step back in the pages under Settings: a swipe sideways, or the first entry of a list.
void settingsBack() {
  memoRevealed = false;
  switch (flow) {
    case FLOW_SPEAKERVOL: flow = FLOW_SPEAKER, listSelected = 2; break;
    case FLOW_PAIRCODE: ble.confirm(false), flow = FLOW_BT; break;  // refused: back to the list
    case FLOW_PLACES:
    case FLOW_PLACEWAIT: flow = FLOW_PLACEFIND; break;  // what was typed is still there
    case FLOW_PLACEFIND: flow = FLOW_PLACE, typed[0] = 0, listSelected = 1; break;
    case FLOW_PASSWORD: flow = chosen >= 0 ? FLOW_LIST : FLOW_SECURITY, listSelected = max(chosen, 0); break;
    case FLOW_SECURITY: flow = FLOW_NAME, strlcpy(typed, hiddenName, sizeof typed); break;  // back to the name that was typed
    case FLOW_NAME: flow = FLOW_LIST, listSelected = net.foundCount(); break;
    case FLOW_LIST:
    case FLOW_SCAN: flow = FLOW_WIFI, listSelected = wifiRowCount() - 1; break;  // on "Join a network"
    default: flow = FLOW_NONE;
  }
  if (listFlow()) listSelected = constrain(listSelected, 0, max(flowCount() - 1, 0)), listScroll = listSelected;
}

void dialDrop() {
  if (!dialHeld) return;
  dialHeld = false;
  int list[PAGE_COUNT];
  const int n = shownPages(list);
  if (dial.over >= 0 && dial.over < n && list[dial.over] != dial.page) {
    dialSwap(pageOrder, dial.page, list[dial.over]);
    settings.putBytes("pageOrder", pageOrder, sizeof pageOrder);
    sideKey[1] = 0;  // the menu kept ready at the side has the old order
    haptic(EFFECT_CLICK);
  }
}
void dialTick() {
  static Settle grown, moves[PAGE_COUNT][2];
  if (dial.page < 0) return;
  if (panel != PANEL_LAUNCHER) {
    dial.page = -1, dialHeld = false;
    return;
  }
  int list[PAGE_COUNT];
  const int n = shownPages(list);
  int from = 0;
  for (int i = 0; i < n; i++)
    if (list[i] == dial.page) from = i;
  if (dialHeld) {
    int over = Ui::radialHit(dialX, dialY, n);
    if (over < 0 || over >= n) over = from;  // in the middle or off the edge: back to its own
    if (over != dial.over) dial.over = over, haptic(EFFECT_TICK), dirty = true;
    lastActivity = millis();
    const int other = list[over];
    list[over] = dial.page, list[from] = other;
  }
  const float goal = dialHeld ? 1 : 0;
  if (grown.step(dial.grown, goal, millis())) dirty = true;
  bool still = dial.grown == goal;
  for (int i = 0; i < n; i++) {
    float x, y;
    Ui::radialPlace(i, n, x, y);
    float &nowX = dial.x[list[i]], &nowY = dial.y[list[i]];
    const bool held = dialHeld && list[i] == dial.page;
    if (held) x = dialX, y = dialY;
    Settle *move = moves[list[i]];
    if (held) {
      if (x != nowX || y != nowY) dirty = true;
      nowX = x, nowY = y, move[0] = move[1] = Settle();
      continue;
    }
    const bool across = move[0].step(nowX, x, millis(), 1), down = move[1].step(nowY, y, millis(), 1);  // to the pixel
    if (across || down) still = false, dirty = true;
  }
  if (!dialHeld && still) dial.page = -1, dirty = true;
}

void claudeBack() {  // one step back in the views of the Claude page
  claudeView = claudeUnder();
  clockUnderReady = false;
  stopAskedAt = 0;
}

// A tap on the timer's screens, if it is about the alarms or the names at the top.
bool alarmTap(int x, int y) {
  if (alarmEditing) {
    const int hit = Ui::alarmEditHit(x, y, net.is24Hour());
    if (hit == 0 || hit == 1) alarmField = hit;
    else if (hit >= 2 && hit <= 8) alarmDraft.days ^= 1 << (hit - 2);
    else if (hit == 10) alarmDraft.hour = (alarmDraft.hour + 12) % 24;
    else if (hit == 9) {
      alarmDraft.on = 1;
      alarmEditing = false;
      alarmsChanged(alarms.put(alarmDraft));
      reportSettings();
    }
  } else if (const int tab = Ui::timerTabHit(x, y); tab >= 0) {
    if (tab != alarmTab) {  // the same slide as a swipe
      setAway(AWAY_TAB);
      slideBeginSideways();
      slideHeld = false, slideTarget = tab ? -SCREEN : SCREEN;
    }
  } else if (!alarmTab) {
    return false;
  } else {
    const int hit = Ui::listHit(y, alarmSelected, alarms.count + 1);
    if (memoRevealed) {
      if (hit == alarmSelected && Ui::memoDeleteHit(x, y) && hit < alarms.count) alarms.remove(alarms.at[hit].id), memoRevealNow = 0, alarmsChanged(), reportSettings();
      memoRevealed = false;  // any other tap puts the button away
    } else if (hit >= 0 && hit != alarmSelected) {
      alarmSelected = hit;
    } else if (hit >= 0 && hit < alarms.count && x > 236) {  // its switch
      alarms.at[hit].on ^= 1;
      alarmsChanged();
      reportSettings();
    } else if (hit >= 0) {
      alarmOpen(hit);
    }
  }
  lastActivity = millis();
  dirty = true;
  return true;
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
    const int button = Ui::quickHit(x, y), hit = button < 0 && !noteOpen ? Ui::noteHit(y, noteTop, noteCount) : -1;
    if (noteOpen) return;  // it is swiped away
    if (memoRevealed) {  // the red button, or any other tap, which puts it away
      memoRevealed = false;
      if (hit >= 0 && hit == noteSwiped && Ui::noteDeleteHit(x, hit - noteTop)) memoRevealNow = 0, noteDelete(hit);
      haptic(EFFECT_CLICK);
      dirty = true;
      return;
    }
    if (hit >= 0) {
      if (hit < noteCount) noteRead(hit);
      else noteCount = 0, notesChanged();
      haptic(EFFECT_CLICK);
      return;
    }
    if (button < 0) return;
    if (button == 0) adjusting = true;
    if (button == 1) settings.putBool("vibrate", vibrate = !vibrate);
    if (button == 2) settings.putBool("quiet", quiet = !quiet);
    if (button == 3) sleepAskedAt = millis() | 1;
  }
  haptic(EFFECT_CLICK);
  dirty = true;
}

// The list on the screen, if there is one: what a finger moves.
struct ShownList { int *selected = nullptr; float *scroll = nullptr; Glide *glide = nullptr; int first = 0, last = 0, step = Ui::SETTING_STEP; bool ticks = true; };
ShownList shownList() {
  ShownList l;
  if (askShown) l = {&askTop, &askScroll, &askGlide, 0, claude->first() ? Ui::scrollRange(claude->first()->lineCount, Ui::ASK_LINES) : 0, Ui::ASK_STEP, false};
  else if (panel) {
    if (panel != PANEL_QUICK || adjusting) return l;
    const int range = noteOpen ? Ui::scrollRange(noteLineCount, Ui::NOTE_SHOWN) : noteCount ? Ui::scrollRange(noteCount + 1, 2) : 0;
    if (!range) return l;
    if (noteOpen) l = {&noteLineTop, &noteLineScroll, &noteLineGlide, 0, range, Ui::READ_STEP, false};
    else l = {&noteTop, &noteScroll, &noteGlide, 0, range, Ui::NOTE_STEP};
  } else if (alarmListShown()) l = {&alarmSelected, &alarmScroll, &alarmGlide, 0, alarms.count};
  else if (page == PAGE_HOME && calendarView) l = {&calendarMonth, &calendarScroll, &calendarGlide, -Ui::MONTHS_EACH_WAY, Ui::MONTHS_EACH_WAY, Ui::MONTH_STEP};
  else if (page == PAGE_CLAUDE && claudeView == CV_LIST) l = {&sessSelected, &sessScroll, &sessGlide, 0, sessRows() - 1};
  else if (page == PAGE_CLAUDE && claudeView == CV_SESSION) l = {&histTop, &histScroll, &histGlide, 0, Ui::scrollRange(claude->history.lineCount, Ui::READ_LINES), Ui::READ_STEP, false};
  else if (page == PAGE_CLAUDE && claudeView != CV_TALK) return l;
  else if (page == PAGE_CLAUDE) l = {&readTop, &readScroll, &readGlide, 0, Ui::scrollRange(claude->lineCount, Ui::READ_LINES), Ui::READ_STEP, false};
  else if (page == PAGE_MEMO && memoView == MV_LIST) l = {&memoSelected, &memoScroll, &memoGlide, 0, memoListCount - 1};
  else if (page == PAGE_SETTINGS && listFlow()) l = {&listSelected, &listScroll, &listGlide, Ui::LIST_BACK, flowCount() - 1};
  else if (page == PAGE_SETTINGS && flow == FLOW_NONE) l = {&settingsSelected, &settingsScroll, &settingsGlide, 0, Ui::SETTING_COUNT - 1};
  l.last = max(l.last, l.first);
  return l;
}

void pollTouch() {
  static bool wasDown = false, moved = false;
  static int startX, startY, lastX, lastY;
  static uint32_t startMs;
  static enum { NO_DRAG, DRAG_PANEL, DRAG_NOTHING, DRAG_RING, DRAG_PAD, DRAG_KEYS, DRAG_AWAY, DRAG_MEMO, DRAG_LIST, DRAG_FORECAST, DRAG_REVEAL, DRAG_ROW, DRAG_PAGE } drag;
  static float listBase = 0;  // where the list was when a finger started dragging it
  static int listFromY = 0, listLastY = 0;
  static uint32_t listMovedAt = 0;
  static int dragY, dragX;  // where the drag began
  static float vx;
  static int padX, padY;  // the last place on the touchpad
  static float vy;   // pixels a second
  static int fallbackStep = 0;  // a touch that began in a panel band: -1 the notifications, 1 the menu; the chip's own swipe can still open it
  static uint32_t fallbackUntil = 0, settleUntil = 0;
  bool down;
  int x, y;
  if (wakeTouch) {
    touchNow.sawDown = touchNow.swipe = false;
    if (!touchNow.down && millis() - wokeAt > 250) wakeTouch = false;
    return;
  }
  if (!readTouch(down, x, y, vx, vy)) return;
  const bool popup = showNote && !covered();  // the page under it gets no touches
  fingerDown = down;
  pressHeld = down && (!wasDown || (drag == NO_DRAG && !moved && hypotf(x - startX, y - startY) < DRAG_START_MOVE));
  if (down && !wasDown) pressX = x, pressY = y;
  if (!down) edgeTouch = false;
  else if (!wasDown) {  // a band is switched off while its own panel is showing: the notifications have their own content at the top, the menu at the bottom
    edgeTouch = (y <= EDGE_TOP && panel != PANEL_QUICK) || (y >= EDGE_BOTTOM && panel != PANEL_LAUNCHER);
  }
  if (down) {
    lastX = x;
    lastY = y;
  }
  if (down && !wasDown) {
    startX = x;
    startY = y;
    startMs = millis();
    moved = false;
    drag = NO_DRAG;
    if (sliding) slideFinish();
    if (const ShownList l = shownList(); l.glide && l.glide->flying && !ringing) {  // a touch stops a list that is flying, and does no more
      *l.selected = constrain((int)lroundf(*l.scroll), l.first, l.last);
      l.glide->flying = false, l.glide->speed = 0, l.glide->end = 0;
      moved = true;
      dirty = true;
    }
    fallbackStep = 0;
    if (!panel && !covered()) {
      if (y <= EDGE_TOP) fallbackStep = -1;
      else if (y >= EDGE_BOTTOM) fallbackStep = 1;
    }
    // Right at the rim the chip's first readings jump about: the touch starts from the first steady one.
    settleUntil = hypotf(x - 180, y - 180) > 160 ? millis() + 60 : 0;
    if (page == PAGE_MEDIA && scrubView && !panel && !popup && mediaCanSeek && title[0] && y > EDGE_TOP && y < EDGE_BOTTOM && Ui::scrubTouch(x, y, mediaLength) >= 0) drag = DRAG_RING;  // a finger on the ring moves the position
  }
  if (down && wasDown && drag == NO_DRAG && millis() < settleUntil) startX = x, startY = y;
  if (down && !wasDown && page == PAGE_CAMERA && !cameraReview && !panel && !popup && !covered() && !edgeTouch) {  // a wedge lights as the finger lands
    const int w = Ui::cameraShutterHit(x, y) ? 4 : Ui::cameraTimerHit(x, y) ? 0 : -1;
    if (w >= 0) cameraPressed = w, dirty = true;
  }
  if (down && !wasDown && drag == NO_DRAG && page == PAGE_SCROLL && !pcKeys && !panel && !popup && !covered() && y > EDGE_TOP && y < EDGE_BOTTOM && hypotf(x - 180, y - 180) < PAD_RADIUS) {
    drag = DRAG_PAD;  // a finger on the touchpad: the swipes for the panel and menu start outside it
    padX = x;
    padY = y;
  }
  if (down && !wasDown && drag == NO_DRAG && page == PAGE_CLAUDE && !panel && !popup && !covered() && !memoBusy && !talking && !moved && claude->online &&
      claude->state != Claude::THINKING && claude->state != Claude::WORKING && claudeView != CV_LIST && claudeView != CV_USAGE &&
      Ui::talkHit(x, y, sessionView() || (claude->hasText() && claude->state != Claude::PROBLEM))) {
    drag = DRAG_MEMO;  // the same for a question: it listens until the finger lifts
    edgeTouch = false;
    fallbackStep = 0;
    talkStart();
    haptic(EFFECT_CLICK);
    dirty = true;
  }
  if (down && !wasDown && drag == NO_DRAG && page == PAGE_MEMO && memoView == MV_RECORD && !panel && !popup && !covered() && !memoBusy && y > EDGE_TOP && y < EDGE_BOTTOM && Ui::memoHit(x, y)) {
    drag = DRAG_MEMO;  // a finger on the button: it records until it lifts
    memoStart();
    haptic(EFFECT_CLICK);
    dirty = true;
  }
  if (down && !wasDown && drag == NO_DRAG && ((page == PAGE_SETTINGS && typingFlow()) || (page == PAGE_SCROLL && pcKeys)) && !panel && !popup && !covered() &&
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
    // a finger dragging a list: it follows
    if (const ShownList l = shownList(); l.glide && l.glide->held && y != listLastY) {
      listLastY = y;
      listMovedAt = millis();
      *l.scroll = Glide::pulled(listBase - (y - listFromY) / (float)l.step, l.first, l.last);
      const int to = constrain((int)lroundf(*l.scroll), l.first, l.last);
      if (to != *l.selected) *l.selected = to, l.ticks ? haptic(EFFECT_TICK) : (void)0;
      dirty = true;
    }
    moved = true;
    lastActivity = millis();
  } else if (down) {
    if (drag == NO_DRAG && !ringing && !popup && max(abs(x - startX), abs(y - startY)) > DRAG_START_MOVE && abs(y - startY) > abs(x - startX) &&
        (startY > EDGE_TOP || (panel && !askShown)) && startY < (panel && !askShown && !noteOpen ? 230 : EDGE_BOTTOM) &&  // under the cards a swipe up closes the panel
        shownList().glide) {
      drag = DRAG_LIST;  // from the middle of a list, up and down moves along it; the panels come from the edges
      if (const ShownList l = shownList(); l.glide) listBase = *l.scroll, l.glide->held = true;
      listFromY = listLastY = y;
      listMovedAt = millis();
      memoRevealed = false;  // scrolling puts a revealed delete button away
      moved = true;
    }
    if (drag == NO_DRAG && !moved && millis() - startMs > 450 && panel == PANEL_LAUNCHER && !popup && !sliding && !ringing && !askShown && dial.page < 0) {
      int list[PAGE_COUNT];
      const int n = shownPages(list), hit = Ui::radialHit(startX, startY, n);  // held: it can change places with another
      if (hit >= 0 && hit < n) {
        dialTake(list[hit], hit, x, y);
        drag = DRAG_PAGE;
        haptic(EFFECT_CLICK);
        dirty = true;
      }
    }
    if (drag == NO_DRAG && !moved && millis() - startMs > 450 && page == PAGE_SETTINGS && (flow == FLOW_COMPUTER || flow == FLOW_LINKS) && !panel && !popup && !covered() && !memoRevealed && !rowMoving[0] && rowLast() > rowFirst()) {
      const int hit = Ui::listHit(startY, listSelected, flowCount());  // held: it can be moved to another place in the order
      if (hit >= rowFirst() && hit <= rowLast()) {
        drag = DRAG_ROW;
        rowTake(hit, y);
      }
    }
    if (drag == NO_DRAG && !covered() && (edgeTouch ? (abs(y - startY) >= 8 || abs(x - startX) >= 36)  // along the edge a finger first slides sideways a little: wait for a real direction
                                                                                              : max(abs(x - startX), abs(y - startY)) > DRAG_START_MOVE)) {
      dragY = edgeTouch ? startY : y;  // the panel follows from where the finger first touched
      // From an edge, a swipe that goes the right way and is at least half as much up or down as sideways counts: a finger often
      // starts a little crooked, and a round screen's edge curves away.
      const bool toPanel = (startY >= EDGE_BOTTOM && y < startY) || (startY <= EDGE_TOP && y > startY);
      const bool crooked = edgeTouch && toPanel && abs(y - startY) * 2 >= abs(x - startX);
      if (abs(x - startX) > abs(y - startY) && !crooked) {
        const int card = panel == PANEL_QUICK && !popup && !noteOpen && !adjusting ? Ui::noteHit(startY, noteTop, noteCount) : -1;
        if (popup) {
          drag = DRAG_AWAY;  // either way, to what it came over
          dragX = x;
          noteAwayBegin();
        } else if (card >= 0 && card < noteCount && (x < startX || (memoRevealed && card == noteSwiped))) {
          if (card != noteSwiped) memoRevealed = false, memoRevealNow = 0;
          noteSwiped = card;
          drag = DRAG_REVEAL;
          revealDragging = true;
        } else if (!panel && !edgeTouch && (memoRevealed || x < startX) &&
            ((alarmListShown() && alarmSelected < alarms.count && Ui::listHit(startY, alarmSelected, alarms.count) == alarmSelected) ||
             (page == PAGE_MEMO && memoView == MV_LIST && memoListCount && Ui::listHit(startY, memoSelected, memoListCount) == memoSelected) ||
             (page == PAGE_SETTINGS && flow == FLOW_WIFI && listSelected >= 0 && wifiRowIds[listSelected] == 1 && Ui::listHit(startY, listSelected, wifiRowCount()) == listSelected) ||
             (page == PAGE_SETTINGS && flow == FLOW_COMPUTER && listSelected >= 1 && listSelected <= pcCount && pcs[listSelected - 1].paired && Ui::listHit(startY, listSelected, flowCount()) == listSelected) ||
             (page == PAGE_SETTINGS && spOnKnown() && Ui::listHit(startY, listSelected, spRowCount()) == listSelected) ||
             (page == PAGE_SETTINGS && flow == FLOW_BT && listSelected >= 0 && btRowIds[listSelected] >= 10 && Ui::listHit(startY, listSelected, btRowCount()) == listSelected))) {
          drag = DRAG_REVEAL;  // the memo slides with the finger, off the red delete layer under it
          revealDragging = true;
        } else if (page == PAGE_HOME && forecastView && !panel && startY > Ui::FORECAST_TOP - 16) {
          drag = DRAG_FORECAST;  // under the line, down to the edge: between today and the days
          edgeTouch = false;     // no menu from this one: draw while it moves
          dragX = x;
          forecastBase = forecastSlide;
          forecastGlide = Glide();
          forecastGlide.held = true;
        } else if (panel ? panel == PANEL_QUICK && noteOpen : (page == PAGE_HOME && overClock()) || (page == PAGE_CAMERA && cameraReview) || (page == PAGE_CLAUDE && claudeView != CV_TALK)) {
          drag = DRAG_AWAY;  // swipe it off, either way, to the clock (or the notifications)
          dragX = x;
          const bool right = x > startX;
          const AwayTo to = panel || !timerView ? AWAY_CLOCK : alarmEditing ? AWAY_LIST : right == alarmTab ? AWAY_TAB : AWAY_CLOCK;  // the alarms are to the right of the timer
          setAway(to);
          awaySign = panel || !timerView || alarmEditing ? 0 : right ? 1 : -1;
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
    if (drag == DRAG_ROW) rowFingerY = y;
    if (drag == DRAG_PAGE) dialX = x, dialY = y;
    if (drag == DRAG_REVEAL) {
      memoRevealNow = constrain((memoRevealed ? 1.0f : 0.0f) + (startX - x) / (float)MEMO_DELETE_ROOM, 0.0f, 1.0f);
      dirty = true;
    }
    if (drag == DRAG_AWAY && sliding) slideX = awaySign > 0 ? max(0, x - dragX) : awaySign < 0 ? min(0, x - dragX) : x - dragX;
    if (drag == DRAG_FORECAST) forecastSlide = Glide::pulled(forecastBase - (x - dragX) / (float)SCREEN, 0, Ui::FORECAST_PAGES - 1), dirty = true;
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
    } else if (drag == DRAG_ROW) {
      rowDrop();
    } else if (drag == DRAG_PAGE) {
      dialDrop();
    } else if (drag == DRAG_RING) {
      // the position was sent as it moved
    } else if (drag == DRAG_KEYS) {
      const int length = strlen(typed), key = keyGroup >= 0 && keyHot >= 0 ? Ui::keyAtSlot(keyGroup, keyHot) : -1;
      if (key >= 0 && (length < 63 || page == PAGE_SCROLL)) {  // lifting over a key types it: a plain tap lands on the group's own first key
        const char c = Ui::keyChar(keyGroup, key, keyMode);
        if (page == PAGE_SCROLL) {
          sendType(c);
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
    } else if (drag == DRAG_FORECAST) {  // let go: on to the page it was heading for
      const int to = constrain((int)lroundf(forecastSlide - vx * 0.25f / SCREEN), max(forecastPage - 1, 0), min(forecastPage + 1, Ui::FORECAST_PAGES - 1));  // one at a time
      if (to != forecastPage) haptic(EFFECT_TICK);
      forecastPage = to;
      forecastGlide.held = false;
      forecastGlide.speed = -vx / SCREEN;
      forecastGlide.end = to == Ui::FORECAST_PAGES - 1 ? 1 : to ? 0 : -1;
      lastActivity = millis();
      dirty = true;
    } else if (drag == DRAG_LIST) {  // let go: it flies on if that was a flick, and stops on an entry
      if (const ShownList l = shownList(); l.glide && l.glide->held) {
        const float v = millis() - listMovedAt > 80 ? 0 : -vy / l.step;
        *l.selected = l.glide->release(*l.scroll, v, l.first, l.last, millis());
        const int from = lroundf(listBase);
        if (l.glide == &calendarGlide && *l.selected == from && fabsf(v) > 1 && (*l.scroll - from) * v > 0) *l.selected = constrain(from + (v > 0 ? 1 : -1), l.first, l.last);  // a short swipe is a month as well
      }
      listGlide.held = settingsGlide.held = memoGlide.held = readGlide.held = histGlide.held = calendarGlide.held = askGlide.held = noteGlide.held = noteLineGlide.held = alarmGlide.held = false;
      lastActivity = millis();
      dirty = true;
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
    } else if (askShown) {
      const int button = !moved && drag == NO_DRAG && startMs > askSince + 600 ? Ui::askHit(startX, startY) : -1;
      if (button >= 0) haptic(EFFECT_CLICK), askAnswer(button == 1);
      lastActivity = millis();
    } else if (panel && !showNote && drag == NO_DRAG && !moved) {
      panelTap(startX, startY);
    } else if (drag == DRAG_NOTHING && !panel && abs(lastX - startX) > SWIPE_BACK_MOVE && ((page == PAGE_MEDIA && scrubView) || (page == PAGE_SETTINGS && flow != FLOW_NONE) || (page == PAGE_MEMO && memoView != MV_RECORD) || (page == PAGE_CLAUDE && (claude->hasText() || claudeView != CV_TALK)) || (page == PAGE_SCROLL && pcKeys))) {
      if (page == PAGE_CLAUDE && claudeView != CV_TALK) claudeBack();
      else if (page == PAGE_CLAUDE) claude->clearText(), claudeSend("KN");  // away with it: the next question starts a new conversation
      if (page == PAGE_SCROLL) pcKeys = false;
      if (page == PAGE_MEMO) {
        if (memoView == MV_PLAY) playStop = true;
        memoView = memoView == MV_PLAY ? MV_LIST : MV_RECORD;
        memoRevealed = false;
      }
      if (page == PAGE_SETTINGS) settingsBack();  // a swipe either way goes back a step
      forecastView = scrubView = false;  // ...or to the clock, or to now playing
      lastActivity = millis();
      dirty = true;
    } else if (drag == DRAG_AWAY) {
      const float reach = slideX + vx * 0.12f;  // where a flick would carry it
      if (sliding) {
        slideHeld = false;
        slideSpeed = vx;
        slideTarget = fabsf(reach) > SCREEN / 3 && slideX * reach > 0 ? (slideX < 0 ? -SCREEN : SCREEN) : 0;
        if (slideTarget) haptic(EFFECT_TICK);
      }
    } else if (drag == DRAG_PANEL) {
      const float reach = slideX + vy * 0.12f;  // where a flick would carry it
      slideSpeed = vy;
      if (sliding) slideRelease(slideX < 0 && reach < -SCREEN / 3 ? 1 : slideX > 0 && reach > SCREEN / 3 ? -1 : 0);
    } else if (!moved && millis() - startMs <= TAP_MAX_MS) {
      haptic(EFFECT_CLICK);
      if (showNote) {  // the popup: seen that one
        notes[0].seen = true, notesChanged();
        showNote = false;
        lastActivity = millis();
        dirty = true;
      } else if (showVolume) {  // the volume screen, brought up by turning the knob: tap to mute (or unmute)
        sendKey(CONSUMER_CONTROL_MUTE);
        touchVolume();
      } else if (page == PAGE_HOME && timerView && alarmTap(startX, startY)) {
      } else if (page == PAGE_HOME && timerView) {
        if (timerTotalS && startX < TIMER_CANCEL_MAX_X && startY > TIMER_BUTTONS_Y) {
          timerTotalS = 0;
          timerRunning = false;
        } else {
          timerTap();
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_HOME && !overClock() && claude->count(2) && startY < 52 && abs(startX - 180) < 60) {
        page = PAGE_CLAUDE;  // the count of the sessions that wait: to the list
        claudeView = CV_LIST;
        sessSelected = usageRow(), sessScroll = sessSelected, sessGlide = Glide();
        showVolume = false;
        haptic(EFFECT_TICK);
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_HOME && !forecastView && !calendarView) {
        if ((haveData || net.timeReady()) && Ui::timeHit(startX, startY)) {
          showVolume = false;
          timerView = true, alarmTab = alarmEditing = false;
          lastActivity = millis();
          dirty = true;
        } else if (epochNow() && Ui::dateHit(startX, startY)) {
          showVolume = false;
          calendarView = true;
          calendarMonth = 0, calendarScroll = 0, calendarGlide = Glide();
          lastActivity = millis();
          dirty = true;
        } else if ((haveData || net.timeReady()) && Ui::weatherHit(wall, startX, startY)) {
          showVolume = false;
          forecastView = true;
          forecastPage = 0, forecastSlide = 0, forecastGlide = Glide();
          lastActivity = millis();
          dirty = true;
        } else {
          lastActivity = millis();  // a tap elsewhere on the clock does nothing
        }
      } else if (((page == PAGE_SETTINGS && typingFlow()) || (page == PAGE_SCROLL && pcKeys)) && Ui::keyBackHit(startX, startY, page == PAGE_SETTINGS)) {
        if (page == PAGE_SCROLL) pcKeys = false;
        else settingsBack();
        keyGroup = -1;
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow != FLOW_NONE && listFlow() && flowCount() && Ui::backRowHit(startY, listSelected, flowCount())) {
        settingsBack();
        lastActivity = millis();
        dirty = true;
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
      } else if (page == PAGE_SETTINGS && flow == FLOW_SPEAKER) {
        if (memoRevealed) {
          if (Ui::memoDeleteHit(startX, startY) && spOnKnown()) speaker.forget();
          memoRevealed = false;
        } else {
          const int hit = Ui::listHit(startY, listSelected, spRowCount());
          if (hit >= 0 && hit != listSelected) listSelected = hit;
          else if (hit >= 0) {
            const int id = spRowIds[hit];
            if (id == 0) speaker.setEnabled(!speaker.enabled());
            else if (id == 1) speaker.chime();
            else if (id == 2) flow = FLOW_SPEAKERVOL, speaker.prepare();
            else if (id == 3 && !speaker.scanning) speaker.scan();
            else if (id == 4) speaker.setAloud(!speaker.aloud);
            else if (id >= 10) speaker.choose(speaker.found[id - 10]), listSelected = 1;
          }
        }
        listSelected = constrain(listSelected, Ui::LIST_BACK, spRowCount() - 1);
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_SPEAKERVOL) {
        settingsBack();  // a tap: done
        speaker.chime();
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_COMPUTER) {
        if (memoRevealed) {
          if (Ui::memoDeleteHit(startX, startY) && listSelected >= 1 && listSelected <= pcCount) lan.forget(pcs[listSelected - 1].id), pcCount = lan.list(pcs);
          listSelected = constrain(listSelected, 0, pcCount);
          memoRevealed = false;
        } else {
          const int hit = Ui::listHit(startY, listSelected, flowCount());
          if (hit >= 0 && hit != listSelected) listSelected = hit;
          else if (hit == 0) lan.choose("");
          else if (hit > 0 && pcs[hit - 1].paired) lan.choose(pcs[hit - 1].id);
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_LINKS) {
        const int hit = Ui::listHit(startY, listSelected, 3);
        if (hit >= 0) listSelected = hit;
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_PAIRCODE) {
        if (Ui::pairCancelHit(startX, startY)) settingsBack();  // refused
        else ble.confirm(true), flow = FLOW_BT;  // the same six digits on both: pair
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_BT) {
        if (memoRevealed) {
          if (Ui::memoDeleteHit(startX, startY) && listSelected >= 0 && btRowIds[listSelected] >= 10) {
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
      } else if (page == PAGE_SETTINGS && flow == FLOW_PLACE) {
        const int hit = Ui::listHit(startY, listSelected, 2);
        if (hit >= 0 && hit != listSelected) {
          listSelected = hit;
        } else if (hit >= 0 && net.state() == NET_ONLINE) {
          if (hit == 0) {
            net.setPlace("");
            flow = FLOW_NONE;
            reportSettings();
          } else {
            typed[0] = 0, keyGroup = -1, keyMode = 0, keyShow = true;
            flow = FLOW_PLACEFIND;
          }
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_PLACES) {
        const int hit = Ui::listHit(startY, listSelected, net.placeCount());
        if (hit >= 0 && hit != listSelected) {
          listSelected = hit;
        } else if (hit >= 0) {
          net.choosePlace(hit);
          typed[0] = 0;
          flow = FLOW_NONE;
          reportSettings();
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_SETTINGS && flow == FLOW_BATTERY) {
        const int hit = Ui::listHit(startY, listSelected, Power::ROWS);
        if (hit >= 0) listSelected = hit;  // only to look at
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
        const int button = Ui::keyButtonHit(startX, startY);
        if (button == 0) {
          sendType(KEY_BACKSPACE);
        } else if (button == 1) {
          sendType(' ');
        } else if (button == 2) {  // shift: once for the next letter, twice (quickly) to lock, again to turn off
          static uint32_t shiftAt = 0;
          const uint32_t now = millis();
          keyMode = keyMode == 0 ? 1 : keyMode == 1 && now - shiftAt < 400 ? 2 : 0;
          shiftAt = now;
        } else if (button == 3) {  // Enter
          sendType(KEY_RETURN);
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
        } else if (button == 3 && flow == FLOW_PLACEFIND) {
          if (length) {
            net.searchPlaces(typed);
            placeAskedAt = millis();
            flow = FLOW_PLACEWAIT;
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
            case Ui::SETTING_WIFI:  // the Wi-Fi menu
              flow = FLOW_WIFI;
              listSelected = 0, listScroll = 0;
              memoRevealed = false, memoRevealNow = 0;
              break;
            case Ui::SETTING_PLACE:  // where the weather is for
              flow = FLOW_PLACE;
              listSelected = net.chosenPlace()[0] ? 1 : 0, listScroll = listSelected;
              break;
            case Ui::SETTING_UNITS: net.setFahrenheit(!net.fahrenheitUnits()); break;
            case Ui::SETTING_CLOCK: net.setClock24(!net.is24Hour()); break;
            case Ui::SETTING_TURNED:  // turn the picture and touch half way round
              setUsbOnTop(!usbOnTop);
              break;
            case Ui::SETTING_USAGE: settings.putBool("usage", showUsage = !showUsage); clockUnderReady = false; break;
            case Ui::SETTING_VOLUME: setVolumeControl(!volumeControl); break;
            case Ui::SETTING_STORAGE: storageSwitch(); break;
            case Ui::SETTING_DIM: nextWait("dim", dimAfterS); break;
            case Ui::SETTING_SLEEP: nextWait("sleep", sleepAfterS); break;
            case Ui::SETTING_LINKS:  // which one goes first
              flow = FLOW_LINKS;
              listSelected = 0, listScroll = 0;
              break;
            case Ui::SETTING_BATTERY:
              flow = FLOW_BATTERY;
              listSelected = 0, listScroll = 0;
              break;
            case Ui::SETTING_COMPUTER:
              pcCount = lan.list(pcs);
              flow = FLOW_COMPUTER;
              listSelected = 0;
              for (int i = 0; i < pcCount; i++)
                if (pcs[i].chosen) listSelected = i + 1;
              listScroll = listSelected;
              memoRevealed = false, memoRevealNow = 0;
              break;
            case Ui::SETTING_SPEAKER:
              flow = FLOW_SPEAKER;
              listSelected = speaker.enabled() && speaker.known() ? 1 : 0, listScroll = listSelected;
              memoRevealed = false, memoRevealNow = 0;
              break;
            case Ui::SETTING_BLUETOOTH:
              flow = FLOW_BT;
              listSelected = 0, listScroll = 0;
              memoRevealed = false, memoRevealNow = 0;
              break;
          }
          reportSettings();  // a computer or phone follows what is changed here
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_CLAUDE && claudeView == CV_LIST) {
        const int rows = sessRows(), hit = Ui::listHit(startY, sessSelected, rows);
        if (hit >= 0 && hit != sessSelected) sessSelected = hit;
        else if (hit == 0 && usageRow()) claudeView = CV_USAGE;
        else if (hit >= 0) strlcpy(sessionOpen, claude->sessions[hit - usageRow()].id, sizeof sessionOpen), claudeView = CV_SESSION, stopAskedAt = 0;
        haptic(EFFECT_TICK);
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_CLAUDE && claudeView != CV_TALK) {
        const Session *one = claude->session(sessionOpen);
        if (claudeView == CV_SESSION && Ui::historyNameHit(startX, startY)) claudeView = CV_ABOUT, stopAskedAt = 0;
        else if (claudeView == CV_ABOUT && one && one->canStop && Ui::sessionStopHit(startX, startY)) {
          haptic(EFFECT_CLICK);
          if (stopAskedAt) {
            char line[16];
            snprintf(line, sizeof line, "KF %s", one->id);
            claudeSend(line);
            claudeView = CV_LIST;
          } else stopAskedAt = millis() | 1;
        }
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_CLAUDE && !claude->hasText() && Ui::memoFooterHit(startX, startY) && sessionsFoot()[0]) {
        claudeView = CV_LIST;
        sessSelected = 0, sessScroll = 0, sessGlide = Glide();
        haptic(EFFECT_TICK);
        lastActivity = millis();
        dirty = true;
      } else if (page == PAGE_CLAUDE) {
        if ((claude->state == Claude::THINKING || claude->state == Claude::WORKING) && Ui::talkHit(startX, startY, claude->hasText())) {  // the stop button
          claudeSend("KX");
          haptic(EFFECT_CLICK);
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
  if (fallbackStep && (drag == DRAG_PANEL || panel || covered())) fallbackStep = 0;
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

// The start-up picture, drawn by a task of its own while setup() goes on.
SemaphoreHandle_t bootDone = nullptr;
void bootTask(void *) {
  constexpr uint32_t BOOT_MS = 1500, HOLD_MS = 200;
  const uint32_t from = boot.shownMs = millis();
  for (uint32_t before = from; frame;) {
    const uint32_t now = millis();
    const float t = min((now - from) / (float)BOOT_MS, 1.0f);
    boot.slowest = max(boot.slowest, now - before), before = now;
    {
      Drawing drawing(frame);
      drawing.ui.boot(t);
    }
    present();
    if (!boot.pictures++) ledcWrite(PIN_BACKLIGHT, fullLight());
    if (t >= 1) {
      if (vibrate) haptic(EFFECT_ALARM);  // the needle has settled; as strong as a timer, but not with vibration off
      break;
    }
    delay(max(1, 16 - (int)(millis() - now)));
  }
  delay(HOLD_MS);
  boot.doneMs = millis();
  xSemaphoreGive(bootDone);
  vTaskDelete(nullptr);
}

// What sleep set up for the pins that wake it. It outlasts a restart, and pinMode() would then turn it into an interrupt that fires for as
// long as the ring rests on a low: the knob hangs until its watchdog restarts it.
void wakersOff() {
#ifndef NO_WAKER_FIX
  for (const uint8_t pin : WAKERS) {
    gpio_intr_disable((gpio_num_t)pin);
    gpio_wakeup_disable((gpio_num_t)pin);
    gpio_set_intr_type((gpio_num_t)pin, GPIO_INTR_DISABLE);
  }
#endif
}

void setup() {
  wakersOff();  // before the first pinMode()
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
  loadPageOrder();
  alarmsLoad();
  sleepAfterS = settings.getInt("sleep", 300);
  dimAfterS = settings.getInt("dim", 60);
  quiet = settings.getBool("quiet", false);
  notifyWanted = settings.getBool("notify", true);
  usbOnTop = settings.getBool("usbOnTop", true);
  showUsage = settings.getBool("usage", true);
  volumeControl = settings.getBool("volume", true);
  lcd->begin(80000000);
  lcd->fillScreen(0);
  if (!screen.begin(SPI2_HOST, PIN_LCD_CS, 80000000)) Serial.println("DRAW: no memory for the screen");
  screen.turn(usbOnTop);
  ledcAttach(PIN_BACKLIGHT, LIGHT_HZ, LIGHT_BITS);
  for (uint16_t **f : {&frame, &sideFrame[0], &sideFrame[1], &clockFrame, &tabFrame}) *f = (uint16_t *)ps_malloc(SCREEN * SCREEN * sizeof(uint16_t));
  fadeFrame = (uint16_t *)ps_malloc(SCREEN * SCREEN * 2);
  for (uint16_t *&b : blending.strips) b = (uint16_t *)heap_caps_malloc(STRIP * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  tabStrip = (uint16_t *)ps_malloc(SCREEN * Ui::TABS_ROWS * sizeof(uint16_t));
  state = new (ps_malloc(sizeof(DrawState))) DrawState;
  int listed = 0;
  for (uint16_t *f : {frame, sideFrame[0], sideFrame[1], clockFrame, tabFrame}) state->holding[listed++].pixels = f;
  recorder.begin(ps_malloc(Recorder::size()));
  work.done = xSemaphoreCreateBinary();
  xTaskCreatePinnedToCore(drawHelper, "draw", 4096, nullptr, 2, &work.helper, 0);
  bootDone = xSemaphoreCreateBinary();
  if (xTaskCreatePinnedToCore(bootTask, "boot", 8192, nullptr, 2, nullptr, 1) != pdPASS) xSemaphoreGive(bootDone);  // it plays while the rest starts
  if (settings.getBytesLength("usageLast") == sizeof usageKnown) settings.getBytes("usageLast", &usageKnown, sizeof usageKnown);
  usage.live = 0;  // until there is news
  if (settings.getBytesLength("weatherLast") == sizeof(SavedWeather)) {
    if (auto *kept = new (std::nothrow) SavedWeather) {
      settings.getBytes("weatherLast", kept, sizeof *kept);
      wall = kept->clock;
      wall.time[0] = wall.ampm[0] = wall.date[0] = wall.day[0] = 0;
      for (int i = 0; i < FORECAST_DAYS; i++) forecast[i] = kept->days[i];
      hours = kept->hours;
      weatherSeen = weatherSaved = kept->seen;
      delete kept;
    }
  }
  agentChosen = settings.getBool("agent", false);
  if (!setLinkOrder(settings.getString("links", "").c_str()) && settings.getBool("btFirst", false)) setLinkOrder("bluetooth usb wifi");  // the setting it was before

  net.begin(settings);
  remote.begin(settings);
  lan.begin(settings);
  claude = new (ps_malloc(sizeof(Claude))) Claude;
  talkStore = (uint8_t *)ps_malloc(TALK_ROOM);
  photoBuf = (uint8_t *)ps_malloc(PHOTO_MAX);
  photoPixels = (uint16_t *)ps_malloc(SCREEN * SCREEN * 2);
  cam.timer = settings.getInt("camTimer", 0);
  ble.begin(settings);
  speaker.begin(settings);
  mountSd();
  loadWeather();  // the pictures on the SD card

  consumer.begin();
  pcKeyboard.begin();
  mouse.begin();
  storage.begin();
  USB.begin();
  xTaskCreate(knobTask, "knob", 2048, nullptr, 5, nullptr);
  boot.startedMs = millis();
  xSemaphoreTake(bootDone, pdMS_TO_TICKS(6000));  // from here on only the loop draws
  vSemaphoreDelete(bootDone);
}

char timeWas[8] = "";  // the time the clock showed last

// The sleep: the screen and the radios go off and the processor stops, its memory kept. Not while it does something, nor with a cable.
bool canSleep() {
  return !power.external && power.percent >= 0 && !usbUp && !ringing && !askShown && !showNote && !talking && !memoBusy && !playBusy && !putFile && !storage.lent() && !speaker.playing() && !speaker.scanning &&
         claude->state != Claude::THINKING && claude->state != Claude::WORKING && !ble.pairing() && !net.scanBusy() && !net.easyCode()[0] && !cameraCountEnd && !cameraAsking && !sliding && !fingerDown && flow != FLOW_PAIRCODE;
}
bool sleepDue() { return (dark || (sleepAfterS && millis() - usedAt > sleepAfterS * 1000u)) && canSleep(); }

int readBattery() {
  int sum = 0;
  for (int i = 0; i < 32; i++) sum += analogReadMilliVolts(PIN_BATTERY);
  return sum / 16;
}

bool touched() { return touchNow.down || touchNow.sawDown; }  // what wakes it: the ring is too easily bumped

void screenOn() {
  usedAt = millis();
  screen.command(0x11), screen.wait();
  const uint32_t lit = millis();
  checking = false;
  Clock own = wall;
  if (net.wallTime(own, net.is24Hour())) wall = own;
  strlcpy(timeWas, wall.time, sizeof timeWas);
  clockUnderReady = tabReady = false;
  state->onScreen.forget();
  lastActivity = millis();
  if (!sliding) draw();
  while (millis() - lit < 120) delay(1);  // what the screen needs to start
  screen.command(0x29), screen.wait();
  updateBacklight();
  hapticWrite(0x01, 0x00);
  lastActivity = millis();
  wokeAt = millis() | 1, wakeTouch = true;
  knobSteps = 0;
  napTestEnd = 0, checkEveryMs = CHECK_EVERY_MS;
  dirty = true;
}

// Until something wakes it, or it is time to check for news.
void sleepNow() {
  dark = false;
  const uint32_t began = millis();
  const uint32_t alarmAt = alarms.next(epochNow(), net.zoneSeconds());
  const bool wasOff = checking;
  ledcWrite(PIN_BACKLIGHT, 0);
  backlight = -1;
  speaker.sleep();
  if (lan.linked()) lan.send("SLEEP"), delay(150);  // the computer keeps the notifications from here on
  net.sleep(true);
  while (!net.asleep() && !touched() && millis() - began < 15000) delay(10);  // a page being fetched is let finish
  bool off = net.asleep() && !touched();
  nap.why = "touched";
  if (!net.asleep() && !touched()) nap.failed++, nap.why = "the Wi-Fi did not stop";
  if (off && !ble.sleep()) off = false, nap.failed++, nap.why = "the Bluetooth did not stop";
  if (!wasOff) screen.command(0x28), screen.command(0x10), screen.wait();
  bool look = false;
  if (off) {
    nap.times++, nap.looks = 0;
    hapticWrite(0x01, 0x40);
    tud_disconnect();
    xSemaphoreTake(i2cLock, portMAX_DELAY);  // the touch task waits
    for (const int pin : {PIN_TOUCH_INT, PIN_TOUCH_RST, PIN_KNOB_CW, PIN_KNOB_CCW, PIN_SDA, PIN_SCL, PIN_LCD_CS, PIN_LCD_SCK, PIN_LCD_RST, PIN_BACKLIGHT, Speaker::PIN_TX}) gpio_sleep_sel_dis((gpio_num_t)pin);  // they stay as they are
    gpio_intr_disable((gpio_num_t)PIN_TOUCH_INT);
    gpio_wakeup_enable((gpio_num_t)PIN_TOUCH_INT, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    const uint32_t start = millis();
    nap.stopMs = start - began;
    int refused = 0;
    for (nap.why = nullptr; !nap.why && !look;) {
      auto until = [](uint32_t then) { return (uint32_t)max((int32_t)(then - millis()), (int32_t)1); };
      uint32_t most = min((uint32_t)15000, until(start + checkEveryMs));  // now and then it looks whether a cable came
      if (alarmAt) most = min(most, alarmAt > epochNow() ? (alarmAt - epochNow()) * 1000 : 1);
      if (timerRunning) most = min(most, until(timerEndMs));
      if (napTestEnd) most = min(most, until(napTestEnd));
      esp_sleep_enable_timer_wakeup(most * 1000ull);
      const esp_err_t failed = esp_light_sleep_start();
      nap.looks++;
      if (failed ? digitalRead(PIN_TOUCH_INT) == LOW : esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_GPIO) nap.why = "touched";
      else if (timerRunning && !timerSeconds()) nap.why = "the timer";
      else if (alarmAt && epochNow() >= alarmAt) nap.why = "an alarm";
      else if (napTestEnd && (int32_t)(millis() - napTestEnd) >= 0) nap.why = "the test is over";
      else if (power.read(readBattery(), millis()), power.external && !napTestEnd) nap.why = "a cable";
      else if (failed && ++refused > 20) nap.failed++, nap.why = "it could not sleep";
      else look = millis() - start >= checkEveryMs;
      if (failed) delay(5);  // refused: too short to be worth it
    }
    nap.ms = millis() - start;
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    wakersOff();
#ifdef NO_WAKER_FIX
    for (const uint8_t pin : WAKERS) gpio_wakeup_disable((gpio_num_t)pin);
#endif
    gpio_set_intr_type((gpio_num_t)PIN_TOUCH_INT, GPIO_INTR_NEGEDGE);
    gpio_intr_enable((gpio_num_t)PIN_TOUCH_INT);
    xSemaphoreGive(i2cLock);
    tud_connect();
    haveData = false, volume = -1, showVolume = showNote = false;  // the computer is gone until it is heard again
    if (claudeVia == VIA_USB) claudeGone();
  }
  if (look) {
    nap.why = "the time to check";
    checking = true, checkBuzzed = false;
    checkAt = millis(), checkOnlineAt = checkLinkAt = 0;
    knobSteps = 0;
    touchNow.sawDown = false;
    hapticWrite(0x01, 0x00);
  } else {
    const uint32_t up = millis();
    screenOn();
    nap.wakeMs = millis() - up;
  }
  ble.wake();
  net.sleep(false);
}

// While it checks for news: whether it is used, or has it all.
void checkTick() {
  if (touched() || ringing || (!napTestEnd && (power.external || usbUp))) {
    nap.why = ringing ? "an alarm" : touched() ? "touched, at a check" : "a cable";
    return screenOn();
  }
  const uint32_t now = millis(), taken = now - checkAt;
  if (net.state() == NET_ONLINE) checkOnlineAt = checkOnlineAt ? checkOnlineAt : now | 1;
  if (lan.linked()) checkLinkAt = checkLinkAt ? checkLinkAt : now | 1;
  const bool weather = net.weatherCame() && (int32_t)(net.weatherCame() - checkAt) > 0;
  const bool wifiDone = net.state() == NET_ONLINE ? now - checkOnlineAt > 2500 && ((weather && now - net.weatherCame() > 1500) || now - checkOnlineAt > 12000) && (checkLinkAt ? now - checkLinkAt > 4000 : !pcCount || now - checkOnlineAt > 8000)
                                                  : net.state() != NET_CONNECTING || taken > 15000;
  const bool bluetoothDone = !ble.enabled() || !ble.bondCount() || taken > (ble.connected() ? 10000 : 7000);
  if (taken < 500 || (!(wifiDone && bluetoothDone) && taken < CHECK_MOST_MS)) return;
  lastCheck.times++, lastCheck.ms = taken, lastCheck.onlineMs = checkOnlineAt ? checkOnlineAt - checkAt : 0, lastCheck.weather = weather, lastCheck.computer = checkLinkAt;
  sleepNow();
}

void loop() {
  if (dark || checking) knobSteps = 0;  // the ring does nothing while the screen is off
  if (touched() || fingerDown || knobSteps) usedAt = millis();
  if (sleepAskedAt && !touchNow.down && !fingerDown && !sliding && millis() - sleepAskedAt > 250) {  // the finger is off it
    sleepAskedAt = 0, knobSteps = 0;
    panel = PANEL_NONE, dirty = dark = true;
    updateBacklight();
  } else if (dark && (touched() || ringing)) {
    dark = false, dirty = true;
    lastActivity = millis();
    wokeAt = millis() | 1, wakeTouch = !ringing;  // the touch does nothing else
    knobSteps = 0;
  }
  if (checking) checkTick();
  else if (sleepDue()) sleepNow();
  memoPump();
  if (hid.ready()) {
    usbUp = true;
    linkSeenAt = millis();
  } else if (usbUp && millis() - linkSeenAt > 2500) {
    usbUp = false;
    usbHost[0] = 0;
  }
  storageTick();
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
  if (speaker.tick() && page == PAGE_SETTINGS && (flow == FLOW_SPEAKER || flow == FLOW_NONE)) {
    if (flow == FLOW_SPEAKER) listSelected = constrain(listSelected, Ui::LIST_BACK, spRowCount() - 1);
    dirty = true;
  }
  readTick();
  static uint32_t soonAt = 0;
  if (millis() - soonAt > 1000 && !checking) {  // connected a little ahead of a timer or an alarm
    soonAt = millis();
    speaker.wifiChannel = net.state() == NET_ONLINE ? WiFi.channel() : 0;
    const uint32_t next = alarms.next(epochNow(), net.zoneSeconds());
    if ((timerRunning && timerSeconds() <= 12) || (next && next - epochNow() <= 12)) speaker.prepare();
  }
  dialTick();
  static Settle press;
  static uint32_t heldAt = 0;
  if (pressHeld) heldAt = millis() | 1;
  else if (fingerDown) heldAt = 0;  // it drags now
  const bool pressed = pressHeld || (heldAt && (int32_t)(millis() - heldAt) < (int32_t)PRESS_STAYS_MS);
  if (press.step(pressNow, pressed && !edgeTouch && !(page == PAGE_SCROLL && !pcKeys && !panel), millis(), 0.02f) && !sliding) dirty = true;
  statsGlide();
  lanTick();
  static int signShown = -1;
  if (wifiSign() != signShown) signShown = wifiSign(), dirty |= page == PAGE_HOME;
  const bool computer = usbUp || lan.linked() || (ble.connected() && !ble.phoneMode()), phone = ble.connected() && ble.phoneMode();
  static bool usbShown = false, bleShown = false;
  bool symbols = usbUp != usbShown || ble.connected() != bleShown;
  usbShown = usbUp, bleShown = ble.connected();
  static uint32_t powerReadAt = 0;
  if (!powerReadAt || millis() - powerReadAt >= 1000) {
    powerReadAt = millis() | 1;
    if (page == PAGE_SETTINGS && flow == FLOW_BATTERY) dirty = true;  // the times and the voltage
    if (power.read(readBattery(), millis())) {
      symbols = true;
      if (power.percent >= 0) ble.setBattery(power.percent);
    }
  }
  static bool wifiShown = false;
  if ((net.state() == NET_ONLINE) != wifiShown) wifiShown = !wifiShown, symbols = true;
  if (symbols) clockUnderReady = false, dirty = true;
  if (computer != linkUp || phone != phoneUp || ble.takeChange()) dirty = true;
  linkUp = computer;
  phoneUp = phone;
  if (!pageShown(page) && !sliding && !panel) page = PAGE_HOME, forecastView = timerView = calendarView = scrubView = false, dirty = true;  // its page went with the connection
  if (showVolume && !linkUp && !(page == PAGE_MEMO)) showVolume = false, dirty = true;
  if (!pageShown(page) && !sliding) {  // the computer went away: its pages go with it
    page = PAGE_HOME;
    pcKeys = false;
    dirty = true;
  }
  if (!pageShown(launcherSelected)) launcherSelected = PAGE_HOME;
  static uint32_t brightnessChangedAt = 0;
  int steps = knobSteps.exchange(0);
  if (steps) usedAt = millis();
  if (wokeAt && millis() - wokeAt < 250) steps = 0;  // the turn that woke it
  if (steps) {
    haptic(EFFECT_TICK);
    if (ringing) {
      stopRinging();
      steps = 0;
    } else if (askShown) {
      askTop = askGlide.turn(askTop, steps, shownList().last + 1);
      steps = 0;
      lastActivity = millis();
      dirty = true;
    } else if (panel) {
      if (panel == PANEL_QUICK) {
        if (adjusting) {
          brightness = constrain(brightness + steps * 5, 5, 100);
          brightnessChangedAt = millis() | 1;
        } else if (const ShownList l = shownList(); l.glide) {  // through the notifications, or the open one
          *l.selected = l.glide->turn(*l.selected, steps, l.last + 1);
          memoRevealed = false;
        }
        steps = 0;
      } else {
        int list[PAGE_COUNT];
        const int n = shownPages(list);
        int at = 0;
        for (int k = 0; k < n; k++)
          if (list[k] == launcherSelected) at = k;
        if (dial.page < 0) launcherSelected = list[((at + steps) % n + n) % n];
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
    } else if (page == PAGE_HOME && calendarView) {
      calendarMonth = calendarGlide.turn(calendarMonth + Ui::MONTHS_EACH_WAY, steps, 2 * Ui::MONTHS_EACH_WAY + 1) - Ui::MONTHS_EACH_WAY;
      steps = 0;
      showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_HOME && timerView && alarmTab) {
      if (alarmEditing) alarmTurn(steps);
      else alarmSelected = alarmGlide.turn(alarmSelected, steps, alarms.count + 1), memoRevealed = false;
      steps = 0;
      showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_HOME && timerView) {
      timerTurn(steps);
      steps = 0;
      showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_SETTINGS && typingFlow()) {
      steps = 0;  // nothing to turn on the keyboard
      lastActivity = millis();
    } else if (rowMoving[0]) {
      steps = 0;  // a finger is moving a row
    } else if (page == PAGE_SETTINGS && listFlow()) {
      listSelected = listGlide.turn(listSelected + 1, steps, flowCount() + 1) - 1;  // from the entry that goes back
      memoRevealed = false;
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_SETTINGS && flow == FLOW_SPEAKERVOL) {
      speaker.setVolume(speaker.volume + steps * 2);
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_SETTINGS && (flow == FLOW_SCAN || flow == FLOW_PLACEWAIT)) {
      steps = 0;
    } else if (page == PAGE_SETTINGS) {
      settingsSelected = settingsGlide.turn(settingsSelected, steps, Ui::SETTING_COUNT);  // the knob goes through the list
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_CLAUDE && claudeView != CV_TALK) {
      if (claudeView == CV_LIST) sessSelected = sessGlide.turn(sessSelected, steps, max(sessRows(), 1));
      if (claudeView == CV_SESSION) histTop = histGlide.turn(histTop, steps, shownList().last + 1);
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_CLAUDE) {  // the ring reads on
      if (claude->hasText()) readTop = readGlide.turn(readTop, steps, shownList().last + 1);
      steps = 0;
      showVolume = showNote = false;
      lastActivity = millis();
      dirty = true;
    } else if (page == PAGE_MEMO && memoView != MV_RECORD) {  // the list and the player: the ring is the headphone volume
      if (soundVolume() == speaker.volume && speaker.ready() && (playOnSpeaker || !playBusy)) speaker.setVolume(speaker.volume + steps * 2);
      else headphoneVolume = constrain(headphoneVolume + steps * 2, 0, 100);  // the ring is the headphone volume while one plays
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
    } else if (volumeControl && (usbUp || useBle() || lan.linked())) {
      touchVolume();
    } else {
      steps = 0;  // nothing is connected whose volume it could be, or it was turned off
    }
  }
  for (; steps > 0; steps--) sendKey(CONSUMER_CONTROL_VOLUME_INCREMENT);
  for (; steps < 0; steps++) sendKey(CONSUMER_CONTROL_VOLUME_DECREMENT);

  if (brightnessChangedAt && millis() - brightnessChangedAt > 1500) {  // save once it has settled
    settings.putInt("brightness", brightness);
    brightnessChangedAt = 0;
  }
  if (panel != PANEL_QUICK) adjusting = false;
  if (page != PAGE_HOME) timerView = forecastView = calendarView = false;
  if (!timerView) alarmTab = alarmEditing = tabReady = false;
  if (!sliding) {  // what the next swipe most likely shows
    setAway(timerView && alarmEditing ? AWAY_LIST : AWAY_CLOCK);
  }
  if (alarmGlide.step(alarmScroll, alarmSelected, millis()) && alarmListShown() && !panel) dirty = true;
  {
    bool changed = false;
    const Alarm *due = alarms.due(epochNow(), net.zoneSeconds(), changed);
    if (due) startRinging(due->label[0] ? due->label : "Alarm");
    if (changed) alarmsChanged(), reportSettings();
  }
  if (page != PAGE_CAMERA) cameraReview = false;
  if (page != PAGE_MEDIA || !title[0]) scrubView = false;
  if (page != PAGE_SETTINGS) flow = FLOW_NONE, typed[0] = 0;
  static int lastPage = -1;
  if (page == PAGE_MEMO) {
    static uint32_t drawnAt = 0;
    if (lastPage != PAGE_MEMO && !memoBusy && !memoArrivalDone) memoCountFiles(), dirty = true;  // arriving: look at the card
    if (lastPage != PAGE_MEMO) memoArrivalDone = false;
    if (memoState == MEMO_RECORDING && !panel && millis() - drawnAt >= 25) drawnAt = millis(), dirty = true;
    if ((memoState == MEMO_SAVED || memoState == MEMO_PROBLEM) && !memoBusy && millis() - memoDoneAt > 2000) {
      memoState = MEMO_READY;
      memoCountFiles();
      dirty = true;
    }
  } else {
    if (!memoBusy && memoState != MEMO_READY) memoState = MEMO_READY;
    if (playBusy) playStop = true;  // leaving the page stops it
    memoView = MV_RECORD;
    if (panel != PANEL_QUICK && !alarmListShown() && !(page == PAGE_SETTINGS && (flow == FLOW_WIFI || flow == FLOW_BT || flow == FLOW_COMPUTER || flow == FLOW_SPEAKER))) {  // the same delete layer is on the Wi-Fi and Bluetooth lists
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
  if ((panel == PANEL_QUICK || alarmListShown() || (page == PAGE_MEMO && memoView == MV_LIST) || (page == PAGE_SETTINGS && (flow == FLOW_WIFI || flow == FLOW_BT || flow == FLOW_COMPUTER || flow == FLOW_SPEAKER))) && !revealDragging && memoRevealNow != (memoRevealed ? 1.0f : 0.0f)) {
    const float goal = memoRevealed ? 1.0f : 0.0f;
    static Settle reveal;
    reveal.step(memoRevealNow, goal, millis());
    dirty = true;
  }
  if (page == PAGE_MEMO && memoView == MV_LIST && memoGlide.step(memoScroll, memoSelected, millis()) && !panel) dirty = true;
  if (page != PAGE_SCROLL && pcKeys) pcKeys = false;  // leaving the touchpad closes its keyboard
  lastPage = page;
  if (flow == FLOW_PLACEWAIT && (net.placesDone() || millis() - placeAskedAt > 25000)) {
    flow = FLOW_PLACES;
    listSelected = 0, listScroll = 0;
    dirty = true;
  }
  if (flow == FLOW_SCAN && net.scanDone()) {
    flow = FLOW_LIST;
    listSelected = 0;
    listScroll = 0;
    dirty = true;
  }
  static Panel lastPanel = PANEL_NONE;
  if (panel != lastPanel) {  // opened or closed: from the top, with nothing moved aside
    lastPanel = panel;
    noteOpen = false, noteTop = 0, noteScroll = 0, noteGlide = Glide(), noteSwiped = -1;
    memoRevealed = revealDragging = false, memoRevealNow = 0;
  }
  if (noteGlide.step(noteScroll, noteTop, millis()) && panel == PANEL_QUICK) dirty = true;
  if (noteLineGlide.step(noteLineScroll, noteLineTop, millis()) && noteOpen) dirty = true;
  if (panel && !sliding && !covered() && millis() - lastActivity > (noteOpen ? DIM_AFTER_MS : PANEL_CLOSE_MS)) slideTo(panel == PANEL_QUICK ? 1 : -1);

  static uint32_t lastTouch = 0;
  if (millis() - lastTouch >= (page == PAGE_SCROLL && !panel && !sliding ? 15 : 5)) {  // the touchpad's moves are not to pile up over Bluetooth
    lastTouch = millis();
    pollTouch();
  }

  readSerial();
  readBle();
  static uint32_t netCheckedAt = 0;
  if (millis() - netCheckedAt > 1000) {  // what the knob's own WiFi knows fills in whatever the PC is not sending
    netCheckedAt = millis();
    if (usageKnown.show(epochNow(), usage)) {
      clockUnderReady = false;
      if (page == PAGE_HOME && !overClock() && !showVolume) dirty = true;
    }
    if (!usageSaved && (!usageSavedAt || !haveData || millis() - usageSavedAt > 10 * 60000)) {  // seldom: the memory wears
      settings.putBytes("usageLast", &usageKnown, sizeof usageKnown);
      usageSaved = true, usageSavedAt = millis() | 1;
    }
    const bool newWeather = net.take(netWeather);
    if (const Net::Easy easy = net.easyNews()) {
      if (easy == Net::EASY_READY) hostf("NET easy\t%s", net.easyCode());
      else hostf("NET easy\t%s", easy == Net::EASY_GOT ? "got" : "failed");
    }
    if (scanFor && net.scanDone()) {
      scanFor = 0;
      for (int i = 0; i < net.foundCount(); i++) hostf("NET %d %d\t%s", net.foundAt(i).bars, net.foundAt(i).locked, net.foundAt(i).ssid);
      hostf("NET end");
    }
    Clock own = wall;
    if ((net.ownTime() || !haveData) && net.wallTime(own, net.is24Hour())) {
      if (haveData) strlcpy(own.city, wall.city, sizeof own.city);
      if (strcmp(own.time, wall.time) || strcmp(own.ampm, wall.ampm) || strcmp(own.day, wall.day) || strcmp(own.city, wall.city)) dirty |= (page == PAGE_HOME || page == PAGE_STATS) && !showVolume;
      wall = own;
    }
    if (newWeather) {
      weatherToldAt = millis() | 1;
      strlcpy(wall.temp, netWeather.temp, sizeof wall.temp);
      strlcpy(wall.sky, netWeather.sky, sizeof wall.sky);
      strlcpy(wall.range, netWeather.range, sizeof wall.range);
      strlcpy(wall.wind, netWeather.wind, sizeof wall.wind);
      wall.icon = netWeather.icon;
      for (int i = 0; i < FORECAST_DAYS; i++) forecast[i] = netWeather.days[i];
      hours = netWeather.hours;
      dirty |= page == PAGE_HOME && !showVolume;
    }
    if (weatherToldAt && epochNow()) weatherSeen = epochNow() - max(0, (int)(millis() - weatherToldAt)) / 1000, weatherToldAt = 0;
    if (weatherSeen != weatherSaved && weatherSeen && (weatherSeen - weatherSaved > 1800 || (!haveData && net.state() != NET_ONLINE))) {  // seldom: the memory wears
      if (auto *keep = new (std::nothrow) SavedWeather) {
        keep->seen = weatherSaved = weatherSeen;
        keep->clock = wall;
        for (int i = 0; i < FORECAST_DAYS; i++) keep->days[i] = forecast[i];
        keep->hours = hours;
        settings.putBytes("weatherLast", keep, sizeof *keep);
        delete keep;
      }
    }
  }
  if (haveData && millis() - lastData > DATA_STALE_MS) {
    haveData = false;
    if (claudeVia == VIA_USB) claudeGone();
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
  diceStep();
  if (listGlide.step(listScroll, listSelected, millis()) && page == PAGE_SETTINGS && listFlow() && !panel) dirty = true;
  if (settingsGlide.step(settingsScroll, settingsSelected, millis()) && page == PAGE_SETTINGS && !panel) dirty = true;
  if (page == PAGE_HOME && forecastView && !timerView && !panel && !showVolume && !showNote && !covered()) {  // the forecast's icons play their loops; the clock's stands still
    static uint32_t shown = 0;
    const uint32_t steps = Ui::forecastSteps(wall, forecast, hours, epochNow() ? epochNow() + net.zoneSeconds() : 0, forecastSlide, millis());
    if (steps != shown) shown = steps, dirty = true;
  }
  if (calendarGlide.step(calendarScroll, calendarMonth, millis()) && page == PAGE_HOME && calendarView && !panel) dirty = true;
  if (forecastGlide.step(forecastSlide, forecastPage, millis()) && page == PAGE_HOME && forecastView && !panel) dirty = true;
  if (readGlide.step(readScroll, readTop, millis()) && page == PAGE_CLAUDE && !panel) dirty = true;
  if (askGlide.step(askScroll, askTop, millis()) && askShown) dirty = true;
  {  // names too long for their button run while the list stands still
    static uint32_t movedAt = 0, drawnAt = 0;
    static uint32_t where = 0;
    const float at = page * 100 + flow * 10000 + claudeView * 1000 + (page == PAGE_CLAUDE ? claudeView == CV_LIST ? sessScroll : 0 : page == PAGE_MEMO ? memoScroll : alarmListShown() ? alarmScroll : flow == FLOW_NONE ? settingsScroll : listScroll);
    const uint32_t now = hashOf(at, int(panel), noteScroll, int(noteOpen), noteCount, int(scrubView), (const char *)title, (const char *)artist, (const char *)notes[0].title);
    if (now != where) where = now, movedAt = millis();
    Ui::tickMs = millis() - movedAt;
    if (Ui::ticking && millis() - drawnAt >= 33 && (!panel || panel == PANEL_QUICK) && !sliding && !covered() && !showVolume && !showNote && millis() - lastActivity < DIM_AFTER_MS) drawnAt = millis(), Ui::ticking = false, dirty = true;
  }
  if (histGlide.step(histScroll, histTop, millis()) && page == PAGE_CLAUDE && !panel) dirty = true;
  if (sessGlide.step(sessScroll, sessSelected, millis()) && page == PAGE_CLAUDE && !panel) dirty = true;
  if (page != PAGE_CLAUDE) claudeView = CV_TALK;
  if (sessionView() && !claude->session(sessionOpen) && !talking) claudeView = CV_LIST, dirty = true;  // it ended
  if (stopAskedAt && millis() - stopAskedAt > 4000) stopAskedAt = 0, dirty = true;
  if (claudeView != CV_TALK) {  // looked at: kept up to date
    static uint32_t listedAt = 0;
    if (!talking && claude->online && millis() - listedAt > 5000) listedAt = millis(), claudeSend("KL");
    static uint32_t minuteAt = 0;
    if (claudeView == CV_USAGE && millis() - minuteAt > 10000) minuteAt = millis(), dirty = true;
  }
  if (page == PAGE_CLAUDE && !panel && !covered()) {  // it moves while it listens and thinks
    static uint32_t movedAt = 0;
    if ((talking || claude->state == Claude::THINKING || claude->state == Claude::WORKING) && millis() - movedAt >= (talking ? 25 : 40)) movedAt = millis(), dirty = true, lastActivity = millis();
  }
  remoteTick();
  historyTick();
  askTick();
  talkPump();
  static int flownPast = 0;  // a tick for every entry that flies by, as when the ring is turned
  if (const ShownList l = shownList(); l.glide) {
    const int at = constrain((int)lroundf(*l.scroll), l.first, l.last);
    if (at != flownPast && l.glide->flying && !panel && l.ticks) haptic(EFFECT_TICK), lastActivity = millis();
    flownPast = at;
  }
  static Flow flowWas = FLOW_NONE;
  static bool onSettings = false;
  if (flow != flowWas && onSettings && page == PAGE_SETTINGS && (flow == FLOW_NONE || listFlow())) listLift = flow == FLOW_NONE ? -1 : 1, liftGlide = Glide();
  flowWas = flow, onSettings = page == PAGE_SETTINGS;
  if (page != PAGE_SETTINGS || sliding) listLift = 0;
  if (listLift != 0 && liftGlide.step(listLift, 0, millis())) dirty = true;
  if (!showVolume || volumeRing < 0 || volume < 0) volumeRing = volume, volumeGlide = Glide();
  else if (volumeGlide.step(volumeRing, volume, millis())) dirty = true;
  const bool clockShown = page == PAGE_HOME && !overClock() && !panel && !sliding && !showVolume && !showNote && !covered();
  if (strcmp(timeWas, wall.time)) {
    if (clockShown && timeWas[0] && wall.time[0]) strlcpy(rollFrom, timeWas, sizeof rollFrom), rollAt = millis() | 1;
    strlcpy(timeWas, wall.time, sizeof timeWas);
  }
  static uint32_t fadedAt = 0;
  const float usageLive = usageKnown.live(epochNow()) ? 1 : 0;
  if (usage.live != usageLive && millis() - fadedAt >= 30) {  // the colours fade to grey, or come back
    fadedAt = millis();
    usage.live = usageLive ? fminf(1, usage.live + 0.05f) : fmaxf(0, usage.live - 0.05f);
    clockUnderReady = false;
    if (clockShown) dirty = true;
  }
  if (rollAt) {
    if (!clockShown || millis() - rollAt > Ui::ROLL_MS) rollAt = 0;
    dirty = true;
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
  if (showNote && !pressHeld && millis() - noteShownAt > NOTE_SHOW_MS) {  // not from under a finger
    showNote = false;
    dirty = true;
  }
  static uint32_t lastStep = 0;
  uint32_t now = millis();
  const float dt = min(now - lastStep, (uint32_t)50) / 1000.0f;
  if (sliding) fadeAt = 0;
  if (sliding && covered()) {
    sliding = false;
    noteAway = -1;
    frameOld = true;
    dirty = true;
  } else if (sliding) {
    static float drawnAt = 0;
    static uint32_t slideShownUs = 0;
    const float before = slideX;
    if (!slideHeld) springStep(slideX, slideSpeed, slideTarget, SETTLE, dt);
    const bool past = slideTarget ? fabsf(slideX) >= SCREEN : before * slideX < 0;  // a hard flick gets there at speed
    if (!slideHeld && (past || (fabsf(slideTarget - slideX) < 1 && fabsf(slideSpeed) < 60))) {
      slideFinish();
    } else if (slideX != drawnAt && micros() - slideShownUs > 15000) {  // the display shows about 60 a second
      drawnAt = slideX;
      slideShownUs = micros();
      slideDraw();
    }
  }
  lastStep = now;
  static bool noteWasOpen = false, popupWas = false;
  if (notePopup() != popupWas) popupWas = !popupWas, clockUnderReady = false;
  if (noteOpen != noteWasOpen) noteWasOpen = noteOpen, clockUnderReady = false;
  static ClaudeView viewWas = CV_TALK;
  if (claudeView != viewWas) viewWas = claudeView, clockUnderReady = false;
  const bool claudeOver = page == PAGE_CLAUDE && claudeView != CV_TALK && !talking;
  if (!popupWas && !noteOpen && !overClock() && !cameraReview && !slideToPage && !claudeOver) clockUnderReady = false;  // drawn afresh each time one of them opens
  if (checking) {  // nothing is drawn: the screen is off
  } else if (dirty && !sliding && !edgeTouch) {
    dirty = false;
    const bool fading = fadeAt;
    const uint32_t t0 = micros();
    draw();
    if (page == PAGE_HOME && forecastView && !panel && !fading) {
      const uint32_t end = micros();
      const bool moved = forecastSlide != forecastTimes.slide;
      (moved ? forecastTimes.pages : forecastTimes.icons).add(end - t0, moved ? end - forecastTimes.at : 0);
      forecastTimes.slide = forecastSlide, forecastTimes.at = end;
    }
    else if (const uint32_t end = micros(); !fading) {
      if (end - forecastTimes.last < 60000) forecastTimes.moving.add(end - t0, end - forecastTimes.last);
      forecastTimes.last = end;
    }
    if (fading) fadeOther += micros() - t0, fadeDraws++;
    fadeDraw();
    frameMs = millis() - now;
  } else if (fadeAt && !sliding) {
    fadeDraw();
  } else if (!sliding && !dirty && !edgeTouch && (popupWas || (panel ? noteOpen : (page == PAGE_HOME && overClock()) || (page == PAGE_CAMERA && cameraReview) || claudeOver)) && !showVolume && !ringing &&
             (!clockUnderReady || strcmp(clockUnderTime, wall.time) || ((timerView || claudeOver) && millis() - clockUnderMs > 5000))) {
    // Idle: draw the clock that is revealed when this is swiped away, so the swipe can follow the finger straight away.
    drawClockUnder(clockFrame);
    clockUnderReady = true;
    clockUnderMs = millis();
    strlcpy(clockUnderTime, wall.time, sizeof clockUnderTime);
  }
  else if (static uint32_t lookedAt = 0; !sliding && !dirty && !fingerDown && !edgeTouch && page == PAGE_HOME && !timerView && !covered() && millis() - lookedAt > 500) {
    // Idle: the forecast's icons, one a turn, so it opens and moves smoothly.
    catchUp();  // the next line can clear pictures that the last record uses
    if (!Ui::forecastAhead(wall, forecast, hours, epochNow() ? epochNow() + net.zoneSeconds() : 0, net.zoneSeconds(), net.southern())) lookedAt = millis();
  }
  else if (!sliding && !dirty && !fingerDown && !edgeTouch && !panel && page == PAGE_HOME && timerView && !alarmEditing && !showNote && !covered() && (!tabReady || millis() - tabAt > 1000))
    drawTab();
  else if (!sliding && !dirty && !fingerDown && !edgeTouch && !showVolume && !showNote && !covered()) {
    // Idle: keep the notification panel and the app menu drawn, so a swipe can follow the finger straight away.
    for (int side = 0; side < 2; side++) {
      if (sideWant(side) && !sideIsReady(side) && sideFrame[side]) {
        drawSide(side);
        sideKey[side] = sideWant(side);
        break;  // one a turn, so touches and the ring are still looked at
      }
    }
  }
  if (frameBehind && !dirty && millis() - drawnMs > 60) catchUp();  // nothing has moved for a moment
  updateBacklight();
  delay(1);
}
