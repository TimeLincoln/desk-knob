#include <algorithm>
#include <vector>
#include <string>
// Draws every screen the way the knob does, on the PC, with made-up data: a strip of 360 x 360 pictures as a PPM on stdout.
// Run from the top folder (it reads art/sd/weather). tools/make_docs.py builds it and picks the screens for docs/pages.png.
#include "../src/ui.h"
#include "../src/claude.h"
#include "../src/power.h"
static std::vector<std::string> names;
static std::vector<uint16_t> artA, artB;
static void makeArt(std::vector<uint16_t> &v, int w, int h, int seed) {
  v.resize(w * h);
  for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
    float fx = (float)x / w, fy = (float)y / h, dx = fx - 0.5f, dy = fy - 0.5f, r = sqrtf(dx * dx + dy * dy);
    int R = 40 + 180 * fx, G = 60 + 120 * fy, B = 200 - 120 * fx;
    if (r < 0.28f) { R = 250; G = 220 - seed * 40; B = 120 + seed * 60; }
    if (r > 0.27f && r < 0.31f) { R = 20; G = 20; B = 40; }
    v[y * w + x] = rgb(R, G, B);
  }
}
static void loadWeatherArt() {
  const char *names[10] = {"clear-day", "clear-night", "partly-cloudy-day", "partly-cloudy-night", "cloudy", "fog", "rain", "sleet", "snow", "thunderstorms"};
  for (int style = 0; style < 2; style++) for (int i = 0; i < 10; i++) {
    char path[200]; snprintf(path, sizeof path, "art/sd/weather/%s-%s.wxi", style ? "fill" : "line", names[i]);
    FILE *f = fopen(path, "rb"); if (!f) continue;
    unsigned char h[16]; if (fread(h, 1, 16, f) != 16) { fclose(f); continue; }
    int size = h[4] | h[5] << 8, frames = h[6] | h[7] << 8, loop = h[8] | h[9] << 8;
    size_t px = (size_t)size * size * frames;
    uint16_t *c = (uint16_t *)malloc(px * 2); uint8_t *a = (uint8_t *)malloc(px);
    if (fread(c, 2, px, f) == px && fread(a, 1, px, f) == px) {
      WeatherArt &art = (style ? kWeatherFlat : kWeatherLine)[i];
      art.color = c; art.alpha = a; art.frames = frames; art.loopMs = loop; art.shiftX = (signed char)h[10]; art.shiftY = (signed char)h[11];
    }
    fclose(f);
  }
}
int main(int argc, char **argv) {
  loadWeatherArt();
  switches.still = true;  // each picture by itself
  std::vector<uint16_t> f(SCREEN * SCREEN);
  // "record": the way the knob draws, each screen over the one before, only what changed
  const bool record = argc > 1 && !strcmp(argv[1], "record");
  // "docs": milder made-up data, for the picture in the README; without it the widest and longest there is, to see that it fits
  const bool docs = argc > 1 && !strcmp(argv[1], "docs");
  static Recorder recorder;
  recorder.begin(malloc(Recorder::size()));
  Tiles held;
  long drawn = 0, mostOps = 0;
  Clock c;
  strcpy(c.time, "10:48"); strcpy(c.ampm, "PM"); strcpy(c.date, "WED, DEC"); strcpy(c.day, "23");
  strcpy(c.temp, "-12°"); strcpy(c.sky, "Partly cloudy"); strcpy(c.range, "H 101°  L -12°"); c.icon = ICON_PARTLY_DAY; strcpy(c.city, "San Francisco"); strcpy(c.wind, "12 mph SW");
  Stats s; s.cpu = 62; s.cpuTemp = 71; s.ram = 62; s.ramTenthsGb = 194; s.gpu = 27; s.gpuTemp = 42; s.netDown = 12400000; s.netUp = 840000;
  Hours h; h.start = 1766599200; h.count = 30; strcpy(h.feels, "33°"); strcpy(h.humidity, "64%");
  for (int i = 0; i < 30; i++) h.temp[i] = 38 - i, h.icon[i] = i % 3 ? ICON_PARTLY_NIGHT : ICON_RAIN, h.chance[i] = i % 3 ? 0 : 60;
  Day d[3]; const int icons[3] = {ICON_SUN, ICON_RAIN, ICON_CLOUD};
  for (int i = 0; i < 3; i++) { strcpy(d[i].name, "Wed"); strcpy(d[i].high, "101°"); strcpy(d[i].low, "-12°"); strcpy(d[i].chance, "100%"); d[i].icon = icons[i]; }
  makeArt(artA, 128, 128, 0); makeArt(artB, 128, 85, 1);
  Art square{artA.data(), 128, 128}, wide{artB.data(), 128, 85};
  Usage u; u.fiveHour = 34; u.sevenDay = 78; strcpy(u.fiveReset, "resets in 3h 34m"); strcpy(u.sevenReset, "resets in 6d 23h");
  Usage hot = u; hot.fiveHour = 93;
  Note notes[3];
  for (Note &x : notes) { strcpy(x.app, "Discord"); strcpy(x.title, "New message from someone long"); strcpy(x.body, "Are you around later tonight for a couple of games?"); }
  if (docs) {
    strcpy(c.time, "6:24"), s.at[0] = s.cpu, s.at[1] = s.ram, s.at[2] = s.gpu;
    strcpy(c.temp, "64°"), strcpy(c.range, "H 68°  L 53°"), strcpy(c.wind, "9 mph W"), strcpy(h.feels, "63°");
    const char *day[] = {"Thu", "Fri", "Sat"}, *high[] = {"67°", "61°", "64°"}, *low[] = {"54°", "52°", "50°"}, *chance[] = {"", "80%", "10%"};
    for (int i = 0; i < 3; i++) strcpy(d[i].name, day[i]), strcpy(d[i].high, high[i]), strcpy(d[i].low, low[i]), strcpy(d[i].chance, chance[i]);
    for (int i = 0; i < 30; i++) h.temp[i] = 62 - i / 2, h.icon[i] = i % 4 == 3 ? ICON_RAIN : i % 4 == 2 ? ICON_CLOUD : ICON_PARTLY_NIGHT, h.chance[i] = i % 4 == 3 ? 40 : 0;
    strcpy(notes[0].app, "Mail"), strcpy(notes[0].title, "Dinner on Friday?");
    strcpy(notes[1].app, "Discord"), strcpy(notes[1].title, "New message");
    strcpy(notes[2].app, "Mail"), strcpy(notes[2].title, "Build finished");
  }
  const int v[] = {3, 6, 8, 10, 12, 20}; const float still[] = {1,1,1,1,1,1}, full[] = {1,1,1,1,1,1}, spin[] = {1,1,1,0.45f,1,1}, land[] = {1,1,1,1,1,1};
  const int lit[DICE] = {0, 0, 0, 0, 0, 90}, litSpin[DICE] = {0, 0, 0, 90, 0, 0}, none[DICE] = {}; const int blank[DICE] = {};
  struct Shot { const char *name; int kind; };
  const Shot shots[] = {
    {"speaker setting", 330}, {"speaker known", 331}, {"speaker found", 332}, {"speaker volume", 333},
    {"Clock", 0}, {"sym1", 200}, {"sym2", 201}, {"sym3", 202}, {"bat1", 203}, {"bat2", 204}, {"bat3", 205}, {"bat4", 206}, {"Memo ready", 90}, {"Clock, no usage", 103}, {"n1", 104}, {"n2", 105}, {"n3", 106}, {"v0", 100}, {"v1", 101}, {"v2", 102}, {"s0", 98}, {"s1", 99}, {"l0", 95}, {"p0", 96}, {"p1", 97}, {"m1", 91}, {"m2", 92}, {"m3", 93}, {"m4", 94}, {"Live", 84}, {"LiveScrub", 85}, {"Long", 82}, {"LongScrub", 83}, {"Cold", 80}, {"Hot", 81}, {"Clock, timer running", 1}, {"Clock, limit nearly used", 2}, {"Menu (swipe up)", 3}, {"Menu, other slice", 4},
    {"Swipe down", 5}, {"Brightness", 6}, {"Forecast", 7}, {"Moon", 970}, {"Moon, half way", 971}, {"Moon, crescent", 972}, {"Moon, from the south", 973}, {"Moon, full today", 974}, {"Moon, no date", 975}, {"Calendar", 950}, {"Calendar, six weeks", 951}, {"Calendar moving", 952}, {"Calendar, short month", 953}, {"Timer", 8}, {"Now playing", 9}, {"Nothing playing", 10},
    {"PC stats", 11}, {"Scroll", 12}, {"Dice", 13}, {"Dice rolling", 14}, {"Notification", 15}, {"Alarm", 16}, {"Volume", 17}, {"Timer low", 18}, {"Timer paused", 19}, {"Sun", 20}, {"Rain", 21}, {"Night", 22}, {"Snow", 23}, {"wl", 70}, {"kb", 71}, {"kb2", 72}, {"kb3", 73}, {"settings", 60}, {"settings2", 61}, {"settings3", 63}, {"settings4", 64}, {"menu6", 62}, {"usage short", 50}, {"usage long", 51}, {"scrub sq", 40}, {"scrub wide", 41}, {"scrub none", 42}, {"scrub live", 43}, {"np bar", 44}, {"all 100", 36}, {"all low", 37}, {"cpu hot", 33}, {"ram hot", 34}, {"gpu hot", 35}, {"stats hot", 31}, {"stats fast", 32}, {"m1", 27}, {"m2", 28}, {"m3", 29}, {"m4", 30}, {"24h", 24}, {"24h timer", 25}, {"24h rain timer", 26}, {"roll", 207}, {"roll2", 208}, {"lift", 209}, {"stale", 210}, {"fading", 211}, {"live", 0}, {"none", 212}, {"none, charging", 213}, {"none, badge", 214}, {"no time", 215}, {"back place", 220}, {"back find", 221}, {"back search", 222}, {"back row", 223}, {"back moving", 224}, {"bounce top", 225}, {"bounce settings", 226}, {"bounce end", 227}, {"claude", 230}, {"claude hears", 231}, {"claude thinks", 232}, {"claude answers", 233}, {"claude ask", 234}, {"claude ask long", 235}, {"forecast days", 240}, {"forecast between", 241}, {"forecast night", 242}, {"Computer", 243}, {"Computers", 244}, {"Computer swiped", 245}, {"Computer moved", 246}, {"Dial dragged", 247}, {"Claude busy", 248}, {"Claude, sessions there", 250}, {"Sessions", 251}, {"Session", 252}, {"Limits", 253}, {"Session stop", 254}, {"Clock, sessions waiting", 260}, {"Clock, and notifications", 261}, {"Clock, PC over Wi-Fi", 262}, {"Clock, Wi-Fi and Bluetooth", 263}, {"Clock, Wi-Fi, notification", 264}, {"Preferred link", 265}, {"Preferred link, dragged", 266}, {"Settings, volume control", 267}, {"Ticker, standing", 268}, {"Ticker, running", 269}, {"Ticker, menu", 270}, {"Ticker, notifications", 271}, {"Ticker, song", 272}, {"Ticker, scrub", 273}, {"Ticker, scrub without cover", 274}, {"Ticker, session", 275}, {"Panel, 85%", 276}, {"Panel, 45%", 277}, {"Panel, 18%", 278}, {"Panel, 6%", 279}, {"Panel, plugged in", 280}, {"Notifications", 281}, {"Notifications, moving", 282}, {"Notifications, further", 283}, {"Notifications, end", 284}, {"Notification, swiped", 285}, {"Notification, open", 286}, {"Boot", 290}, {"Boot 2", 291}, {"Boot 3", 292}, {"Boot 4", 293}, {"Boot, done", 294}, {"Timer", 300}, {"Alarms", 301}, {"Alarms, further", 302}, {"No alarms", 303}, {"Alarm, new", 304}, {"Alarm, set", 305}, {"Alarm swiped", 306}, {"Alarm, every day", 307}, {"Alarm, widest", 308}, {"Screen timeout", 310}, {"Alarm, widest 24", 309}, {"Session history", 320}, {"Sessions, no back", 321}, {"Forecast sun", 920}, {"Forecast night", 921}, {"Forecast rain, unread", 922}, {"Forecast long name", 923}, {"Camera", 940}, {"Pairing", 941}, {"Typing on the PC", 942}, {"Auto-dim", 943}, {"USB storage", 944}, {"Section, settled", 960}, {"Section, 25%", 961}, {"Section, half", 962}, {"Section, 80%", 963}, {"Section, next", 964}};
  // (200 up: the clock's link symbols and the battery setting)
  const int N = sizeof shots / sizeof *shots;
  std::vector<uint8_t> out((size_t)SCREEN * N * SCREEN * 3);
  for (int n = 0; n < N; n++) {
    Ui ui = record ? Ui(recorder) : Ui(f.data());
    switch (shots[n].kind) {
      case 0: ui.clock(c, -1, 0, false, &u); break;
      case 200: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(true, true, true, false, true); break;
      case 201: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(true, true, true, true, true); ui.topLine(3, ""); break;
      case 202: ui.clock(c, -1, 0, false, nullptr); ui.linkSymbols(true, true, false, false, false); break;
      case 960: case 961: case 962: case 963: case 964: { const float by[] = {0, 0.25f, 0.5f, 0.8f, 1}; ui.settings(Ui::SETTING_LINKS + by[shots[n].kind - 960], "Home", "Automatic", true, false, true, true, "desktop", LINK_WIFI, LINK_USB, "Off", "72%", 72, false); break; }
      case 944: ui.settings(Ui::SETTING_STORAGE, "Home", "Automatic", true, false, true, true, "desktop", LINK_USB, LINK_USB, "Off", "72%", 72, true, "desktop", true, "5 minutes", "Living room", "1 minute", "On, in use"); break;
      case 943: ui.settings(Ui::SETTING_DIM, "Home", "Automatic", true, false, true, true, "desktop", LINK_WIFI, LINK_USB, "Off", "72%", 72, false); break;
      case 310: ui.settings(Ui::SETTING_SLEEP, "Home", "Automatic", true, false, true, true, "desktop", LINK_WIFI, LINK_USB, "Off", "72%", 72, false); break;
      case 203: ui.settings(Ui::SETTING_BATTERY, "Home", "Automatic", true, false, true, true, "desktop", LINK_USB, LINK_USB, "Off", "Last seen 72%", 72, true); break;
      case 226: ui.settings(Ui::SETTING_COUNT - 0.75f, "Home", "Automatic", true, false, true, true, "desktop", LINK_USB, LINK_USB, "Off", "72%", 72, false); break;
      case 223: case 224: case 225: case 227: { MenuRow rows[3] = {{"Wi-Fi", "On", MI_WIFI, MK_SWITCH_ON}, {"Connected", "Home", MI_WIFI, MK_FORGET}, {"Join a network", "", MI_PLUS, MK_PLAIN}}; ui.menu(shots[n].kind == 223 ? -1 : shots[n].kind == 225 ? -1.25f : shots[n].kind == 227 ? 2.25f : -0.4f, "Wi-Fi", rows, 3); break; }
      case 230: ui.claudeTalk(false, 0, 0, ""); break;
      case 231: ui.claudeTalk(true, 4, 0.42f, ""); break;
      case 232: case 233: {
        static Claude k;
        char u[] = "KU How is the weather app coming along?", t0[] = "KT 0\tIt is adding the week ahead and is busy right now. It fixed the two failing tests and is comparing the icons with the drawings.",
             t1[] = "KT 1\t\x1e\x1eThe notes session waits for permission to run a build.", e[] = "KE 2";
        k.line(u);
        if (shots[n].kind == 233) k.line(t0), k.line(t1), k.line(e);
        ui.claudeText(k.lines, k.lineCount, shots[n].kind == 233 ? 1.4f : 0, shots[n].kind == 232, "Reading a session", 300);
        break;
      }
      case 234: case 235: {
        static Claude k;
        const bool big = shots[n].kind == 235;
        char p[] = "KP 0123abcd\tweather-app\tBash\t1\t1", w[] = "KW 0123abcd\tRemove the old build folder and compile everything again",
             w2[] = "KW 0123abcd\tRun the tests", q[] = "KQ 0123abcd\t0\trm -rf build && cmake -B build -G Ninja\x1e" "cmake --build build -j 12 2>&1 | tail -20\x1e./build/tests/run --all --verbose --output=/home/user/Projects/some/long/path/without/any/spaces/results.json\x1e" "echo finished && ls -la build/tests",
             q2[] = "KQ 0123abcd\t0\tmake test";
        k.line(p), k.line(big ? w : w2), k.line(big ? q : q2);
        Asking *a = k.first();
        ui.ask(a->session, a->why, a->lines, a->lineCount, 0, a->whole, !big, 1);
        break;
      }
      case 220: { MenuRow rows[2] = {{"Automatic", "From your Wi-Fi", MI_NONE, MK_PLAIN}, {"City or ZIP code", "Search", MI_NONE, MK_PLAIN}}; ui.menu(0, "Location", rows, 2); break; }
      case 221: ui.noEye = true; ui.keyboard("City or ZIP", "San Fr", false, -1, 0, -1, "Find"); break;
      case 222: ui.message("Searching"); ui.topTitle("Location"); break;
      case 215: ui.clock(Clock(), -1, 0, false, nullptr); ui.linkSymbols(false, false, false, false, false, false); break;
      case 212: case 213: case 214: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(shots[n].kind != 212, false, false, shots[n].kind == 214, true, false); if (shots[n].kind == 214) ui.topLine(3, ""); break;
      case 210: case 211: { Usage v = u; v.live = shots[n].kind == 210 ? 0 : 0.5f; ui.clock(c, -1, 0, false, &v); break; }
      case 207: case 208: ui.rollFrom = "9:59"; ui.rollMs = shots[n].kind == 207 ? 130 : 260; { Clock k = c; strcpy(k.time, "10:00"); ui.clock(k, -1, 0, false, &u); } break;
      case 209: { ui.lift = 0.5f; MenuRow rows[3] = {{"Wi-Fi", "On", MI_WIFI, MK_SWITCH_ON}, {"Connected", "Home", MI_NONE, MK_FORGET}, {"Join a network", "", MI_NONE, MK_PLAIN}}; ui.menu(0, "Wi-Fi", rows, 3); break; }
      case 205: case 206: {
        Power p;
        for (int i = 0; i < 9000; i++) p.read(4000 - i / 60, i * 1000);
        if (shots[n].kind == 206) p.read(4600, 9000000);
        MenuRow rows[Power::ROWS]; char values[Power::ROWS][32];
        for (int i = 0; i < Power::ROWS; i++) p.value(i, values[i], 32), rows[i] = {Power::name(i), values[i], MI_NONE, MK_PLAIN};
        ui.menu(shots[n].kind == 205 ? 5 : 1, "Battery", rows, Power::ROWS); break;
      }
      case 204: ui.settings(Ui::SETTING_BATTERY, "Home", "Automatic", true, false, true, true, "desktop", LINK_USB, LINK_USB, "Off", "72%", 72, false); break;
      case 1: ui.clock(c, 272, 300, true, &u); break;
      case 18: ui.clock(c, 70, 300, true, &u); break;
      case 20: { Clock k = c; k.icon = ICON_SUN; strcpy(k.sky, "Sunny"); ui.clock(k, -1, 0, false, &u); break; }
      case 21: { Clock k = c; k.icon = ICON_RAIN; strcpy(k.sky, "Rain showers"); ui.clock(k, -1, 0, false, &u); break; }
      case 22: { Clock k = c; k.icon = ICON_MOON; strcpy(k.sky, "Clear"); ui.clock(k, 140, 300, true, &u); break; }
      case 23: { Clock k = c; k.icon = ICON_SNOW; strcpy(k.sky, "Snow"); ui.clock(k, -1, 0, false, &u); break; }
      case 24: { Clock k = c; strcpy(k.time, "22:48"); k.ampm[0] = 0; ui.clock(k, -1, 0, false, &u); break; }
      case 25: { Clock k = c; strcpy(k.time, "22:48"); k.ampm[0] = 0; ui.clock(k, 272, 300, true, &u); break; }
      case 26: { Clock k = c; strcpy(k.time, "08:05"); k.ampm[0] = 0; k.icon = ICON_RAIN; strcpy(k.sky, "Rain showers"); ui.clock(k, 150, 300, true, &u); break; }
      case 27: ui.media("Déjà Vu (Extended Club Mix) 2026", "Some Artist", true, 83, 245, true); break;
      case 28: ui.media("Bohemian Rhapsody", "Queen", true, 150, 354, true); break;
      case 29: ui.media("A Very Long Song Title That Keeps Going On And On Forever", "Some Artist", false, 40, 300, true); break;
      case 30: ui.media("Strawberry Fields Forever", "The Beatles", true, 300, 330, true); break;
      case 31: { Stats k = s; k.cpu = 94; k.ram = 93; k.gpu = 99; k.ramTenthsGb = 122; k.cpuTemp = 88; k.netDown = 0; k.netUp = 300; k.at[0] = k.cpu, k.at[1] = k.ram, k.at[2] = k.gpu; { ui.stats(k); ui.topLine(0, "10:48", true); } break; }
      case 32: { Stats k = s; k.cpu = 8; k.ram = 71; k.netDown = 118000000; k.netUp = 2500000; k.at[0] = k.cpu, k.at[1] = k.ram, k.at[2] = k.gpu; { ui.stats(k); ui.topLine(0, "10:48", true); } break; }
      case 33: { Stats k = s; k.cpu = 96; k.at[0] = k.cpu, k.at[1] = k.ram, k.at[2] = k.gpu; { ui.stats(k); ui.topLine(0, "10:48", true); } break; }
      case 34: { Stats k = s; k.ram = 95; k.at[0] = k.cpu, k.at[1] = k.ram, k.at[2] = k.gpu; { ui.stats(k); ui.topLine(0, "10:48", true); } break; }
      case 35: { Stats k = s; k.gpu = 98; k.at[0] = k.cpu, k.at[1] = k.ram, k.at[2] = k.gpu; { ui.stats(k); ui.topLine(0, "10:48", true); } break; }
      case 36: { Stats k = s; k.cpu = 100; k.ram = 100; k.gpu = 100; k.at[0] = k.cpu, k.at[1] = k.ram, k.at[2] = k.gpu; { ui.stats(k); ui.topLine(0, "10:48", true); } break; }
      case 37: { Stats k = s; k.cpu = 3; k.ram = 5; k.gpu = 0; k.at[0] = k.cpu, k.at[1] = k.ram, k.at[2] = k.gpu; { ui.stats(k); ui.topLine(0, "10:48", true); } break; }
      case 40: ui.scrub("Bohemian Rhapsody", "Queen", 150, 354, true, &square); break;
      case 41: ui.scrub("A Long Song Title That Needs Fitting In", "Some Artist With A Long Name", 40, 300, true, &wide); break;
      case 42: ui.scrub("Déjà Vu (Extended Club Mix) 2026", "Some Artist", 83, 245, true, nullptr); break;
      case 43: ui.scrub("Radio Stream", "Live", 1830, 0, false, nullptr); break;
      case 44: ui.media("Bohemian Rhapsody", "Queen", true, 150, 354, true); break;
      case 50: { Usage v = u; v.fiveHour = 34; v.sevenDay = 78; strcpy(v.fiveReset, "resets in 59m"); strcpy(v.sevenReset, "resets in 2d 4h"); ui.clock(c, -1, 0, false, &v); break; }
      case 51: { Usage v = u; strcpy(v.fiveReset, "resets in 4h 59m"); strcpy(v.sevenReset, "resets in 6d 23h"); ui.clock(c, -1, 0, false, &v); break; }
      case 60: ui.settings(Ui::SETTING_WIFI, "Home network", "San Francisco", true, false, true, true); break;
      case 61: ui.settings(1.6f, "Not set up", "Automatic", false, true, true, true); break;
      case 62: ui.radial(5); break;
      case 63: ui.settings(Ui::SETTING_PLACE, "Home network", "San Francisco", true, false, true, true); break;
      case 64: ui.settings(Ui::SETTING_TURNED, "Home network", "San Francisco", true, false, false, true); break;
      case 71: ui.keyboard("Password", "hunter2", true, -1, 0); break;
      case 72: ui.keyboard("Password", "hunter2", false, 5, 0, 5); break;
      case 73: ui.keyboard("Password", "hunter2", true, 3, 1, -1); break;
      case 80: { Clock k = c; strcpy(k.temp, "-100°"); strcpy(k.range, "H 12°  L -100°"); k.icon = ICON_SNOW; strcpy(k.sky, "Snow"); strcpy(k.wind, "7 mph N"); ui.clock(k, -1, 0, false, &u); break; }
      case 81: { Clock k = c; strcpy(k.temp, "118°"); strcpy(k.range, "H 118°  L 96°"); k.icon = ICON_SUN; strcpy(k.sky, "Sunny"); strcpy(k.wind, "25 mph NW"); ui.clock(k, -1, 0, false, &u); break; }
      case 82: ui.media("Long Ambient Mix", "Some Artist", true, 3723, 7800, true); break;
      case 83: ui.scrub("Long Ambient Mix", "Some Artist", 3723, 7800, true, &square); break;
      case 84: ui.media("Live: lofi beats to relax to", "Some Channel", true, 3290, 3600, true, true); break;
      case 85: ui.scrub("Live: lofi beats to relax to", "Some Channel", 3598, 3600, true, &square, true); break;
      case 95: { const char *ti[6] = {"Dec 22 \u00b7 6:46 PM", "Dec 22 \u00b7 9:02 AM", "Dec 21 \u00b7 11:15 PM", "Dec 20 \u00b7 3:30 PM", "Dec 19 \u00b7 8:05 AM", "Dec 18 \u00b7 7:41 PM"}; int se[6] = {12, 95, 7, 340, 23, 41}; ui.memoList(1.0f, ti, se, 6); break; }
      case 96: ui.memoPlayer("Dec 22 \u00b7 6:46 PM", 47, 95, true, 0); break;
      case 97: ui.memoPlayer("Dec 22 \u00b7 6:46 PM", 47, 95, false, 30); break;
      case 98: ui.memo(1, 7, 0.08f, 12, 52, ""); break;
      case 99: ui.memo(1, 7, 0.86f, 12, 52, ""); break;
      case 100: ui.volume(45, false, "", ""); break;
      case 101: ui.volume(30, false, "", "", true); break;
      case 102: ui.volume(45, false, "Deja Vu (Extended Club Mix)", "Some Artist"); break;
      case 103: ui.clock(c, -1, 0, false, nullptr); break;
      case 104: { Clock k = c; strcpy(k.temp, "-100\u00b0"); strcpy(k.range, "H 12\u00b0  L -100\u00b0"); k.icon = ICON_SNOW; strcpy(k.sky, "Snow"); strcpy(k.wind, "7 mph N"); ui.clock(k, -1, 0, false, nullptr); break; }
      case 105: ui.settings(Ui::SETTING_USAGE, "Home network", "San Francisco", true, false, true, true); break;
      case 106: ui.clock(c, 272, 300, true, nullptr); break;
      case 90: ui.memo(0, 0, 0, 12, 52, ""); break;
      case 91: ui.memo(1, 7, 0.6f, 12, 52, ""); break;
      case 92: ui.memo(2, 12, 0, 13, 52, ""); break;
      case 93: ui.memo(3, 0, 0, 0, 0, "No card in the slot"); break;
      case 94: ui.radial(5); break;
      case 70: { const char *n[] = {"Guest", "Home network", "Neighbors 5G", "CoffeeShop", "Linksys"}; int b[] = {2, 3, 1, 2, 1}; bool l[] = {false, true, true, false, true}; ui.wifiList(1.0f, n, b, l, 5); break; }
      case 19: ui.clock(c, 140, 300, false, &u); break;
      case 2: ui.clock(c, -1, 0, false, &hot); break;
      case 3: ui.radial(0); break;
      case 4: ui.radial(3); break;
      case 5: ui.quickPanel(notes, 3, true, false); break;
      case 6: ui.adjust("Brightness", 80, true, CREAM); break;
      case 7: ui.forecast(c, d, h, 1766600640, false, 0); break;
      case 243: ui.settings(Ui::SETTING_COMPUTER, "Home", "Automatic", true, false, true, true, "desktop", LINK_WIFI, LINK_USB, "Off", "72%", 72, false, "desktop"); break;
      case 260: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(true, true, true, 1, true); ui.topLine(0, "", false, 1); break;
      case 261: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(true, true, true, 2, true); ui.topLine(3, "", false, 2); break;
      case 262: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(false, false, false, 0, true, 2); break;
      case 263: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(true, false, true, 0, true, 1); break;
      case 264: ui.clock(c, -1, 0, false, &u); ui.linkSymbols(true, false, true, 1, true, 2); ui.topLine(3, ""); break;
      case 265: case 266: {
        const bool drag = shots[n].kind == 266;
        const MenuRow rows[3] = {{"USB", "In use", MI_USB, MK_PLAIN, false, false, drag ? 0.4f : 0.0f}, {"Wi-Fi", "Connected", MI_WIFI, MK_PLAIN, false, drag, drag ? -0.5f : 0.0f, drag ? 1.0f : 0.0f}, {"Bluetooth", "Not connected", MI_BLUETOOTH, MK_PLAIN}};
        ui.menu(drag ? 1 : 0, "Hold and drag", rows, 3);
        break;
      }
      case 267: ui.settings(Ui::SETTING_VOLUME, "Home", "Automatic", true, false, true, true, "desktop", LINK_USB); break;
      case 268: case 269: ui.tickMs = shots[n].kind == 268 ? 0 : 3000; ui.settings(Ui::SETTING_COMPUTER, "Home", "Automatic", true, false, true, true, "desktop", LINK_USB, LINK_USB, "Off", "72%", 72, false, "A computer with a long name"); break;
      case 276: case 277: case 278: case 279: case 280: { const int k = shots[n].kind - 276, level[] = {85, 45, 18, 6, 50}; ui.tickMs = 0; ui.quickPanel(notes, k == 4 ? 0 : 3, true, false, "desktop", LINK_USB, level[k], k == 4); break; }
      case 271: { ui.tickMs = 4000; Note many[2]; strcpy(many[0].title, "Your parcel will arrive between two and four"), strcpy(many[0].app, "Mail"), strcpy(many[1].title, "Short one"), strcpy(many[1].app, "Chat"); ui.quickPanel(many, 2, true, false); break; }
      case 281: case 282: case 283: case 284: case 285: { static Note many[6]; const char *say[] = {"Dinner on Friday?", "Your parcel will arrive between two and four", "Build finished", "Song of the day", "Backup done", "New sign-in"}; for (int i = 0; i < 6; i++) strcpy(many[i].title, say[i]), strcpy(many[i].app, "Mail"), many[i].seen = i > 1; const int k = shots[n].kind - 281; const float at[] = {0, 0.5f, 3, 5, 0}; ui.tickMs = 0; ui.quickPanel(many, 6, true, false, "desktop", LINK_USB, 72, false, at[k], k == 4 ? 1 : -1, 1); break; }
      case 300: ui.timer(272, 300, true, true); break;
      case 301: case 302: case 303: case 306: { MenuRow r[4] = {{"6:45 AM", "Weekdays", MI_NONE, MK_SWITCH_ON}, {"8:30 AM", "Sat Sun \u00b7 Bread out of the oven", MI_NONE, MK_SWITCH_OFF}, {"10:00 PM", "Once", MI_NONE, MK_SWITCH_ON}, {"Add alarm", "", MI_PLUS, MK_PLAIN}}; for (MenuRow &x : r) x.nameFirst = x.slides = true; ui.tickMs = 0; const int k = shots[n].kind; if (k == 303) ui.menu(0, "", r + 3, 1, 0, true); else ui.menu(k == 302 ? 2 : 0, "", r, 4, k == 306, true); break; }
      case 304: { Alarm a; ui.alarmEdit(a, 0, false); break; }
      case 308: { Alarm a; a.hour = 10, a.minute = 0; ui.alarmEdit(a, 0, false); break; }
      case 309: { Alarm a; a.hour = 20, a.minute = 0; ui.alarmEdit(a, 1, true); break; }
      case 307: { Alarm a; a.id = 1, a.hour = 12, a.minute = 0, a.days = 63; strcpy(a.label, "Bread out of the oven"); ui.alarmEdit(a, 1, false); break; }
      case 305: { Alarm a; a.id = 1, a.hour = 22, a.minute = 58, a.days = 21; ui.alarmEdit(a, 1, true); break; }
      case 290: case 291: case 292: case 293: case 294: { const float at[] = {0, 0.15f, 0.55f, 0.7f, 1}; ui.boot(at[shots[n].kind - 290]); break; }
      case 286: { static Note one; static Ui::Line lines[Ui::NOTE_LINES]; strcpy(one.app, "Mail"), strcpy(one.title, "Your parcel will arrive between two and four"), strcpy(one.body, "Our driver is on the way with your parcel. If nobody is at home it will be left with the neighbours, or you can choose another day on our website until noon today. Please have your code ready when the driver rings, as it is asked for at the door."); int k = Ui::wrap(kSmall, one.title, Ui::NOTE_WIDTH, lines, Ui::NOTE_LINES, 1); k += Ui::wrap(kSmall, one.body, Ui::NOTE_WIDTH, lines + k, Ui::NOTE_LINES - k, 0); ui.noteText(one, lines, k, 0); break; }
      case 272: ui.tickMs = 4000; ui.media("A Very Long Song Title That Keeps Going On And On Forever", "An Orchestra With Quite A Long Name And Its Choir", true, 40, 300, true); break;
      case 273: ui.tickMs = 4000; ui.scrub("A Very Long Song Title That Keeps Going On And On Forever", "Some Artist", 40, 300, true, &square); break;
      case 274: ui.tickMs = 4000; ui.scrub("A Very Long Song Title That Keeps Going On And On Forever", "Some Artist With A Long Name", 40, 300, true, nullptr); break;
      case 320: { static Claude k; k.history.open("0123abcd"); char l[] = "KH 0123abcd\t0\tuCan you check why the nightly tests fail?\x1d""aThe importer test fails since Tuesday: it expects a file that the clean-up now removes.\x1e\x1eI can keep that file, or make it in the test itself.\x1duMake it in the test", v[] = "KV 0123abcd\t1"; k.line(l), k.line(v); ui.history("nightly tests of the importer", 1, "", true, k.history.lines, k.history.lineCount, Ui::scrollRange(k.history.lineCount, Ui::READ_LINES)); break; }
      case 330: ui.settings(Ui::SETTING_SPEAKER, "Home", "Automatic", true, false, true, true, "desktop", LINK_USB, LINK_USB, "Off", "72%", 72, false, "desktop", true, "5 minutes", "Living room"); break;
      case 331: { MenuRow r[4] = {{"Speaker", "On", MI_MUSIC, MK_SWITCH_ON}, {"Living room", "Connected", MI_MUSIC, MK_FORGET}, {"Volume", "40%", MI_NONE, MK_PLAIN}, {"Find another", "", MI_PLUS, MK_PLAIN}}; r[1].nameFirst = true; ui.menu(1, "Speaker", r, 4); break; }
      case 332: { MenuRow r[3] = {{"Speaker", "On", MI_MUSIC, MK_SWITCH_ON}, {"Searching", "", MI_PLUS, MK_DIM}, {"Living room", "Tap to connect", MI_MUSIC, MK_PLAIN}}; r[2].nameFirst = true; ui.menu(1, "Speaker", r, 3); break; }
      case 333: ui.onSpeaker = true; ui.volume(40, false, "", "", true); break;
      case 321: { MenuRow r[3] = {{"Usage", "34% · 78%", MI_NONE, MK_PLAIN}, {"weather-app", "Working · 38%", MI_NONE, MK_PLAIN}, {"desk-knob", "Idle · 61%", MI_NONE, MK_PLAIN}}; ui.menu(0, "Sessions", r, 3, 0, false, false); break; }
      case 275: ui.tickMs = 4000; ui.session("nightly tests of the importer and more", 1, 38, 412, "Opus 5.6", 1); break;
      case 270: { ui.tickMs = 4000; const MenuRow rows[3] = {{"nightly tests of the importer", "Waiting for you", MI_NONE, MK_PLAIN}, {"another session with a very long name", "Working", MI_PC, MK_PLAIN}, {"notes", "Idle", MI_NONE, MK_PLAIN}}; ui.menu(0, "Sessions", rows, 3); break; }
      case 250: ui.claudeTalk(false, 0, 0, "", false, 0, "4 sessions · 1 waiting"); break;
      case 251: {
        const MenuRow rows[4] = {{"Usage", "42% · 61%", MI_NONE, MK_PLAIN}, {"desk-knob", "Waiting for you", MI_NONE, MK_PLAIN}, {"weather-app", "Working · 38%", MI_NONE, MK_PLAIN}, {"notes", "Idle · 12%", MI_NONE, MK_PLAIN}};
        ui.menu(1, "Sessions", rows, 4);
        break;
      }
      case 252: ui.session("weather-app", 1, 38, 412, "Opus 5.6", 0); break;
      case 254: ui.session("nightly tests of the importer", 2, 86, 1290, "Sonnet 5.6", 2); break;
      case 253: {
        Ui::Limit two[2];
        two[0].percent = 42, two[0].heading = 76, strcpy(two[0].reset, "resets in 2h 15m"), strcpy(two[0].pace, "On pace for 76%");
        two[1].percent = 61, two[1].heading = 100, two[1].over = true, strcpy(two[1].reset, "resets in 3d 20h"), strcpy(two[1].pace, "Used up in 2d 0h");
        ui.limits(two, 1);
        break;
      }
      case 248: ui.claudeTalk(false, 0, 0, "One moment", true, 300); break;
      case 247: {
        const int order[9] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
        Ui::RadialDrag d;
        for (int i = 0; i < 9; i++) Ui::radialPlace(i, 9, d.x[i], d.y[i]);
        d.page = 3, d.over = 5, d.grown = 1, d.x[5] = d.x[3] - 10, d.y[5] = d.y[3] - 25, d.x[3] = 92, d.y[3] = 226;
        ui.radial(0, order, 9, &d);
        break;
      }
      case 244: case 245: case 246: {
        const int kind = shots[n].kind;
        const MenuRow rows[5] = {{"Automatic", "In list order", MI_NONE, MK_SWITCH_ON}, {"1 · desktop", "Connected", MI_PC, MK_SWITCH_OFF, true}, {"2 · laptop", "Available", MI_PC, MK_SWITCH_OFF, true, kind == 246, kind == 246 ? -0.4f : 0, kind == 246 ? 1.0f : 0}, {"3 · media", "Not found", MI_PC, MK_SWITCH_OFF, true}, {"studio", "Pair by USB", MI_PC, MK_DIM}};
        ui.menu(kind == 244 ? 1 : 2, "Computer", rows, 5, kind == 245 ? 1 : 0);
        break;
      }
      case 920: case 921: case 922: case 923: {
        Clock k = c;
        const int kind = shots[n].kind - 920;
        k.icon = kind == 0 ? ICON_SUN : kind == 1 ? ICON_MOON : kind == 2 ? ICON_RAIN : ICON_SNOW, strcpy(k.sky, kind == 0 ? "Sunny" : kind == 1 ? "Clear" : kind == 2 ? "Rain showers" : "Snow");
        strcpy(k.temp, "72\u00b0");
        if (kind == 3) strlcpy(k.city, "Rancho Santa Margarita Heights", sizeof k.city);
        ui.forecast(k, d, h, 1766600640, false, 0);
        if (kind == 2) ui.topLine(3, "", false, 0, true);
        break;
      }
      case 942: ui.keyboard("Typing on the PC", nullptr, false, -1, 0, -1, "Enter"); break;
      case 941: ui.pairCode("Pixel 9", "482 915"); break;
      case 940: { Ui::CameraView view; ui.camera(view); break; }
      case 950: ui.calendar(1797984000, 0); break;
      case 951: ui.calendar(1797984000, -4); break;
      case 952: ui.calendar(1797984000, 0.3f); break;
      case 953: ui.calendar(1797984000, -10); break;
      case 970: ui.forecast(c, d, h, 1798000000, false, 2); break;
      case 971: ui.forecast(c, d, h, 1798000000, false, 1.5f); break;
      case 972: ui.forecast(c, d, h, 1798000000 + 14 * 86400, false, 2, -8 * 3600); break;
      case 973: ui.forecast(c, d, h, 1798000000 + 14 * 86400, false, 2, 10 * 3600, true); break;
      case 974: ui.forecast(c, d, h, 1767441600, false, 2); break;
      case 975: ui.forecast(c, d, h, 0, false, 2); break;
      case 240: ui.forecast(c, d, h, 1766600640, false, 1); break;
      case 241: ui.forecast(c, d, h, 1766600640, true, 0.4f); break;
      case 242: ui.forecast(c, d, h, 1766600640 + 5 * 3600, false, 0); break;
      case 8: ui.timer(25 * 60, 40 * 60, true, true); break;
      case 9: ui.media("Déjà Vu (Extended Club Mix) 2026", "Some Artist", true, 83, 245, true); break;
      case 10: ui.media("", "", false, -1, 0, false); break;
      case 11: { ui.stats(s); ui.topLine(0, c.time, true); } break;
      case 12: ui.scroll(); break;
      case 13: ui.dice(v, still, full, lit, 5); break;
      case 14: ui.dice(v, spin, land, litSpin, 3); break;
      case 15: ui.notePopup(notes[0]); break;
      case 16: ui.ringing("Take the pizza out of the oven"); break;
      case 17: ui.volume(45, false, "Déjà Vu (Extended Club Mix) 2026", "Some Artist"); break;
    }
    if (record) {
      Area areas[AREAS_MAX];
      const int changed = changedAreas(recorder.tiles, held, areas, 1 + n % TILES);
      Ui screen(f.data());
      // In any order, each in a small piece of memory as the knob does, with what lies round it watched.
      constexpr int MOST = TILES * TILE * TILE, GUARD = SCREEN * SCREEN;
      static std::vector<uint16_t> piece(GUARD + MOST + GUARD);
      for (int i = changed - 1; i >= 0; i--) {
        const Area &a = areas[i];
        std::fill(piece.begin(), piece.end(), 0x5A5A);
        screen.piece(piece.data() + GUARD, a), screen.play(recorder, a);
        for (int k = 0; k < a.h; k++) memcpy(f.data() + (a.y + k) * SCREEN + a.x, piece.data() + GUARD + k * a.w, a.w * 2);
        for (size_t k = 0; k < piece.size(); k++)
          if ((k < GUARD || k >= GUARD + (size_t)a.w * a.h) && piece[k] != 0x5A5A) return fprintf(stderr, "%s: writes outside its piece\n", shots[n].name), 1;
        drawn += a.w * a.h;
      }
      held = recorder.tiles;
      if (recorder.count > mostOps) mostOps = recorder.count;
      if (recorder.full) return fprintf(stderr, "%s: too much for the record\n", shots[n].name), 1;
    }
    for (int y = 0; y < SCREEN; y++) for (int x = 0; x < SCREEN; x++) {
      uint16_t p = f[y * SCREEN + x]; uint8_t *o = &out[(y * SCREEN * N + n * SCREEN + x) * 3];
      o[0] = (p >> 11) << 3; o[1] = ((p >> 5) & 63) << 2; o[2] = (p & 31) << 3;
    }
  }
  if (record) fprintf(stderr, "recorded: at most %ld shapes, %ld%% of the pixels drawn\n", mostOps, drawn * 100 / (N * (long)SCREEN * SCREEN));
  printf("P6 %d %d 255\n", SCREEN * N, SCREEN); fwrite(out.data(), 1, out.size(), stdout);
}
