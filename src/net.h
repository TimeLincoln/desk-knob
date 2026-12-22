// The knob's own WiFi: it finds roughly where it is from its IP address, fetches the weather from open-meteo.com
// and sets its clock from the internet, so the clock page works on any PC (or none).
// A task does the waiting; the main loop only ever copies finished results (take).
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>
#include <time.h>
#include "ui.h"

enum NetState { NET_OFF, NET_NO_NETWORK, NET_CONNECTING, NET_ONLINE, NET_FAILED };

struct NetWeather {
  char temp[12] = "", sky[32] = "", range[32] = "", city[32] = "", wind[20] = "";
  int icon = 0;
  Day days[FORECAST_DAYS];
};

struct Found {  // a network seen in a scan
  char ssid[33] = "";
  int bars = 1;  // 1 to 3
  bool locked = true;
};
constexpr int FOUND_MAX = 10;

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
    lock = xSemaphoreCreateMutex();
    xTaskCreate(task, "net", 12288, this, 1, nullptr);
  }

  NetState state() const {
    if (!ssid[0]) return NET_NO_NETWORK;
    if (!enabled) return NET_OFF;
    return current;
  }
  const char *network() const { return ssid; }
  const char *place() const { return where; }
  bool weatherReady() const { return haveWeather; }
  bool timeReady() const { return time(nullptr) > 1700000000; }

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

  // Looking for networks: ask, then wait until scanDone(); the strongest come first.
  void requestScan() { scanning = 1; scanRequested = true; }
  bool scanDone() const { return scanning == 2; }
  int foundCount() const { return found; }
  const Found &foundAt(int i) const { return list[i]; }
  void refresh() { restart = true; locate = true; }  // fetch the location and weather again

  bool fahrenheitUnits() const { return fahrenheit; }
  void setFahrenheit(bool f) {
    fahrenheit = f;
    prefs->putBool("fahrenheit", f);
    refreshAt = 0;  // weather is fetched again in the new units
  }
  bool is24Hour() const { return clock24; }
  void setClock24(bool on) {
    clock24 = on;
    prefs->putBool("clock24", on);
  }

  // The time and date, as the clock page wants them. False until the clock is set.
  bool wallTime(Clock &c) const {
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
  Preferences *prefs = nullptr;
  SemaphoreHandle_t lock;
  char ssid[33] = "", pass[65] = "", where[32] = "";
  volatile bool enabled = true, restart = false, locate = true, fahrenheit = true, clock24 = false;
  volatile bool fresh = false, haveWeather = false;
  volatile NetState current = NET_CONNECTING;
  NetWeather shared;
  Found list[FOUND_MAX];
  volatile int found = 0, scanning = 0;  // scanning: 0 idle, 1 looking, 2 done
  volatile bool scanRequested = false;
  float latitude = 0, longitude = 0;
  bool located = false;
  uint32_t refreshAt = 0;
  int utcOffset = 0;

  static void task(void *self) { ((Net *)self)->run(); }

  void scan() {
    scanRequested = false;
    if (WiFi.getMode() == WIFI_OFF) WiFi.mode(WIFI_STA);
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
      if (!ssid[0] || !enabled) {
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        while (!restart) {
          if (scanRequested) {
            scan();
            if (!ssid[0] || !enabled) WiFi.mode(WIFI_OFF);
          }
          vTaskDelay(pdMS_TO_TICKS(500));
        }
        continue;
      }
      current = NET_CONNECTING;
      WiFi.mode(WIFI_STA);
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
      configTime(0, 0, "pool.ntp.org", "time.nist.gov");
      while (!restart && WiFi.status() == WL_CONNECTED) {
        if (locate || !located) locateByIp();
        if (located && (millis() > refreshAt || !refreshAt)) {
          if (fetchWeather()) refreshAt = millis() + 15 * 60 * 1000;
          else refreshAt = millis() + 2 * 60 * 1000;
        }
        for (int i = 0; i < 20 && !restart; i++) {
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
    String body = http.GET() == 200 ? http.getString() : "";
    http.end();
    return body;
  }

  void locateByIp() {
    locate = false;
    JsonDocument d;
    if (deserializeJson(d, get("https://ipwho.is/?fields=success,city,latitude,longitude")) || !(d["success"] | false)) return;
    latitude = d["latitude"] | 0.0f;
    longitude = d["longitude"] | 0.0f;
    strlcpy(where, d["city"] | "", sizeof where);
    located = true;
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

  bool fetchWeather() {
    char url[400];
    snprintf(url, sizeof url,
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f&current=temperature_2m,weather_code,is_day,wind_speed_10m,wind_direction_10m"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
             "&temperature_unit=%s&wind_speed_unit=%s&timezone=auto&forecast_days=4",
             latitude, longitude, fahrenheit ? "fahrenheit" : "celsius", fahrenheit ? "mph" : "kmh");
    JsonDocument d;
    if (deserializeJson(d, get(url))) return false;
    JsonObject now = d["current"], day = d["daily"];
    if (now.isNull() || day.isNull()) return false;
    const int offset = d["utc_offset_seconds"] | 0;
    if (offset != utcOffset || !timeReady()) {
      utcOffset = offset;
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
    haveWeather = true;
    xSemaphoreGive(lock);
    return true;
  }
};
