// Sends pixels to the ST77916 screen. The next strip is prepared while the last one is on its way (the display library waits for each
// one to finish). The library still does the start-up; after begin() only this may talk to the screen.
#pragma once
#include <Arduino.h>
#include <driver/spi_master.h>
#include <esp_heap_caps.h>
#include <freertos/semphr.h>

class Display {
 public:
  static constexpr int WIDTH = 360, ROWS = 12, BUFFERS = 3, QUEUE = 16, ROOM = 8 * 24 * 24;  // ROOM: pixels in a buffer, the largest area that is drawn at once

  bool begin(spi_host_device_t host, int cs, int hz) {
    spi_device_interface_config_t config = {};
    config.command_bits = 8;
    config.address_bits = 24;
    config.clock_speed_hz = hz;
    config.spics_io_num = cs;
    config.flags = SPI_DEVICE_HALFDUPLEX;
    config.queue_size = QUEUE;
    if (spi_bus_add_device(host, &config, &device) != ESP_OK) return false;
    if (!lock) lock = xSemaphoreCreateMutex();
    for (uint16_t *&b : buffers)
      if (!(b = (uint16_t *)heap_caps_aligned_alloc(16, ROOM * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL))) return false;
    return true;
  }

  void command(uint8_t reg, const uint8_t *data = nullptr, int size = 0) {  // up to 4 bytes of data
    spi_transaction_t &t = take();
    t.cmd = 0x02;
    t.addr = (uint32_t)reg << 8;
    t.length = size * 8;
    if (size) t.flags = SPI_TRANS_USE_TXDATA, memcpy(t.tx_data, data, size);  // never set for no data: the chip would then send 32 KB of rubbish
    queue(t);
  }

  void turn(bool halfWay) {
    const uint8_t order = halfWay ? 0xC0 : 0;
    command(0x36, &order, 1);
  }

  // The pixels that follow fill this part of the screen, row by row.
  void area(int x, int y, int w, int h) {
    const int x1 = x + w - 1, y1 = y + h - 1;
    const uint8_t columns[4] = {(uint8_t)(x >> 8), (uint8_t)x, (uint8_t)(x1 >> 8), (uint8_t)x1};
    const uint8_t rows[4] = {(uint8_t)(y >> 8), (uint8_t)y, (uint8_t)(y1 >> 8), (uint8_t)y1};
    command(0x2A, columns, 4);
    command(0x2B, rows, 4);
    command(0x2C);
  }

  // For both cores: a free buffer, to draw in; then it goes to the screen as it is, already in the screen's byte order.
  int grab() {
    for (;;) {
      xSemaphoreTake(lock, portMAX_DELAY);
      while (waiting && reclaim(0)) {}
      for (int i = 0; i < BUFFERS; i++)
        if (!busy[i]) {
          busy[i] = true;
          xSemaphoreGive(lock);
          return i;
        }
      xSemaphoreGive(lock);
      delayMicroseconds(15);
    }
  }
  uint16_t *of(int i) { return buffers[i]; }
  void release(int i) { busy[i] = false; }
  void show(int i, int x, int y, int w, int h) {
    xSemaphoreTake(lock, portMAX_DELAY);
    area(x, y, w, h);
    at = i;
    send(w * h);
    xSemaphoreGive(lock);
  }
  static void swap(uint16_t *p, int n) {  // starts on an even pixel
    uint32_t *t = (uint32_t *)p;
    for (; n > 0; n -= 2, t++) *t = (*t & 0x00FF00FF) << 8 | (*t >> 8 & 0x00FF00FF);
  }

  // Room for WIDTH * ROWS pixels; fill it with put(), then send() it. Waits if all the buffers are still on their way.
  uint16_t *buffer() {
    while (busy[at]) reclaim();
    return buffers[at];
  }
  void send(int pixels) {
    spi_transaction_t &t = take();
    t.flags = SPI_TRANS_MODE_QIO;
    t.cmd = 0x32;
    t.addr = 0x003C00;
    t.length = pixels * 16;
    t.tx_buffer = buffers[at];
    t.user = (void *)(intptr_t)(at + 1);
    busy[at] = true;
    at = (at + 1) % BUFFERS;
    queue(t);
  }
  void wait() {
    while (waiting) reclaim();
  }

  // Copies pixels, high byte first as the screen wants them.
  static void put(uint16_t *to, const uint16_t *from, int n) {
    if (((uintptr_t)to | (uintptr_t)from) & 2) {
      for (; n > 0; n--) *to++ = __builtin_bswap16(*from++);
      return;
    }
    uint32_t *t = (uint32_t *)to;
    const uint32_t *f = (const uint32_t *)from;
    for (; n >= 2; n -= 2) {
      const uint32_t v = *f++;
      *t++ = (v & 0x00FF00FF) << 8 | (v >> 8 & 0x00FF00FF);
    }
    if (n) *(uint16_t *)t = __builtin_bswap16(*(const uint16_t *)f);
  }

  // Rows between two pictures, as the screen wants them: k from 0, the first, to 32, the second. n is even.
  static void blend(uint16_t *to, const uint16_t *a, const uint16_t *b, int n, uint32_t k) {
    uint32_t *t = (uint32_t *)to;
    const uint32_t *pa = (const uint32_t *)a, *pb = (const uint32_t *)b;
    for (; n > 0; n -= 2, t++) {
      const uint32_t x = *pa++, y = *pb++;
      const uint32_t v = x == y ? x : (uint32_t)mixed(x & 0xFFFF, y & 0xFFFF, k) | (uint32_t)mixed(x >> 16, y >> 16, k) << 16;  // most of it is the same in both
      *t = (v & 0x00FF00FF) << 8 | (v >> 8 & 0x00FF00FF);
    }
  }
  static inline uint16_t mixed(uint32_t a, uint32_t b, uint32_t k) {
    if (a == b) return a;
    a = (a | a << 16) & 0x07E0F81F, b = (b | b << 16) & 0x07E0F81F;  // green apart from red and blue, with room to multiply
    const uint32_t c = (a + ((b - a) * k >> 5)) & 0x07E0F81F;
    return c | c >> 16;
  }

  // Part of a picture as wide as the screen.
  void picture(const uint16_t *pixels, int x, int y, int w, int h) {
    area(x, y, w, h);
    const int most = WIDTH * ROWS / w;
    for (int done = 0; done < h;) {
      const int rows = min(most, h - done);
      uint16_t *b = buffer();
      for (int i = 0; i < rows; i++) put(b + i * w, pixels + (y + done + i) * WIDTH + x, w);
      send(rows * w);
      done += rows;
    }
  }

 private:
  spi_device_handle_t device = nullptr;
  SemaphoreHandle_t lock = nullptr;
  uint16_t *buffers[BUFFERS] = {};
  volatile bool busy[BUFFERS] = {};
  int at = 0, next = 0, waiting = 0;
  spi_transaction_t pool[QUEUE];

  spi_transaction_t &take() {
    if (waiting == QUEUE) reclaim();
    spi_transaction_t &t = pool[next];
    next = (next + 1) % QUEUE;
    memset(&t, 0, sizeof t);
    return t;
  }
  void queue(spi_transaction_t &t) {
    if (spi_device_queue_trans(device, &t, portMAX_DELAY) == ESP_OK) waiting++;
    else if (t.user) busy[(intptr_t)t.user - 1] = false;
  }
  bool reclaim(TickType_t ticks = portMAX_DELAY) {
    spi_transaction_t *done = nullptr;
    if (!waiting || spi_device_get_trans_result(device, &done, ticks) != ESP_OK) return false;
    waiting--;
    if (done->user) busy[(intptr_t)done->user - 1] = false;
    return true;
  }
};
