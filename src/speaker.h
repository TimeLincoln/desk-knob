// The Bluetooth speaker. The board's second chip does the Bluetooth (speaker/src/main.cpp has its commands); this tells it what to do
// over the serial line between them, and hands it the sound. The speaker is connected only while there is something to play, and a
// little after, so that the second chip can sleep the rest of the time.
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <atomic>

class Speaker {
 public:
  static constexpr int PIN_TX = 38, PIN_RX = 48, BAUD = 2000000, FOUND = 8, PACKET = 1024;
  static constexpr uint32_t KEEP_MS = 60000;  // stays connected this long after the last sound
  enum Link { ASLEEP, IDLE, CONNECTING, CONNECTED };  // the second chip's
  struct Found { char address[18], name[32]; };

  Link link = ASLEEP;
  int volume = 40;          // of the speaker, 0 to 100, kept
  bool scanning = false;
  bool missing = false;     // the second chip does not answer, or has other firmware
  Found found[FOUND];
  int foundCount = 0;
  bool aloud = true;       // the assistant's answers are read on it
  bool echo = false;        // for tests: what the second chip says goes to the computer
  int version = 0;
  int wifiChannel = 0;      // that this chip uses: Bluetooth keeps out of it
  char report[80] = "";     // how the last sound went

  void begin(Preferences &p) {
    prefs = &p;
    on = p.getBool("spkOn", true);
    aloud = p.getBool("spkRead", true);
    volume = constrain(p.getInt("spkVol", 40), 0, 100);
    strlcpy(address, p.getString("spkAddr", "").c_str(), sizeof address);
    strlcpy(label, p.getString("spkName", "").c_str(), sizeof label);
    lock = xSemaphoreCreateMutex(), hearing = xSemaphoreCreateMutex();
    Serial1.setRxBufferSize(1024);
    Serial1.begin(BAUD, SERIAL_8N1, PIN_RX, PIN_TX);
  }

  bool enabled() const { return on; }
  bool known() const { return address[0]; }
  const char *name() const { return label; }
  const char *addressNow() const { return address; }
  bool ready() const { return on && known() && !missing; }  // sounds should go to it
  bool failed() const { return failedAt && link != CONNECTED && link != CONNECTING; }
  bool playing() const { return alarmWanted || chimeWanted || soundOpen; }

  void setEnabled(bool value) {
    prefs->putBool("spkOn", on = value);
    if (!value) forgetWishes();
  }
  void choose(const Found &f) {
    if (strcmp(address, f.address)) dropWanted = true;  // the one before goes
    strlcpy(address, f.address, sizeof address), strlcpy(label, f.name, sizeof label);
    prefs->putString("spkAddr", address), prefs->putString("spkName", label);
    if (!on) prefs->putBool("spkOn", on = true);
    failedAt = tryAt = 0;
    chime();
  }
  void forget() {
    snprintf(forgetting, sizeof forgetting, "%s", address);
    address[0] = label[0] = 0;
    prefs->remove("spkAddr"), prefs->remove("spkName");
    forgetWishes();
  }
  void setVolume(int v) {
    volume = constrain(v, 0, 100);
    volumeAt = millis() | 1, volumeKept = false;
  }
  void scan() { scanWanted = true, foundCount = 0, missing = false; }

  void prepare() {  // something will want it soon
    if (!ready()) return;
    wantedAt = millis() | 1;
  }
  void chime() { chimeWanted = known(), missing = failedAt = tryAt = 0, wantedAt = millis() | 1; }
  void alarm(bool rings) {
    alarmWanted = rings && ready();
    if (alarmWanted) tryAt = 0, prepare();
  }

  // A sound, from another task: open waits for the speaker and says whether it is there, write waits for room, close for the end.
  bool open(int rate, int channels, const volatile bool &stop, bool far = false) {
    if (!ready()) return false;
    soundOpen = true;
    failedAt = tryAt = 0;
    const uint32_t began = millis();
    while (link != CONNECTED && !stop && ready() && millis() - began < 20000) prepare(), delay(20);
    if (link != CONNECTED || stop) return soundOpen = false;
    taken = sent = 0, finished = false;
    window = min(48 * 1024, far ? 48 * 1024 : max(rate * channels * 2 * 2 / 5, 4 * PACKET));  // under half a second on the way, so that a pause is soon heard; far: as much as it holds, against the radio's holes
    say("sound %d %d", rate, channels);
    return true;
  }
  bool write(const uint8_t *data, size_t length, const volatile bool &stop) {
    while (length) {
      const size_t n = min<size_t>(length, PACKET);
      const uint32_t since = millis();
      while (sent + n - taken > window) {
        if (stop || link != CONNECTED || millis() - since > 4000) return false;
        listen();
        delay(2);
      }
      packet(data, n);
      sent += n, data += n, length -= n;
      wantedAt = millis() | 1;
    }
    return true;
  }
  void close(bool cut) {
    if (cut) say("stop");
    else {
      say("end");
      for (const uint32_t since = millis(); !finished && link == CONNECTED && millis() - since < 3000;) delay(10);
    }
    soundOpen = false;
    wantedAt = millis() | 1;
  }
  void setAloud(bool value) { prefs->putBool("spkRead", aloud = value); }
  uint32_t heard() const { return taken; }  // bytes of it played so far

  // Often, from the loop. True when what the page shows has changed.
  bool tick() {
    listen();
    changed = news.exchange(false);
    return work();
  }

 private:
  // What the second chip says: read by the loop, and by a task that waits for room, as the loop is sometimes busy with the screen.
  void listen() {
    if (xSemaphoreTake(hearing, 0) != pdTRUE) return;
    while (Serial1.available()) {
      const char c = Serial1.read();
      if (c == '\n' || c == '\r') {
        line[lineLength] = 0;
        if (lineLength) heardLine(line);
        lineLength = 0;
      } else if (c >= ' ' || c < 0) {
        if (lineLength < (int)sizeof line - 1) line[lineLength++] = c;
      }
    }
    xSemaphoreGive(hearing);
  }
  bool work() {
    if (updating) return changed;
    const uint32_t now = millis();
    if (volumeAt && ago(now, volumeAt) > 2000 && !volumeKept) prefs->putInt("spkVol", volume), volumeKept = true;
    const bool wanted = on && known() && wantedAt && (alarmWanted || soundOpen || ago(now, wantedAt) < KEEP_MS);
    if (!scanWanted && !wanted && !forgetting[0] && !dropWanted && link != CONNECTED && !raw[0]) return changed;
    if (!awake) return wake(now), changed;
    if (raw[0]) say("%s", raw), raw[0] = 0;
    if (dropWanted || forgetting[0]) {
      if (link == CONNECTED || link == CONNECTING) {
        if (ago(now, droppedAt) > 3000) droppedAt = now, say("disconnect");
        return changed;
      }
      dropWanted = false;
      if (forgetting[0]) say("forget %s", forgetting), forgetting[0] = 0;
    }
    if (scanWanted && link != CONNECTING) scanWanted = false, scanning = changed = true, scanAt = now, say("scan");
    if (scanning && ago(now, scanAt) > 20000) scanning = false, changed = true;
    if (version >= 4 && wifiChannel != channelSaid && link == CONNECTED) channelSaid = wifiChannel, say("avoid %d", wifiChannel);
    if (link == CONNECTED) {
      if (!wanted) {
        if (ago(now, droppedAt) > 3000) droppedAt = now, say("disconnect");
        return changed;
      }
      if (volumeAt && remoteUp && ago(now, volumeSentAt) > 120 && volumeSent != volume) volumeSent = volume, volumeSentAt = now, say("volume %d", volume);
      if (alarmWanted != alarmSent) say((alarmSent = alarmWanted) ? "alarm" : "stop"), chimeWanted = false;
      else if (chimeWanted && !soundOpen) chimeWanted = false, say("chime");
    } else if (link == CONNECTING) {
      if (ago(now, tryAt) > 20000) link = IDLE, failedAt = now, changed = true;
    } else if (wanted && !scanning && (!tryAt || (ago(now, tryAt) > 6000 && (alarmWanted || soundOpen)))) {  // a failed one again only for something that lasts
      tryAt = now | 1, link = CONNECTING, changed = true;
      say("connect %s", address);
    } else if (failedAt && chimeWanted) chimeWanted = false;
    return changed;
  }


 public:
  void sleep() {  // the knob goes to sleep: so may the other
    forgetWishes();
    if (awake && link >= CONNECTING) say("disconnect"), Serial1.flush();
    scanning = scanWanted = false;
  }

  void command(const char *text) { strlcpy(raw, text, sizeof raw), missing = false; }  // for tests
  // New firmware for the second chip, from a file on the card. It is deaf while it writes, so one packet at a time.
  template <class F> const char *update(F &file, void (*progress)(int)) {
    const size_t size = file.size();
    if (!size) return "no file";
    updating = true, updateAnswer = 0, taken = 0;
    for (const uint32_t since = millis(); !awake && millis() - since < 3000;) wake(millis()), tick(), delay(5);
    say("update %u", (unsigned)size);
    static uint8_t block[PACKET];
    auto wait = [&](auto done, uint32_t most) {
      for (const uint32_t since = millis(); !done() && updateAnswer >= 0 && millis() - since < most;) tick(), delay(1);
      return done() && updateAnswer >= 0;
    };
    const char *problem = nullptr;
    if (!wait([&] { return updateAnswer == 1; }, 15000)) problem = "it did not start";
    for (size_t at = 0; !problem && at < size;) {
      const size_t n = file.read(block, min<size_t>(size - at, PACKET));
      if (!n) problem = "the card could not be read";
      else {
        packet(block, n), at += n;
        if (!wait([&] { return taken >= at; }, 5000)) problem = "it stopped answering";
        if (at % (PACKET * 100) == 0) progress(at * 100 / size);
      }
    }
    if (!problem && !wait([&] { return updateAnswer == 2; }, 8000)) problem = "it did not accept it";
    updating = awake = false, link = ASLEEP;
    return problem;
  }

 private:
  static uint32_t ago(uint32_t now, uint32_t then) { return max((int32_t)(now - then), (int32_t)0); }  // "then" may be a moment after "now": it is set by other tasks, and never 0
  Preferences *prefs = nullptr;
  SemaphoreHandle_t lock = nullptr, hearing = nullptr;
  std::atomic<bool> news{false};  // something heard changed what is shown
  bool on = true, awake = false, changed = false, remoteUp = false, alarmSent = false, volumeKept = true, updating = false;
  std::atomic<bool> soundOpen{false};
  bool scanWanted = false, dropWanted = false, alarmWanted = false, chimeWanted = false;
  volatile bool finished = false;
  volatile uint32_t taken = 0, wantedAt = 0, tryAt = 0, failedAt = 0;
  uint32_t sent = 0, window = 0, volumeAt = 1, volumeSentAt = 0, scanAt = 0, droppedAt = 0, helloAt = 0, helloFrom = 0;
  int channelSaid = 0, volumeSent = -1, lineLength = 0, updateAnswer = 0;
  char address[18] = "", label[32] = "", forgetting[18] = "", line[120], raw[80] = "";

  void forgetWishes() { alarmWanted = chimeWanted = false, wantedAt = 0; }
  void say(const char *format, ...) {
    char text[100];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text - 1, format, args);
    va_end(args);
    if (echo) Serial.printf("SPK< %s\n", text);
    strcat(text, "\n");
    xSemaphoreTake(lock, portMAX_DELAY);
    Serial1.write((const uint8_t *)text, strlen(text));
    xSemaphoreGive(lock);
  }
  void packet(const uint8_t *data, size_t n) {
    uint8_t head[4] = {1, (uint8_t)n, (uint8_t)(n >> 8), 0};
    for (size_t i = 0; i < n; i++) head[3] += data[i];
    xSemaphoreTake(lock, portMAX_DELAY);
    Serial1.write(head, 4);
    Serial1.write(data, n);
    xSemaphoreGive(lock);
  }
  void wake(uint32_t now) {  // asks until it answers
    if (!helloFrom || ago(now, helloFrom) > 15000) helloFrom = now | 1;
    if (ago(now, helloFrom) > 4000) {
      if (!missing) missing = changed = true, scanWanted = scanning = false, raw[0] = forgetting[0] = 0, dropWanted = false, link = ASLEEP, forgetWishes();
      return;
    }
    if (ago(now, helloAt) > 100) helloAt = now, say("hello");
  }
  void lost() {
    if (link == CONNECTING) failedAt = millis() | 1;
    link = IDLE, remoteUp = alarmSent = false, volumeSent = -1, finished = true, news = true;
  }
  void heardLine(char *s) {
    if (echo && strncmp(s, "TAKEN", 5)) Serial.printf("SPK> %s\n", s);
    auto starts = [&](const char *word) { return !strncmp(s, word, strlen(word)); };
    if (starts("TAKEN ")) taken = strtoul(s + 6, nullptr, 10);
    else if (starts("HELLO ")) {
      version = atoi(s + 6), awake = true, helloFrom = 0, missing = false;
      if (link == ASLEEP) link = IDLE;
      news = true;
    } else if (starts("READY")) {  // it (re)started
      channelSaid = 0;
      if (link >= CONNECTING) lost();
      awake = true, missing = false, link = IDLE;
    } else if (starts("SLEEP")) awake = false, link = ASLEEP, scanning = false, news = true;
    else if (starts("STATE connected")) link = CONNECTED, failedAt = 0, news = true;
    else if (starts("STATE connecting")) link = CONNECTING, news = true;
    else if (starts("STATE")) lost();
    else if (starts("ERROR busy")) dropWanted = true, droppedAt = 0, link = CONNECTED, tryAt = 0;  // it has another one: that goes first
    else if (starts("REMOTE ")) remoteUp = s[8] == 'n';
    else if (starts("PLAY done")) strlcpy(report, s + 9, sizeof report), finished = true;
    else if (starts("SCAN done")) scanning = false, news = true;
    else if (starts("UPDATE")) updateAnswer = starts("UPDATE start") ? 1 : starts("UPDATE ok") ? 2 : -1;
    else if (starts("SPEAKER ") && strlen(s) > 27) {
      char at[18];
      strlcpy(at, s + 8, sizeof at);
      const char *n = strchr(s + 26, ' ');
      if (!n) return;
      int i = 0;
      while (i < foundCount && strcmp(found[i].address, at)) i++;
      if (i == FOUND) return;
      if (i == foundCount) foundCount++;
      strlcpy(found[i].address, at, sizeof at);
      strlcpy(found[i].name, n + 1, sizeof found[i].name);
      if (found[i].name[0] == '(') strlcpy(found[i].name, "Unnamed speaker", sizeof found[i].name);
      news = true;
    }
  }
};
