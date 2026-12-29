// Into the flashing mode when a flashing program asks for it over USB (see flashing.h). The linker puts this in front of the USB library's
// own handling of the serial port's requests; the callback for the lines can't be used, as the core has it.
#include <Arduino.h>
#include "esp32-hal-tinyusb.h"
#include "tusb.h"
#include "flashing.h"

extern "C" bool __real_cdcd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request);
extern "C" bool __wrap_cdcd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
  static FlashingAsked asked;
  const bool ok = __real_cdcd_control_xfer_cb(rhport, stage, request);
  if (ok && stage == CONTROL_STAGE_ACK && request->bRequest == CDC_REQUEST_SET_CONTROL_LINE_STATE &&
      asked.lines(millis(), request->wValue & 1, request->wValue & 2))
    usb_persist_restart(RESTART_BOOTLOADER);
  return ok;
}
