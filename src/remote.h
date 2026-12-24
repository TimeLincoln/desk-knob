// The way to the computer's Claude when the knob is not plugged in: a line of text each way over Tailscale (lib/microlink), to
// host/knob_claude.py, which listens on the computer's Tailscale address only. The knob proves that it knows the key it was given over USB.
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <freertos/idf_additions.h>
#include <freertos/stream_buffer.h>
#include <mbedtls/platform.h>
#include <psa/crypto.h>
extern "C" {
#include "microlink.h"
}
void farBegin();  // nvs_far.cpp

class Remote {
 public:
  enum State { OFF, JOINING, LOGIN, LINKING, LINKED };
  volatile State state = OFF;
  char login[MICROLINK_AUTH_URL_MAX] = "";  // to be opened once, to let the knob into the network
  volatile uint32_t refused = 0;

  void begin(Preferences &store) {
    prefs = &store;
    store.getString("claudeIp", address, sizeof address);
    store.getString("claudeKey", key, sizeof key);
    port = store.getInt("claudePort", 0);
    // the memory for encrypted connections: the slower kind, there is plenty of it
    mbedtls_platform_set_calloc_free([](size_t n, size_t size) -> void * { return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }, heap_caps_free);
  }

  // From USB only: KK <address> <port> <key in hex>
  void learn(const char *line) {
    char ip[20], k[72];
    int p;
    if (sscanf(line, "KK %19s %d %71s", ip, &p, k) != 3 || !microlink_parse_ip(ip) || strlen(k) != 64 || p < 1 || p > 65535) return;
    if (!strcmp(ip, address) && !strcmp(k, key) && p == port) return;
    if (wanted) return;  // in use; it comes again with the next connection
    strlcpy(address, ip, sizeof address), strlcpy(key, k, sizeof key), port = p;
    prefs->putString("claudeIp", address), prefs->putString("claudeKey", key), prefs->putInt("claudePort", port);
  }
  bool known() const { return key[0] && port; }

  void want(bool on) {
    if (on && !known()) on = false;
    wanted = on;
    if (!on || started) return;
    started = true;
    out = xStreamBufferCreateWithCaps(32 * 1024, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    in = xStreamBufferCreateWithCaps(32 * 1024, 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out || !in) return;
    farBegin();
    xTaskCreatePinnedToCoreWithCaps([](void *self) { ((Remote *)self)->run(); }, "remote", 8192, this, 3, nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }

  // For the loop: a line to the computer, whole or not at all, and what came from it.
  bool send(const char *line) {
    const size_t n = strlen(line);
    if (state != LINKED || xStreamBufferSpacesAvailable(out) < n + 1) return false;
    xStreamBufferSend(out, line, n, 0);
    return xStreamBufferSend(out, "\n", 1, 0) == 1;
  }
  size_t room() const { return state == LINKED ? xStreamBufferSpacesAvailable(out) : 0; }
  size_t read(char *to, size_t size) { return started && in ? xStreamBufferReceive(in, to, size, 0) : 0; }

 private:
  Preferences *prefs = nullptr;
  char address[20] = "", key[72] = "";
  int port = 0;
  volatile bool wanted = false;
  bool started = false;
  StreamBufferHandle_t out = nullptr, in = nullptr;
  microlink_t *ml = nullptr;
  microlink_tcp_socket_t *sock = nullptr;

  static bool online() { return WiFi.status() == WL_CONNECTED; }
  void rest(uint32_t ms) {
    for (const uint32_t t = millis(); millis() - t < ms && wanted;) vTaskDelay(pdMS_TO_TICKS(100));
  }

  void run() {
    bool wasOnline = false;
    for (;;) {
      if (!wanted || !online()) {
        state = OFF;
        wasOnline = wasOnline && online();
        vTaskDelay(pdMS_TO_TICKS(300));
        continue;
      }
      if (!ml) {
        state = JOINING;
        microlink_config_t config = {};
        config.device_name = "desk-knob";
        ml = microlink_init(&config);
        if (!ml || microlink_start(ml) != ESP_OK) {
          if (ml) microlink_destroy(ml);
          ml = nullptr;
          rest(30000);
          continue;
        }
      } else if (!wasOnline) {
        microlink_rebind(ml);  // the Wi-Fi was away
      }
      wasOnline = true;
      if (microlink_get_state(ml) == ML_STATE_NEEDS_LOGIN) {
        if (microlink_get_auth_url(ml, login, sizeof login) == ESP_OK) state = LOGIN;
      } else {
        state = JOINING;
      }
      if (!microlink_is_connected(ml)) {
        rest(500);
        continue;
      }
      state = LINKING;
      sock = microlink_tcp_connect(ml, microlink_parse_ip(address), port, 15000);
      if (sock && hello()) talk();
      if (sock) microlink_tcp_close(sock);
      sock = nullptr;
      state = LINKING;
      rest(5000);
    }
  }

  // The computer sends a number used once; the answer shows that the knob has the key, without sending the key.
  bool hello() {
    char line[80];
    size_t n = 0;
    while (n < sizeof line - 1) {
      if (microlink_tcp_recv(sock, line + n, 1, 8000) != 1) return false;
      if (line[n] == '\n') break;
      n++;
    }
    line[n] = 0;
    if (strncmp(line, "KC ", 3)) return false;
    uint8_t raw[32], sum[32];
    for (int i = 0; i < 32; i++) {
      const char two[3] = {key[i * 2], key[i * 2 + 1], 0};
      raw[i] = strtol(two, nullptr, 16);
    }
    psa_key_attributes_t kind = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&kind, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&kind, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&kind, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_key_id_t id = 0;
    size_t made = 0;
    if (psa_crypto_init() != PSA_SUCCESS || psa_import_key(&kind, raw, sizeof raw, &id) != PSA_SUCCESS) return false;
    const psa_status_t ok = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), (const uint8_t *)line + 3, n - 3, sum, sizeof sum, &made);
    psa_destroy_key(id);
    if (ok != PSA_SUCCESS || made != sizeof sum) return false;
    char answer[80] = "KM ";
    for (int i = 0; i < 32; i++) snprintf(answer + 3 + i * 2, 3, "%02x", sum[i]);
    strlcat(answer, "\nKH\n", sizeof answer);
    return microlink_tcp_send(sock, answer, strlen(answer)) == ESP_OK;
  }

  void talk() {
    static EXT_RAM_BSS_ATTR char buf[2048];
    xStreamBufferReset(out);
    uint32_t heardAt = millis(), askedAt = millis();
    bool first = true;
    while (wanted && online()) {
      const int n = microlink_tcp_recv(sock, buf, sizeof buf, 20);
      if (n < 0) {
        if (first) refused = refused + 1;
        return;
      }
      if (n > 0) {
        first = false;
        state = LINKED;
        heardAt = millis();
        xStreamBufferSend(in, buf, n, pdMS_TO_TICKS(3000));
      }
      for (size_t got; (got = xStreamBufferReceive(out, buf, sizeof buf, 0)) > 0;)
        if (microlink_tcp_send(sock, buf, got) != ESP_OK) return;
      if (millis() - askedAt > 25000) {  // is it still there?
        askedAt = millis();
        if (microlink_tcp_send(sock, "KB\n", 3) != ESP_OK) return;
      }
      if (millis() - heardAt > 60000) return;
    }
  }
};
