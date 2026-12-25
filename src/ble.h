// Bluetooth Low Energy: the knob as a Bluetooth keyboard, mouse and volume control (the same things it is over USB), and a serial-like
// line to the companion app that carries the same lines as the USB serial port.
//
// A computer or phone has to start the connection. The knob only advertises: visibly while "pairing mode" is on (a couple of minutes),
// and not discoverable otherwise, when it takes only the devices it already remembers (bonds) and turns the rest away.
#pragma once
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <Preferences.h>

constexpr int BLE_BONDS_MAX = 5;
constexpr uint32_t BLE_PAIRING_MS = 120000;

class BleLink : public NimBLEServerCallbacks {
 public:
  // Reads the saved settings and, if it is on, starts.
  void begin(Preferences &p) {
    prefs = &p;
    on = p.getBool("btOn", false);
    phone = p.getBool("btPhone", false);
    for (int i = 0; i < BLE_BONDS_MAX; i++) {
      char key[8];
      snprintf(key, sizeof key, "btn%d", i);
      p.getString(key, labels[i], sizeof labels[i]);
    }
    if (on) start();
  }

  bool enabled() const { return on; }
  // Who the knob is for: a computer (keyboard, mouse and volume), or a phone (volume keys only: no pointer shows up, and the volume-up key
  // is a camera's shutter). The Bluetooth stack only reads this at start, so the knob restarts after a change.
  bool phoneMode() const { return phone; }
  void setPhoneMode(bool wanted) {
    if (wanted == phone) return;
    phone = wanted;
    prefs->putBool("btPhone", phone);
    prefs->putBool("btWipe", true);  // a device remembers what the knob offered: at the next start the pairings go, to be made again
  }
  void setEnabled(bool wanted) {
    if (wanted == on) return;
    on = wanted;
    prefs->putBool("btOn", on);
    if (on) start();
    else stop();
  }

  // For the knob's sleep: the whole of Bluetooth goes, whatever is set, and comes back as at the start.
  bool sleep() {
    if (!started) return true;
    stop();
    delay(120);  // for the goodbye to go out
    stream.end();
    if (!NimBLEDevice::deinit(true)) return false;
    delete hid;
    hid = nullptr, server = nullptr;
    qCount = 0;
    started = false;
    return true;
  }
  void wake() {
    if (on && !started) start();
  }

  bool connected() const { return up; }
  const char *peer() const { return peerName; }  // what to call the one connected: its label if it has one

  // Pairing mode: visible to everything for a couple of minutes (or until something pairs).
  void setPairing(bool wanted) {
    if (!on) return;
    pairingUntil = wanted ? (millis() + BLE_PAIRING_MS) | 1 : 0;
    advertise();
  }
  bool pairing() const { return pairingUntil != 0; }
  int pairingSecondsLeft() const { return pairingUntil ? max(0, (int)((pairingUntil - millis()) / 1000)) : 0; }

  // A pairing is asking to be confirmed: the same six digits are on the other device.
  bool confirmWanted(uint32_t &pin) const {
    pin = askPin;
    return asking;
  }
  void confirm(bool ok) {
    if (!asking) return;
    asking = false;
    NimBLEDevice::injectConfirmPasskey(server->getPeerInfoByHandle(askHandle), ok);
  }

  // The devices that are remembered.
  int bondCount() const { return on || started ? NimBLEDevice::getNumBonds() : 0; }
  void bondLabel(int i, char *out, size_t size) const {
    const NimBLEAddress a = NimBLEDevice::getBondedAddress(i);
    const std::string text = a.toString();
    for (int k = 0; k < BLE_BONDS_MAX; k++)
      if (labels[k][0] && !strncmp(labelAddr[k], text.c_str(), 17)) return (void)snprintf(out, size, "%s", labels[k]);
    snprintf(out, size, "Device %s", text.c_str() + 12);  // no name known: the last bytes of its address
  }
  bool bondIsConnected(int i) const { return up && NimBLEDevice::getBondedAddress(i) == peerAddress; }
  void bondAddress(int i, char *out, size_t size) const { strlcpy(out, NimBLEDevice::getBondedAddress(i).toString().c_str(), size); }
  void forget(int i) {
    const NimBLEAddress a = NimBLEDevice::getBondedAddress(i);
    const std::string text = a.toString();
    for (int k = 0; k < BLE_BONDS_MAX; k++)
      if (!strncmp(labelAddr[k], text.c_str(), 17)) labels[k][0] = 0, labelAddr[k][0] = 0, saveLabels();
    // A bond can only be deleted once its connection is gone, and the phone may well reconnect at once: so the bond is deleted as soon
    // as it can be, and until then that device is turned away.
    forgetAddr = a;
    forgetPending = true;
    forgetTriedAt = 0;
    forgetUntil = millis() + 15000;
    if (up && a == peerAddress) server->disconnect(peerHandle);
    tryForget();
    changed = true;
  }
  // The companion app says what it is called ("NAME Pixel 8"): remembered for the device that is connected.
  void nameConnected(const char *name) {
    if (!up) return;
    const std::string text = peerAddress.toString();
    int slot = -1;
    for (int k = 0; k < BLE_BONDS_MAX && slot < 0; k++)
      if (!strncmp(labelAddr[k], text.c_str(), 17)) slot = k;
    for (int k = 0; k < BLE_BONDS_MAX && slot < 0; k++)
      if (!labels[k][0]) slot = k;
    if (slot < 0) slot = 0;
    strlcpy(labels[slot], name, sizeof labels[slot]);
    strlcpy(labelAddr[slot], text.c_str(), sizeof labelAddr[slot]);
    strlcpy(peerName, name, sizeof peerName);
    saveLabels();
  }

  // Keyboard, mouse and volume to whatever is connected.
  void mouseMove(int dx, int dy, int wheel) {
    uint8_t r[4] = {buttons, (uint8_t)(int8_t)constrain(dx, -127, 127), (uint8_t)(int8_t)constrain(dy, -127, 127), (uint8_t)(int8_t)constrain(wheel, -127, 127)};
    send(2, r, sizeof r);
  }
  void mouseClick() {  // press and release as two reports, a little apart: sent back to back, the computer can miss the click
    uint8_t r[4] = {1, 0, 0, 0};
    send(2, r, sizeof r, true, 40);
    r[0] = 0;
    send(2, r, sizeof r, true);
  }
  void consumer(uint16_t usage) {
    uint8_t r[2] = {(uint8_t)(usage & 255), (uint8_t)(usage >> 8)};
    send(3, r, sizeof r, true, 40);
    r[0] = r[1] = 0;
    send(3, r, sizeof r, true);
  }
  // One character as a key press (US layout), or the keys the typing screen has: '\b' backspace, '\n' enter.
  void type(char c) {
    uint8_t usage = 0, shift = 0;
    if (c >= 'a' && c <= 'z') usage = 4 + (c - 'a');
    else if (c >= 'A' && c <= 'Z') usage = 4 + (c - 'A'), shift = 2;
    else if (c >= '1' && c <= '9') usage = 30 + (c - '1');
    else if (c == '0') usage = 39;
    else if (c == '\n') usage = 40;
    else if (c == '\b') usage = 42;
    else if (c == ' ') usage = 44;
    else {
      static const char *const plain = "-=[]\\#;'`,./", *const upper = "_+{}|~:\"~<>?";  // '#' and '~' are the non-US keys, left where they are
      static const uint8_t plainKeys[] = {45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56};
      static const char *const digits = "!@#$%^&*()";
      const char *at = strchr(plain, c);
      if (at && c != '#') usage = plainKeys[at - plain];
      else if ((at = strchr(upper, c)) && c != '~') usage = plainKeys[at - upper], shift = 2;
      else if ((at = strchr(digits, c))) usage = at - digits == 9 ? 39 : 30 + (at - digits), shift = 2;
      else if (c == '`') usage = 53;
      else if (c == '~') usage = 53, shift = 2;
      else if (c == '#') usage = 32, shift = 2;
    }
    if (!usage) return;
    uint8_t r[8] = {shift, 0, usage, 0, 0, 0, 0, 0};
    send(1, r, sizeof r, true, 25);
    memset(r, 0, sizeof r);
    send(1, r, sizeof r, true, 25);
  }

  // The knob's battery, as the other device shows it.
  void setBattery(int percent) {
    battery = percent;
    if (hid) hid->setBatteryLevel(percent, up);
  }

  // The line to the app, the same lines as the USB serial port. Null until something has connected to it.
  Stream *line() { return up && stream.ready() ? &stream : nullptr; }

  // Call from the main loop: closes pairing mode when its time is up.
  void tryForget() {
    if (!forgetPending) return;
    if (up && peerAddress == forgetAddr) {  // still hanging up
      if ((int32_t)(millis() - forgetUntil) > 0) forgetPending = false;
      return;
    }
    if (forgetTriedAt && millis() - forgetTriedAt < 200) return;
    forgetTriedAt = millis() | 1;
    NimBLEDevice::getAdvertising()->stop();  // the library refuses to delete a bond while the knob is advertising
    const bool gone = NimBLEDevice::deleteBond(forgetAddr) || !NimBLEDevice::isBonded(forgetAddr);
    if (gone) forgetPending = false;  // before it can be found again
    advertise();
    if (!gone) {
      if ((int32_t)(millis() - forgetUntil) > 0) forgetPending = false;
      return;
    }
    forgetPending = false;
    changed = true;
  }

  void tick() {
    flush();
    tryForget();
    if (pairingUntil && (int32_t)(millis() - pairingUntil) > 0) {
      pairingUntil = 0;
      advertise();
    }
  }

  // NimBLEServerCallbacks
  void onConnect(NimBLEServer *, NimBLEConnInfo &info) override {
    const bool known = NimBLEDevice::isBonded(info.getIdAddress());
    if (forgetPending && info.getIdAddress() == forgetAddr) {  // being forgotten: not let in again
      server->disconnect(info.getConnHandle());
      return;
    }
    if (!known && !pairingUntil) {  // not someone it remembers, and not looking for anyone new
      server->disconnect(info.getConnHandle());
      return;
    }
    up = true;
    peerAddress = info.getIdAddress();
    peerHandle = info.getConnHandle();
    peerName[0] = 0;
    const std::string text = peerAddress.toString();
    for (int k = 0; k < BLE_BONDS_MAX; k++)
      if (labels[k][0] && !strncmp(labelAddr[k], text.c_str(), 17)) strlcpy(peerName, labels[k], sizeof peerName);
    if (!peerName[0]) snprintf(peerName, sizeof peerName, "Device %s", text.c_str() + 12);
    changed = true;
  }
  void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int) override {
    up = false;
    asking = false;
    buttons = 0;
    changed = true;
    advertise();
  }
  void onConfirmPassKey(NimBLEConnInfo &info, uint32_t pin) override {
    askPin = pin;
    askHandle = info.getConnHandle();
    asking = true;
    changed = true;
  }
  void onAuthenticationComplete(NimBLEConnInfo &info) override {
    if (!info.isEncrypted()) {
      server->disconnect(info.getConnHandle());
      return;
    }
    if (info.isBonded()) pairingUntil = 0;  // paired: pairing mode is done
    changed = true;
  }

  bool takeChange() {
    const bool was = changed;
    changed = false;
    return was;
  }

 private:
  Preferences *prefs = nullptr;
  NimBLEAddress forgetAddr;
  bool forgetPending = false;
  uint32_t forgetUntil = 0;
  uint32_t forgetTriedAt = 0;
  bool phone = false, on = false, started = false, up = false, asking = false, changed = false;
  uint32_t pairingUntil = 0, askPin = 0;
  uint8_t buttons = 0, battery = 100;
  uint16_t peerHandle = 0;
  NimBLEServer *server = nullptr;
  NimBLEAddress peerAddress;
  uint16_t askHandle = 0;
  NimBLEHIDDevice *hid = nullptr;
  NimBLEStreamServer stream;
  char peerName[24] = "";
  char labels[BLE_BONDS_MAX][24] = {}, labelAddr[BLE_BONDS_MAX][18] = {};

  void saveLabels() {
    for (int i = 0; i < BLE_BONDS_MAX; i++) {
      char key[8];
      snprintf(key, sizeof key, "btn%d", i);
      prefs->putString(key, labels[i]);
      snprintf(key, sizeof key, "bta%d", i);
      prefs->putString(key, labelAddr[i]);
    }
  }

  // Reports wait in a short queue and go out one at a time, at least 12 ms apart (a Bluetooth connection carries a few per second
  // per interval, and a press that is followed at once by its release is easily lost). Moves are dropped if the queue is full; clicks and keys are not.
  struct Report {
    uint8_t id, length, data[8];
    uint16_t gapAfter;  // ms to wait before the next one goes
  };
  static constexpr int QUEUE = 48;
  Report queue[QUEUE];
  int qHead = 0, qCount = 0;
  uint32_t nextSendAt = 0;

  void send(int id, const uint8_t *data, size_t length, bool must = false, uint16_t gap = 12) {
    if (!up || !hid || length > 8) return;
    if (qCount >= QUEUE) {
      if (!must) return;
      qHead = (qHead + 1) % QUEUE, qCount--;  // make room: the oldest goes
    }
    Report &r = queue[(qHead + qCount++) % QUEUE];
    r.id = id, r.length = length, r.gapAfter = gap;
    memcpy(r.data, data, length);
    flush();
  }

  void flush() {
    if (!up || !hid) {
      qCount = 0;
      return;
    }
    while (qCount && (int32_t)(millis() - nextSendAt) >= 0) {
      Report &r = queue[qHead];
      NimBLECharacteristic *c = hid->getInputReport(r.id);
      if (c) {
        c->setValue(r.data, r.length);
        c->notify();
      }
      nextSendAt = millis() + r.gapAfter;
      qHead = (qHead + 1) % QUEUE, qCount--;
    }
  }

  void start() {
    if (started) return;
    NimBLEDevice::init("Desk Knob");
    if (prefs->getBool("btWipe", false)) {
      NimBLEDevice::deleteAllBonds();
      for (int i = 0; i < BLE_BONDS_MAX; i++) labels[i][0] = labelAddr[i][0] = 0;
      prefs->putBool("btWipe", false);
      saveLabels();
    }
    NimBLEDevice::setSecurityAuth(true, true, true);  // bond, with a code to compare, secure connections
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_YESNO);
    server = NimBLEDevice::createServer();
    server->setCallbacks(this, false);  // not the server's to delete
    hid = new NimBLEHIDDevice(server);
    hid->setManufacturer("Desk Knob");
    hid->setPnp(0x02, 0x303A, 0x4001, 0x0100);
    hid->setHidInfo(0x00, 0x01);
    static uint8_t map[] = {
        // keyboard, report 1
        0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01, 0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
        0x95, 0x01, 0x75, 0x08, 0x81, 0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0,
        // mouse, report 2: three buttons, x, y, wheel
        0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02, 0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x15, 0x00, 0x25, 0x01, 0x95, 0x03,
        0x75, 0x01, 0x81, 0x02, 0x95, 0x01, 0x75, 0x05, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08,
        0x95, 0x03, 0x81, 0x06, 0xC0, 0xC0,
        // consumer control, report 3: one 16 bit usage
        0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03, 0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0};
    static uint8_t consumerOnly[] = {0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03, 0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
                                     0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0};
    if (phone) hid->setReportMap(consumerOnly, sizeof consumerOnly);
    else hid->setReportMap(map, sizeof map);
    hid->setBatteryLevel(battery);
    if (!phone) hid->getInputReport(1), hid->getInputReport(2);
    hid->getInputReport(3);
    stream.begin(NimBLEUUID("6E400001-B5A3-F393-E0A9-E50E24DCCA9E"), NimBLEUUID("6E400002-B5A3-F393-E0A9-E50E24DCCA9E"), 2048, 512);  // out: room for a whole settings report, what does not fit is lost
    server->start();
    started = true;
    for (int i = 0; i < BLE_BONDS_MAX; i++) {
      char key[8];
      snprintf(key, sizeof key, "bta%d", i);
      prefs->getString(key, labelAddr[i], sizeof labelAddr[i]);
    }
    advertise();
  }

  void stop() {
    if (!started) return;
    NimBLEDevice::getAdvertising()->stop();
    if (up) server->disconnect(peerHandle);
    pairingUntil = 0;
    up = asking = false;
    changed = true;
  }

  // Visible and with its name while pairing mode is on; otherwise not discoverable, and a device it does not know is turned away.
  void advertise() {
    if (!started || !on) return;
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
    adv->stop();
    adv->setName("Desk Knob");
    adv->setAppearance(0x03C0);
    adv->addServiceUUID(NimBLEUUID((uint16_t)0x1812));
    adv->setDiscoverableMode(pairingUntil ? BLE_GAP_DISC_MODE_GEN : BLE_GAP_DISC_MODE_NON);
    adv->enableScanResponse(pairingUntil != 0);
    if (!up || pairingUntil) adv->start();
  }
};
