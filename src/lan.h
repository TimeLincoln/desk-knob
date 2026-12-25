// The wireless way to a computer on the same network (host/knob_lan.py, where the messages are described): finds the computers that run the
// app, and connects to the chosen one that the knob was paired with over USB. The same lines as over USB, encrypted with the key from then.
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <WiFiUdp.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>
#include <freertos/stream_buffer.h>

class Lan {
 public:
  static constexpr int PAIRED = 6, ROWS = 12;
  static constexpr int PORT = 47812;
  struct Pc { char id[17] = "", name[32] = ""; bool paired = false, seen = false, chosen = false, connected = false; };

  void begin(Preferences &store) {
    prefs = &store;
    lock = xSemaphoreCreateMutex();
    if (store.getBytesLength("pcs") == sizeof known) store.getBytes("pcs", known, sizeof known);
    store.getString("pc", choice, sizeof choice);
  }

  // From USB only: LK <id> <port> <key in hex>\t<name>. The computer is paired from then on.
  void learn(const char *line) {
    Known k;
    char name[32] = "";
    if (sscanf(line, "LK %16[0-9a-f] %d %64[0-9a-f]\t%31[^\r\n]", k.id, &k.port, k.key, name) < 3 || strlen(k.id) != 16 || strlen(k.key) != 64) return;
    strlcpy(k.name, name[0] ? name : "Computer", sizeof k.name);
    xSemaphoreTake(lock, portMAX_DELAY);
    int at = 0;
    while (at < PAIRED - 1 && known[at].id[0] && strcmp(known[at].id, k.id)) at++;  // when they are all taken the last one makes room
    const bool news = memcmp(&known[at], &k, sizeof k);
    if (news) memcpy(&known[at], &k, sizeof k);
    xSemaphoreGive(lock);
    if (news) prefs->putBytes("pcs", known, sizeof known);
  }

  // Which computer to use: its id, or "" for any that is paired.
  const char *chosen() const { return choice; }
  void choose(const char *id) {
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(choice, id, sizeof choice);
    xSemaphoreGive(lock);
    prefs->putString("pc", choice);
    again = true;
  }
  // The order is the priority for "any". by: -1 up, 1 down. keepOrder() saves it when the moving is over.
  bool move(const char *id, int by) {
    bool done = false;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < PAIRED && !done; i++) {
      const int to = i + by;
      if (strcmp(known[i].id, id) || to < 0 || to >= PAIRED || !known[to].id[0]) continue;
      const Known k = known[i];
      known[i] = known[to], known[to] = k;
      done = true;
    }
    xSemaphoreGive(lock);
    return done;
  }
  void keepOrder() {
    prefs->putBytes("pcs", known, sizeof known);
    lookNow = true;
  }
  void forget(const char *id) {
    xSemaphoreTake(lock, portMAX_DELAY);
    for (int i = 0; i < PAIRED; i++)
      if (!strcmp(known[i].id, id)) {
        for (int j = i; j + 1 < PAIRED; j++) memcpy(&known[j], &known[j + 1], sizeof known[j]);
        known[PAIRED - 1] = Known();
        break;
      }
    xSemaphoreGive(lock);
    prefs->putBytes("pcs", known, sizeof known);
    if (!strcmp(choice, id)) choose("");
    again = true;
  }

  // on: use it (there is Wi-Fi and no cable). looking: the list is on the screen.
  void want(bool on, bool looking) {
    wanted = on, searching = looking;
    if (started || (!looking && !(on && known[0].id[0]))) return;
    started = true;
    out = xStreamBufferCreateWithCaps(16 * 1024, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    in = xStreamBufferCreateWithCaps(32 * 1024, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (out && in) xTaskCreatePinnedToCoreWithCaps([](void *self) { ((Lan *)self)->run(); }, "lan", 12288, this, 2, nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }

  bool linked() const { return up; }
  const char *peer() const { return up ? peerName : ""; }
  bool send(const char *line) {  // whole or not at all
    const size_t n = strlen(line);
    if (!up || xStreamBufferSpacesAvailable(out) < n + 1) return false;
    xStreamBufferSend(out, line, n, 0);
    return xStreamBufferSend(out, "\n", 1, 0) == 1;
  }
  int lastFailure() const { return failure; }
  size_t room() const { return up ? xStreamBufferSpacesAvailable(out) : 0; }
  size_t read(char *to, size_t size) { return started && in ? xStreamBufferReceive(in, to, size, 0) : 0; }

  // For the list: the paired ones first, then others that run the app.
  int list(Pc *rows) {
    int n = 0;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (const Known &k : known) {
      if (!k.id[0]) break;
      Pc &r = rows[n++] = Pc();
      strlcpy(r.id, k.id, sizeof r.id), strlcpy(r.name, k.name, sizeof r.name);
      r.paired = true, r.seen = seenAs(k.id), r.chosen = !strcmp(k.id, choice), r.connected = up && !strcmp(k.id, peerId);
    }
    for (const Seen &s : around) {
      if (n >= ROWS || !fresh(s) || paired(s.id)) continue;
      Pc &r = rows[n++] = Pc();
      strlcpy(r.id, s.id, sizeof r.id), strlcpy(r.name, s.name, sizeof r.name);
      r.seen = true;
    }
    xSemaphoreGive(lock);
    return n;
  }

 private:
  struct Known { char id[17] = "", key[65] = "", name[32] = ""; int port = 0; } known[PAIRED];
  struct Seen { char id[17] = "", name[32] = ""; IPAddress ip; int port = 0; uint32_t at = 0; } around[8];
  Preferences *prefs = nullptr;
  SemaphoreHandle_t lock = nullptr;
  char choice[17] = "", peerId[17] = "", peerName[32] = "";
  volatile bool wanted = false, searching = false, up = false, again = false, lookNow = false;
  bool started = false;
  volatile int failure = 0;
  StreamBufferHandle_t out = nullptr, in = nullptr;
  WiFiUDP udp;
  char failed[17] = "";  // the last one that answered but could not be connected to: others go first for a minute
  uint32_t failedAt = 0;
  bool failedLately(const char *id) const { return !strcmp(failed, id) && millis() - failedAt < 60000; }

  static bool fresh(const Seen &s) { return s.id[0] && millis() - s.at < 20000; }
  const Seen *seenAs(const char *id) const {
    for (const Seen &s : around)
      if (fresh(s) && !strcmp(s.id, id)) return &s;
    return nullptr;
  }
  const Known *paired(const char *id) const {
    for (const Known &k : known)
      if (k.id[0] && !strcmp(k.id, id)) return &k;
    return nullptr;
  }

  void ask() {
    udp.beginPacket(WiFi.broadcastIP(), PORT);
    udp.print("DESKKNOB?");
    udp.endPacket();
  }
  void hear() {
    char text[100];
    while (udp.parsePacket() > 0) {
      const int n = udp.read(text, sizeof text - 1);
      if (n <= 0) continue;
      text[n] = 0;
      Seen s;
      if (sscanf(text, "DESKKNOB %16[0-9a-f] %d\t%31[^\r\n]", s.id, &s.port, s.name) != 3 || strlen(s.id) != 16 || s.port < 1 || s.port > 65535) continue;
      s.ip = udp.remoteIP(), s.at = millis();
      xSemaphoreTake(lock, portMAX_DELAY);
      int at = 0;
      for (int i = 0; i < 8; i++) {  // its own place, or the oldest
        if (!strcmp(around[i].id, s.id)) { at = i; break; }
        if (!around[i].id[0] || (around[at].id[0] && around[i].at < around[at].at)) at = i;
      }
      around[at] = s;
      xSemaphoreGive(lock);
    }
  }

  void run() {
    bool open = false;
    uint32_t askedAt = 0, triedAt = 0, wait = 2000, openAt = 0;
    for (;;) {
      vTaskDelay(pdMS_TO_TICKS(100));
      if (WiFi.status() != WL_CONNECTED || !(wanted || searching)) {
        if (open) udp.stop(), open = false;
        wait = 2000;
        continue;
      }
      if (!open) open = udp.begin(PORT), askedAt = 0, openAt = millis();
      const uint32_t every = searching ? 2000 : wait;
      if (!askedAt || millis() - askedAt > every) {
        ask();
        askedAt = millis() | 1;
        if (!searching) wait = min(wait * 3 / 2, (uint32_t)15000);  // seldom after a while: it takes power
      }
      hear();
      if (again) again = false, wait = 2000, triedAt = 0;
      if (!wanted || (triedAt && millis() - triedAt < 5000) || (!choice[0] && millis() - openAt < 800)) continue;  // all get a moment to answer
      Known k;
      Seen s;
      bool found = false;
      xSemaphoreTake(lock, portMAX_DELAY);
      for (int pass = 0; pass < 2 && !found; pass++)
        for (const Known &one : known) {
          if (!one.id[0] || (choice[0] && strcmp(choice, one.id)) || (!pass && failedLately(one.id))) continue;
          if (const Seen *there = seenAs(one.id)) {
            k = one, s = *there, found = true;
            break;
          }
        }
      xSemaphoreGive(lock);
      if (!found) continue;
      if (talk(k, s)) failed[0] = 0;
      else strlcpy(failed, millis() - s.at < 4500 ? k.id : "", sizeof failed), failedAt = millis();  // not one that has just left
      triedAt = millis() | 1, wait = 2000, askedAt = 0;
    }
  }

  // While one is used: is there another before it in the list that answered since then?
  bool betterThan(const char *id, uint32_t since) {
    bool better = false;
    xSemaphoreTake(lock, portMAX_DELAY);
    for (const Known &one : known) {
      if (!one.id[0] || !strcmp(one.id, id)) break;
      const Seen *there = seenAs(one.id);
      if (there && (int32_t)(there->at - since) > 0 && !failedLately(one.id)) better = true;
    }
    xSemaphoreGive(lock);
    return better;
  }

  bool talk(const Known &k, const Seen &s) {  // whether it came to anything
    NetworkClientSecure client;
    client.setHandshakeTimeout(10);
    static const int ciphers[] = {0xCCAC, 0xC037, 0};  // ECDHE-PSK with ChaCha20-Poly1305 (not in the library as it is shipped), or AES-128: only who has the key can answer
    client.setCiphers(ciphers);
    client.setPlainStart();  // with a shared key connect() leaves out the handshake: startTLS() does it
    if (!client.connect(s.ip, s.port, (const char *)k.id, (const char *)k.key) || !client.startTLS()) {
      failure = client.lastError(nullptr, 0);
      return false;
    }
    failure = 0;
    client.setNoDelay(true);
    strlcpy(peerId, k.id, sizeof peerId), strlcpy(peerName, k.name, sizeof peerName);
    xStreamBufferReset(out);
    static EXT_RAM_BSS_ATTR uint8_t buf[2048];
    const uint32_t since = millis();
    uint32_t heardAt = since, saidAt = 0, askedAt = since;
    bool worked = false;
    while (wanted && !again && WiFi.status() == WL_CONNECTED && client.connected()) {
      bool idle = true;
      for (int n; client.available() > 0 && (n = client.read(buf, sizeof buf)) > 0;) {
        heardAt = millis(), idle = false;
        up = worked = true;  // the computer has taken it
        xStreamBufferSend(in, buf, n, pdMS_TO_TICKS(2000));
      }
      for (size_t n; (n = xStreamBufferReceive(out, buf, sizeof buf, 0)) > 0;) {
        idle = false, saidAt = millis();
        if (client.write(buf, n) != n) goto done;
      }
      if (millis() - saidAt > 15000) {  // the computer lets go of a knob that says nothing
        saidAt = millis();
        if (client.write((const uint8_t *)"\n", 1) != 1) break;
      }
      if (millis() - heardAt > 12000) break;
      const bool ranked = !choice[0] && strcmp(known[0].id, k.id);  // one before it may come back
      if (searching || ranked) {
        hear();
        if (lookNow || millis() - askedAt > (searching ? 3000 : 15000)) lookNow = false, ask(), askedAt = millis();
        if (ranked && !searching && betterThan(k.id, since)) break;
      }
      if (idle) vTaskDelay(pdMS_TO_TICKS(15));
    }
  done:
    up = false;
    client.stop();
    return worked;
  }
};
