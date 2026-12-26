// The knob's own WiFi: it finds roughly where it is from its IP address, fetches the weather from open-meteo.com
// and sets its clock from the internet, so the clock page works on any PC (or none).
// A task does the waiting; the main loop only ever copies finished results (take).
#pragma once
#include <atomic>
#include <freertos/idf_additions.h>
#include <esp_dpp.h>
#include <esp_event.h>
#include <esp_wifi.h>
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <mbedtls/platform.h>
#include <sys/time.h>
#include <time.h>
#include "ui.h"

enum NetState { NET_OFF, NET_NO_NETWORK, NET_CONNECTING, NET_ONLINE, NET_FAILED };

struct NetWeather {
  char temp[12] = "", sky[32] = "", range[32] = "", city[32] = "", wind[20] = "";
  int icon = 0;
  Day days[FORECAST_DAYS];
  Hours hours;
};

void farBegin();  // nvs_far.cpp

struct Found {  // a network seen in a scan
  char ssid[33] = "";
  int bars = 1;  // 1 to 3
  bool locked = true;
};
constexpr int FOUND_MAX = 10;

struct FoundPlace {  // a place that fits what was searched for
  char name[32] = "", region[48] = "";
  float latitude = 0, longitude = 0;
};
constexpr int PLACES_MAX = 8;

class Net {
 public:
  // Reads what is saved and starts the task.
  void begin(Preferences &p) {
    prefs = &p;
    p.getString("wifiSsid", ssid, sizeof ssid);
    p.getString("wifiPass", pass, sizeof pass);
    enabled = p.getBool("wifiOn", true);
    fahrenheit = p.getBool("fahrenheit", true);
    clock24 = p.getBool("clock24", false);
    p.getString("place", chosen, sizeof chosen);
    if (p.isKey("utcOffset")) setZone(p.getInt("utcOffset"));  // the clock itself runs on through a restart, though not without power
    lock = xSemaphoreCreateMutex();
    // A secure connection wants two blocks of over 16 KB, which the fast memory does not have left: they go in the big one.
    mbedtls_platform_set_calloc_free([](size_t n, size_t size) -> void * { return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); },
                                     [](void *p) { heap_caps_free(p); });
    farBegin();  // its stack is in the slower memory
    xTaskCreateWithCaps(task, "net", 12288, this, 1, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  }

  NetState state() const {
    if (!ssid[0]) return NET_NO_NETWORK;
    if (!enabled) return NET_OFF;
    return current;
  }
  // For the knob's sleep: turns the radio off, whatever is set, and back on. asleep(): it is off.
  void sleep(bool wanted) {
    if (wanted == paused) return;
    off = false;
    paused = wanted;
    restart = true;
  }
  uint32_t weatherCame() const { return haveWeather ? weatherAt : 0; }
  bool asleep() const { return paused && off; }
  const char *network() const { return ssid; }
  const char *place() const { return where; }
  // The place the weather is for: "<latitude> <longitude> <name>", or "" to find it from the IP address.
  const char *chosenPlace() const { return chosen; }
  bool setPlace(const char *text) {
    float lat, lon;
    if (text[0] && (sscanf(text, "%f %f", &lat, &lon) != 2 || fabsf(lat) > 90 || fabsf(lon) > 180)) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(chosen, text, sizeof chosen);
    xSemaphoreGive(lock);
    prefs->putString("place", chosen);
    locate = true;
    return true;
  }
  // A computer's clock and time zone: the knob goes on from there when the computer leaves. Its own, from the internet, goes first.
  void setTime(uint32_t epoch, int offset) {
    if (ownTime() || epoch < 1700000000 || abs(offset) > 15 * 3600) return;
    if (offset != utcOffset || !zoneKnown) setZone(offset);
    if (labs((long)(time(nullptr) - (time_t)epoch)) > 1) {
      const timeval now = {(time_t)epoch, 0};
      settimeofday(&now, nullptr);
    }
  }
  bool weatherReady() const { return haveWeather; }
  bool timeReady() const { return zoneKnown && time(nullptr) > 1700000000; }  // the time zone comes with the weather
  bool ownWeather() const { return state() == NET_ONLINE && haveWeather && millis() - weatherAt < 45 * 60000; }  // likewise; three fetches may fail
  bool ownTime() const { return state() == NET_ONLINE && timeReady(); }  // this goes before a computer's

  // A network and password, from the PC or the keyboard; empty ssid forgets it.
  void setNetwork(const char *s, const char *pw) {
    strlcpy(ssid, s, sizeof ssid);
    strlcpy(pass, pw, sizeof pass);
    prefs->putString("wifiSsid", ssid);
    prefs->putString("wifiPass", pass);
    enabled = true;
    prefs->putBool("wifiOn", true);
    restart = true;
  }
  void setEnabled(bool on) {
    enabled = on;
    prefs->putBool("wifiOn", on);
    restart = true;
  }
  bool isEnabled() const { return enabled; }
  int lastAnswer() const { return answer; }  // of the last web page: 200, or what went wrong

  // Wi-Fi Easy Connect: a phone sends a network straight to the knob, encrypted. Ask, then easyNews() says once that easyCode() is ready for the
  // phone (EASY_READY), or how it ended. The knob leaves its network meanwhile.
  enum Easy { EASY_NONE, EASY_READY, EASY_GOT, EASY_FAILED };
  void requestEasy(bool on) {
    if (on) easyWanted = true, restart = true;
    else easyStop = true;
  }
  Easy easyNews() { return (Easy)easyTold.exchange(EASY_NONE); }
  const char *easyCode() const { return easyUri; }

  // Looking for networks: ask, then wait until scanDone(); the strongest come first.
  void requestScan() { scanning = 1; scanRequested = true; }
  bool scanBusy() const { return scanning == 1; }
  bool scanDone() const { return scanning == 2; }
  int foundCount() const { return found; }
  const Found &foundAt(int i) const { return list[i]; }

  // Looking for a place by city or postal code (only while online): ask, then wait until placesDone().
  void searchPlaces(const char *text) {
    strlcpy(query, text, sizeof query);
    placesFound = 0, placesError = true;  // until there is an answer
    placesSearched = false;
    placesWanted = true;
  }
  bool placesDone() const { return placesSearched; }
  bool placesFailed() const { return placesError; }  // no answer, which is not the same as nothing found
  int placeCount() const { return placesFound; }
  const FoundPlace &placeAt(int i) const { return places[i]; }
  bool choosePlace(int i) {
    char text[sizeof chosen];
    snprintf(text, sizeof text, "%.2f %.2f %s", places[i].latitude, places[i].longitude, places[i].name);  // about 1 km is all a forecast needs
    return setPlace(text);
  }
  void refresh() { restart = true; locate = true; }  // fetch the location and weather again

  bool fahrenheitUnits() const { return fahrenheit; }
  void setFahrenheit(bool f) {
    fahrenheit = f;
    prefs->putBool("fahrenheit", f);
    refreshAt = 0;  // weather is fetched again in the new units
  }
  int zoneSeconds() const { return utcOffset; }
  bool is24Hour() const { return clock24; }
  void setClock24(bool on) {
    clock24 = on;
    prefs->putBool("clock24", on);
  }

  // The time and date, as the clock page wants them. False until the clock is set.
  bool wallTime(Clock &c, bool clock24) const {
    if (!timeReady()) return false;
    const time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    char date[16], day[4];
    strftime(date, sizeof date, "%a, %b", &t);
    for (char *p = date; *p; p++) *p = toupper(*p);
    snprintf(day, sizeof day, "%d", t.tm_mday);
    if (clock24) {
      snprintf(c.time, sizeof c.time, "%02d:%02d", t.tm_hour, t.tm_min);
      c.ampm[0] = 0;
    } else {
      snprintf(c.time, sizeof c.time, "%d:%02d", t.tm_hour % 12 ? t.tm_hour % 12 : 12, t.tm_min);
      strcpy(c.ampm, t.tm_hour < 12 ? "AM" : "PM");
    }
    strlcpy(c.date, date, sizeof c.date);
    strlcpy(c.day, day, sizeof c.day);
    strlcpy(c.city, where, sizeof c.city);
    return true;
  }

  // Copies the latest weather in, once, if there is any new.
  bool take(NetWeather &out) {
    if (!fresh) return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    out = shared;
    fresh = false;
    xSemaphoreGive(lock);
    return true;
  }

 private:
  void setZone(int offset) {
    if (!zoneKnown || offset != utcOffset) {
      if (prefs->getInt("utcOffset", -1) != offset) prefs->putInt("utcOffset", offset);
      utcOffset = offset;
    }
    char zone[24];  // the sign is the other way round here: hours behind
    snprintf(zone, sizeof zone, "UTC%c%d:%02d", offset > 0 ? '-' : '+', abs(offset) / 3600, abs(offset) / 60 % 60);
    setenv("TZ", zone, 1);
    tzset();
    zoneKnown = true;
  }
  Preferences *prefs = nullptr;
  SemaphoreHandle_t lock;
  char ssid[33] = "", pass[65] = "", where[32] = "", chosen[64] = "";
  volatile bool enabled = true, restart = false, locate = true, fahrenheit = true, clock24 = false;
  volatile bool fresh = false, haveWeather = false;
  volatile NetState current = NET_CONNECTING;
  NetWeather shared;
  Found list[FOUND_MAX];
  volatile bool paused = false, off = false;
  bool radioOn = false;
  volatile int found = 0, scanning = 0;  // scanning: 0 idle, 1 looking, 2 done
  volatile bool scanRequested = false;
  FoundPlace places[PLACES_MAX];
  char query[64] = "";
  volatile int placesFound = 0;
  volatile bool placesWanted = false, placesSearched = false, placesError = false;
  float latitude = 0, longitude = 0;
  bool located = false, placeFresh = false;  // there is a place; it is the one asked for
  uint32_t triedAt = 0;
  uint32_t refreshAt = 0;
  volatile uint32_t weatherAt = 0;  // when it was last fetched
  int utcOffset = 0;
  volatile bool zoneKnown = false;
  volatile int answer = 0;

  volatile bool easyWanted = false, easyStop = false;
  std::atomic<int> easyTold{EASY_NONE};
  char easyUri[160] = "";
  std::atomic<int> easyHeard{0};  // from the Wi-Fi: 1 the code is made, 2 a network came, 3 a try failed
  char easySsid[33] = "", easyPass[65] = "";

  static void easyEvent(void *me, esp_event_base_t, int32_t id, void *data) {
    Net &n = *(Net *)me;
    if (id == WIFI_EVENT_DPP_URI_READY && data) {
      strlcpy(n.easyUri, (const char *)((wifi_event_dpp_uri_ready_t *)data)->uri, sizeof n.easyUri);
      n.easyHeard = 1;
    } else if (id == WIFI_EVENT_DPP_CFG_RECVD && data) {
      const auto *all = (wifi_event_dpp_config_received_t *)data;
      for (int i = 0; i < all->total_conf; i++) {
        const esp_dpp_config_data_t &c = all->configs[i];
        if (!c.password_len || !c.ssid_len || c.ssid_len > 32 || c.password_len > 64) continue;  // one without a password needs more than the knob keeps
        memcpy(n.easySsid, c.ssid, c.ssid_len), n.easySsid[c.ssid_len] = 0;
        memcpy(n.easyPass, c.password, c.password_len), n.easyPass[c.password_len] = 0;
        n.easyHeard = 2;
        return;
      }
      n.easyHeard = 3;
    } else if (id == WIFI_EVENT_DPP_FAILED) {
      n.easyHeard = 3;
    }
  }

  void easy() {
    easyWanted = easyStop = false;
    easyHeard = 0;
    current = NET_CONNECTING;
    radio(true);
    WiFi.disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_event_handler_instance_t handler = nullptr;
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, easyEvent, this, &handler);
    bool got = false;
    if (esp_supp_dpp_init() == ESP_OK) {
      if (esp_supp_dpp_bootstrap_gen("6", DPP_BOOTSTRAP_QR_CODE, nullptr, nullptr) == ESP_OK) {
        int tries = 0;
        for (const uint32_t t = millis(); millis() - t < 120000 && !easyStop && !got;) {
          const int heard = easyHeard.exchange(0);
          if (heard == 1 && esp_supp_dpp_start_listen() == ESP_OK) easyTold = EASY_READY;
          if (heard == 3 && (++tries > 3 || !easyUri[0] || esp_supp_dpp_start_listen() != ESP_OK)) break;
          got = heard == 2;
          vTaskDelay(pdMS_TO_TICKS(50));
        }
      }
      if (got) vTaskDelay(pdMS_TO_TICKS(300));  // the last word to the phone goes out
      esp_supp_dpp_stop_listen();
      esp_supp_dpp_deinit();
    }
    esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, handler);
    if (got) setNetwork(easySsid, easyPass);
    memset(easyPass, 0, sizeof easyPass);
    easyUri[0] = 0;
    easyTold = got ? EASY_GOT : EASY_FAILED;
  }

  static void task(void *self) { ((Net *)self)->run(); }

  // Off stops the radio and keeps the library's memory. WIFI_OFF would free it, and a connection that still holds a
  // message from it (the link's, Tailscale's, a page's) then crashes the knob when it is closed.
  void radio(bool on) {
    if (on == radioOn) return;
    radioOn = on;
    if (!on) {
      WiFi.disconnect();
      esp_wifi_stop();
    } else if (WiFi.getMode() == WIFI_OFF) {
      WiFi.mode(WIFI_STA);  // the first time
    } else {
      esp_wifi_start();
    }
    for (int i = 0; i < 100 && WiFi.STA.started() != on; i++) vTaskDelay(pdMS_TO_TICKS(10));
  }

  void scan() {
    scanRequested = false;
    radio(true);
    const int n = WiFi.scanNetworks();
    int count = 0;
    Found fresh[FOUND_MAX];
    for (int i = 0; i < n && count < FOUND_MAX; i++) {  // already strongest first
      const String name = WiFi.SSID(i);
      if (!name.length()) continue;
      bool again = false;
      for (int j = 0; j < count; j++) again |= !strcmp(fresh[j].ssid, name.c_str());
      if (again) continue;
      strlcpy(fresh[count].ssid, name.c_str(), sizeof fresh[count].ssid);
      const int rssi = WiFi.RSSI(i);
      fresh[count].bars = rssi > -55 ? 3 : rssi > -70 ? 2 : 1;
      fresh[count].locked = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
      count++;
    }
    WiFi.scanDelete();
    for (int i = 0; i < count; i++) list[i] = fresh[i];
    found = count;
    scanning = 2;
  }

  void run() {
    for (;;) {
      restart = false;
      if (easyWanted) easy(), restart = false;
      if (!ssid[0] || !enabled || paused) {
        radio(false);
        if (paused) current = NET_CONNECTING;  // once it is back
        off = !restart;
        while (!restart) {
          if (scanRequested && !paused) {
            scan();
            if (!ssid[0] || !enabled) radio(false);
          }
          vTaskDelay(pdMS_TO_TICKS(paused ? 30 : 500));
        }
        continue;
      }
      current = NET_CONNECTING;
      radio(true);
      WiFi.begin(ssid, pass);
      for (int i = 0; i < 40 && WiFi.status() != WL_CONNECTED && !restart; i++) {
        if (scanRequested) scan();
        vTaskDelay(pdMS_TO_TICKS(500));
      }
      if (restart) continue;
      if (WiFi.status() != WL_CONNECTED) {
        current = NET_FAILED;
        for (int i = 0; i < 60 && !restart; i++) {  // then try again
          if (scanRequested) scan();
          vTaskDelay(pdMS_TO_TICKS(1000));
        }
        continue;
      }
      current = NET_ONLINE;
      configTime(utcOffset, 0, "pool.ntp.org", "time.nist.gov");
      refreshAt = 0;  // what is shown may be older, or a computer's
      while (!restart && WiFi.status() == WL_CONNECTED) {
        if (locate || ((!located || !placeFresh) && millis() - triedAt > 15000)) findPlace();  // a search that failed is tried again
        if (located && (millis() > refreshAt || !refreshAt)) {
          if (fetchWeather()) refreshAt = millis() + 15 * 60 * 1000;
          else refreshAt = millis() + 2 * 60 * 1000;
        }
        for (int i = 0; i < 20 && !restart && !locate; i++) {
          if (placesWanted) findPlaces();
          if (scanRequested) scan();
          vTaskDelay(pdMS_TO_TICKS(500));
        }
      }
      if (!restart) current = NET_FAILED;  // it dropped: the loop connects again
    }
  }

  // Asks for the whole body of a page, or "" if it fails.
  String get(const char *url) {
    WiFiClientSecure client;
    client.setInsecure();  // only public weather and a rough place are read
    HTTPClient http;
    http.setConnectTimeout(8000);
    http.setTimeout(8000);
    if (!http.begin(client, url)) return "";
    answer = http.GET();
    String body = answer == 200 ? http.getString() : "";
    http.end();
    return body;
  }

  void findPlaces() {
    placesWanted = false;
    char url[320] = "https://geocoding-api.open-meteo.com/v1/search?count=8&name=";
    size_t n = strlen(url);
    for (const char *c = query; *c && n < sizeof url - 4; c++) {
      if (isalnum((uint8_t)*c)) url[n++] = *c, url[n] = 0;
      else n += snprintf(url + n, sizeof url - n, "%%%02X", (uint8_t)*c);
    }
    JsonDocument wanted, d;
    for (const char *key : {"name", "admin1", "country", "country_code", "latitude", "longitude"}) wanted["results"][0][key] = true;
    placesError = bool(deserializeJson(d, get(url), DeserializationOption::Filter(wanted)));
    int count = 0;
    for (JsonObject p : d["results"].as<JsonArray>()) {
      if (count >= PLACES_MAX) break;
      FoundPlace &f = places[count++];
      strlcpy(f.name, p["name"] | "", sizeof f.name);
      const char *area = p["admin1"] | "", *code = p["country_code"] | "";
      if (area[0]) snprintf(f.region, sizeof f.region, "%s, %s", area, code);
      else strlcpy(f.region, p["country"] | code, sizeof f.region);
      f.latitude = p["latitude"] | 0.0f, f.longitude = p["longitude"] | 0.0f;
    }
    placesFound = count;
    placesSearched = true;
  }

  void findPlace() {
    locate = placeFresh = false;
    triedAt = millis();
    char text[sizeof chosen];
    xSemaphoreTake(lock, portMAX_DELAY);
    strlcpy(text, chosen, sizeof text);
    xSemaphoreGive(lock);
    int name = 0;
    if (sscanf(text, "%f %f %n", &latitude, &longitude, &name) == 2 && name) {
      strlcpy(where, text + name, sizeof where);
      located = placeFresh = true;
      refreshAt = 0;
      return;
    }
    locateByIp();
  }

  void locateByIp() {
    JsonDocument d;
    if (deserializeJson(d, get("https://ipwho.is/?fields=success,city,latitude,longitude")) || !(d["success"] | false)) return;
    latitude = d["latitude"] | 0.0f;
    longitude = d["longitude"] | 0.0f;
    strlcpy(where, d["city"] | "", sizeof where);
    located = placeFresh = true;
    refreshAt = 0;
  }

  static int iconFor(int code, bool day) {
    int icon;
    switch (code) {
      case 0: case 1: icon = ICON_SUN; break;
      case 2: icon = ICON_PARTLY_DAY; break;
      case 3: icon = ICON_CLOUD; break;
      case 45: case 48: icon = ICON_FOG; break;
      case 56: case 57: case 66: case 67: icon = ICON_SLEET; break;
      case 95: case 96: case 99: icon = ICON_STORM; break;
      case 51: case 53: case 55: case 61: case 63: case 65: case 80: case 81: case 82: icon = ICON_RAIN; break;
      case 71: case 73: case 75: case 77: case 85: case 86: icon = ICON_SNOW; break;
      default: icon = ICON_NONE;
    }
    if (!day) icon = icon == ICON_SUN ? ICON_MOON : icon == ICON_PARTLY_DAY ? ICON_PARTLY_NIGHT : icon;
    return icon;
  }

  static const char *skyFor(int code) {
    switch (code) {
      case 0: return "Clear";            case 1: return "Mostly clear";    case 2: return "Partly cloudy";
      case 3: return "Cloudy";           case 45: return "Fog";            case 48: return "Freezing fog";
      case 51: return "Light drizzle";   case 53: return "Drizzle";        case 55: return "Heavy drizzle";
      case 56: case 57: return "Freezing drizzle";
      case 61: return "Light rain";      case 63: return "Rain";           case 65: return "Heavy rain";
      case 66: case 67: return "Freezing rain";
      case 71: return "Light snow";      case 73: return "Snow";           case 75: return "Heavy snow";
      case 77: return "Snow grains";     case 80: return "Light showers";  case 81: return "Showers";
      case 82: return "Heavy showers";   case 85: case 86: return "Snow showers";
      case 95: return "Thunderstorm";    case 96: case 99: return "Thunderstorm, hail";
      default: return "";
    }
  }

  // Days from 1970 to a date.
  static uint32_t daysTo(int y, int m, int d) {
    y -= m <= 2;
    const int era = y / 400, year = y - era * 400, day = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + year * 365 + year / 4 - year / 100 + day - 719468;
  }

  struct BigMemory : ArduinoJson::Allocator {  // the slower kind, there is plenty of it
    void *allocate(size_t n) override { return ps_malloc(n); }
    void deallocate(void *p) override { free(p); }
    void *reallocate(void *p, size_t n) override { return ps_realloc(p, n); }
  };

  bool fetchWeather() {
    char url[640];
    snprintf(url, sizeof url,
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f&current=temperature_2m,weather_code,is_day,wind_speed_10m,wind_direction_10m,apparent_temperature,relative_humidity_2m"
             "&hourly=temperature_2m,weather_code,precipitation_probability,is_day&forecast_hours=30"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
             "&temperature_unit=%s&wind_speed_unit=%s&timezone=auto&forecast_days=4",
             latitude, longitude, fahrenheit ? "fahrenheit" : "celsius", fahrenheit ? "mph" : "kmh");
    BigMemory memory;
    JsonDocument d(&memory);
    if (deserializeJson(d, get(url))) return false;
    JsonObject now = d["current"], day = d["daily"];
    if (now.isNull() || day.isNull()) return false;
    const int offset = d["utc_offset_seconds"] | 0;
    if (offset != utcOffset || !timeReady()) {
      setZone(offset);
      configTime(offset, 0, "pool.ntp.org", "time.nist.gov");
    }
    NetWeather w;
    const int code = now["weather_code"] | 0;
    snprintf(w.temp, sizeof w.temp, "%d°", (int)lroundf(now["temperature_2m"] | 0.0f));
    strlcpy(w.sky, skyFor(code), sizeof w.sky);
    snprintf(w.range, sizeof w.range, "H %d°  L %d°", (int)lroundf(day["temperature_2m_max"][0] | 0.0f), (int)lroundf(day["temperature_2m_min"][0] | 0.0f));
    w.icon = iconFor(code, (now["is_day"] | 1) != 0);
    static const char *const points[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};  // where the wind comes from
    snprintf(w.wind, sizeof w.wind, "%d %s %s", (int)lroundf(now["wind_speed_10m"] | 0.0f), fahrenheit ? "mph" : "kph",
             points[((int)lroundf((now["wind_direction_10m"] | 0.0f) / 45.0f)) & 7]);
    if (!now["apparent_temperature"].isNull()) snprintf(w.hours.feels, sizeof w.hours.feels, "%d°", (int)lroundf(now["apparent_temperature"] | 0.0f));
    if (!now["relative_humidity_2m"].isNull()) snprintf(w.hours.humidity, sizeof w.hours.humidity, "%d%%", now["relative_humidity_2m"] | 0);
    JsonObject hour = d["hourly"];
    struct tm first = {};
    if (sscanf(hour["time"][0] | "", "%d-%d-%dT%d", &first.tm_year, &first.tm_mon, &first.tm_mday, &first.tm_hour) == 4) {
      w.hours.start = daysTo(first.tm_year, first.tm_mon, first.tm_mday) * 86400u + first.tm_hour * 3600u;
      w.hours.count = min((int)hour["time"].size(), Hours::MOST);
      for (int i = 0; i < w.hours.count; i++) {
        w.hours.temp[i] = constrain((int)lroundf(hour["temperature_2m"][i] | 0.0f), -127, 127);
        w.hours.icon[i] = iconFor(hour["weather_code"][i] | 0, (hour["is_day"][i] | 1) != 0);
        w.hours.chance[i] = hour["precipitation_probability"][i] | 0;
      }
    }
    strlcpy(w.city, where, sizeof w.city);
    for (int i = 0; i < FORECAST_DAYS; i++) {  // today is the clock; the forecast starts tomorrow
      Day &f = w.days[i];
      const char *date = day["time"][i + 1] | "";
      struct tm t = {};
      int y, m, dd;
      if (sscanf(date, "%d-%d-%d", &y, &m, &dd) == 3) {
        t.tm_year = y - 1900, t.tm_mon = m - 1, t.tm_mday = dd;
        mktime(&t);
        strftime(f.name, sizeof f.name, "%a", &t);
      }
      snprintf(f.high, sizeof f.high, "%d°", (int)lroundf(day["temperature_2m_max"][i + 1] | 0.0f));
      snprintf(f.low, sizeof f.low, "%d°", (int)lroundf(day["temperature_2m_min"][i + 1] | 0.0f));
      const int chance = day["precipitation_probability_max"][i + 1] | 0;
      if (chance) snprintf(f.chance, sizeof f.chance, "%d%%", chance);
      f.icon = iconFor(day["weather_code"][i + 1] | 0, true);
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    shared = w;
    fresh = true;
    weatherAt = millis();
    haveWeather = true;
    xSemaphoreGive(lock);
    return true;
  }
};
