// Writes every screen side by side as a PPM on stdout. With an argument: the clock and timer
// in place of the app list and now playing (see make_docs.py).
#include <vector>
#include "../src/ui.h"
int main(int argc, char **) {
  const bool plain = argc > 1;
  constexpr int N = 14;
  std::vector<uint16_t> f(SCREEN * SCREEN);
  std::vector<uint8_t> out(SCREEN * N * SCREEN * 3);
  Ui ui(f.data());
  Clock c;
  strcpy(c.time, "10:48"); strcpy(c.ampm, "PM"); strcpy(c.date, "WED, DEC"); strcpy(c.day, "23");
  strcpy(c.temp, "-12°"); strcpy(c.sky, "Partly cloudy"); strcpy(c.range, "H 101°  L -12°"); c.icon = ICON_PARTLY_DAY; strcpy(c.city, "San Francisco");
  Stats s; s.cpu = 100; s.cpuTemp = 101; s.ram = 62; s.ramTenthsGb = 194; s.gpu = 7; s.gpuTemp = 42;
  Day d[2][3];
  const int icons[2][3] = {{ICON_SUN, ICON_RAIN, ICON_CLOUD}, {ICON_SNOW, ICON_STORM, ICON_FOG}};
  for (int k = 0; k < 2; k++) for (int i = 0; i < 3; i++) {
    strcpy(d[k][i].name, "Wed"); strcpy(d[k][i].high, "101°"); strcpy(d[k][i].low, "-12°"); strcpy(d[k][i].chance, "100%"); d[k][i].icon = icons[k][i];
  }
  Usage u; u.fiveHour = 2; u.sevenDay = 78; strcpy(u.fiveReset, "resets in 3h 34m"); strcpy(u.sevenReset, "resets in 6d 23h"); strcpy(u.note, "as of 10:05 PM");
  Note notes[3];
  for (Note &x : notes) { strcpy(x.app, "Discord"); strcpy(x.title, "New message from someone long"); strcpy(x.body, "Are you around later tonight for a couple of games?"); }
  for (int n = 0; n < N; n++) {
    int page = 0;
    switch (n) {
      case 0: ui.clock(c, plain ? 272 : -1, 300, true, &u); break;
      case 1: ui.volume(45, false, "Déjà Vu (Extended Club Mix) 2026", "Some Artist"); break;
      case 2: ui.volume(100, true, "", ""); break;
      case 3: ui.stats(s); page = 1; break;
      case 4: ui.forecast(c, d[0]); break;
      case 5: ui.forecast(c, d[1]); break;
      case 7: ui.timer(25 * 60, 40 * 60, true, true); break;
      case 9: ui.notePopup(notes[0]); break;
      case 10: ui.scroll(); page = PAGE_SCROLL; break;
      case 11: ui.ringing("Take the pizza out of the oven"); break;
      case 12: ui.adjust("Brightness", 80, true, CREAM); break;
      case 13: ui.media("", "", false, -1, 0, false); break;
    }
    if (n == 0 && !plain) ui.radial(2);
    if (n == 2 || n == 9 || n == 10) {
      const int v[] = {3, 6, 8, 10, 12, 20}, none[DICE] = {};
      const float still[] = {1, 1, 1, 1, 1, 1}, spinning[] = {1, 1, 1, 0.3f, 1, 0.6f};
      const float full[] = {1, 1, 1, 1, 1, 1}, landing[] = {0.88f, 0.88f, 1, 1.16f, 1, 0.88f};
      const int dark[DICE] = {}, lit[DICE] = {0, 0, 0, n == 10 ? 90 : 0, 0, n == 9 ? 45 : 90};
      ui.dice(n == 2 ? none : v, n == 10 ? spinning : still, n == 10 ? landing : full, n == 2 ? dark : lit, n == 2 ? -1 : 5);
      page = PAGE_DICE;
    }
    if (n == 7 && !plain) { ui.media("Déjà Vu (Extended Club Mix) 2026", "Some Artist", true, 83, 245, true); page = PAGE_MEDIA; }
    if (n == 8) { ui.media("Short title", "Some Artist", false, 4000, 7300, true); page = PAGE_MEDIA; }
    if (n == 1) ui.quickPanel(notes, 3, true, false);
    if (n == 6) ui.radial(1);
    if (n > 1 && n != 6 && n != 9 && n != 11 && n != 12 && n != 13) { ui.topLine(n == 8 ? 12 : n == 0 ? 3 : 0, n > 2 && n < 9 ? "10:48" : ""); }
    for (int y = 0; y < SCREEN; y++) for (int x = 0; x < SCREEN; x++) {
      uint16_t p = f[y * SCREEN + x];
      uint8_t *o = &out[(y * SCREEN * N + n * SCREEN + x) * 3];
      o[0] = (p >> 11) << 3; o[1] = ((p >> 5) & 63) << 2; o[2] = (p & 31) << 3;
    }
  }
  printf("P6 %d %d 255\n", SCREEN * N, SCREEN);
  fwrite(out.data(), 1, out.size(), stdout);
}
