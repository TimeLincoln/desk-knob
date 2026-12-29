// The SD card lent to the computer: over USB the knob is also a card reader, an empty one until the card is lent. The card then belongs to the
// computer alone. Both would keep their own idea of what is where on it and spoil each other's files, so the knob opens nothing on it until it is
// back, and then mounts it anew. The computer reads and writes from the USB library's task; the rest is called from the loop.
#pragma once
#include <Arduino.h>
#include <SD_MMC.h>
#include <USBMSC.h>
#include <atomic>
#include "ff.h"
extern "C" {
#include "diskio.h"
}

class Storage {
 public:
  void begin() {  // before USB.begin()
    drive.vendorID("DeskKnob");
    drive.productID("SD card");
    drive.productRevision("1");
    drive.onRead([](uint32_t sector, uint32_t offset, void *to, uint32_t bytes) { return move(sector, offset, bytes, [=](uint32_t n) { return disk_read(DRIVE, (BYTE *)to, sector, n); }); });
    drive.onWrite([](uint32_t sector, uint32_t offset, uint8_t *from, uint32_t bytes) { return move(sector, offset, bytes, [=](uint32_t n) { return disk_write(DRIVE, from, sector, n); }); });
    drive.onStartStop([](uint8_t, bool start, bool eject) {
      if (eject && !start) ejected = true;
      return true;
    });
  }
  // The card has to be mounted, with nothing open on it. false: it can't be lent.
  bool lend() {
    const int size = SD_MMC.sectorSize();
    if (size != SECTOR || !drive.begin(SD_MMC.cardSize() / SECTOR, SECTOR)) return false;
    ejected = held = false;
    sectors = 0;
    lentOut = true;
    drive.isWritable(true);
    drive.mediaPresent(true);
    return true;
  }
  // Returns once the computer's last piece is on the card. Then the card can be mounted again.
  void takeBack() {
    lentOut = false;
    drive.mediaPresent(false);
    while (moving) delay(1);
    held = false;
  }
  bool lent() const { return lentOut; }
  bool wasEjected() const { return ejected; }
  // The computer has it mounted (Linux and macOS say so), or did something with it just now.
  bool inUse() const { return lentOut && (held || (sectors && millis() - movedAt < 3000)); }
  uint32_t moved() const { return sectors; }
  static inline std::atomic<bool> held{false};

 private:
  static constexpr BYTE DRIVE = 0;  // the card is the only disk
  static constexpr int SECTOR = 512;
  template <class F> static int32_t move(uint32_t, uint32_t offset, uint32_t bytes, F go) {
    moving = true;  // before it looks: takeBack() waits for this
    int32_t done = -1;
    if (lentOut && !offset && !(bytes % SECTOR) && go(bytes / SECTOR) == RES_OK) done = bytes, sectors += bytes / SECTOR;
    movedAt = millis();
    moving = false;
    return done;
  }
  static inline USBMSC drive;
  static inline std::atomic<bool> lentOut{false}, moving{false}, ejected{false};
  static inline std::atomic<uint32_t> sectors{0}, movedAt{0};
};

// The computer locks the slot while it has the card mounted. The framework leaves this one out.
extern "C" bool tud_msc_prevent_allow_medium_removal_cb(uint8_t, uint8_t locked, uint8_t) {
  Storage::held = locked & 1;
  return true;
}
