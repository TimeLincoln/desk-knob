// The board's second chip (ESP32-U4WDH): connects to a Bluetooth speaker and plays the knob's sound on it. It only does what it is told,
// one line per command, by the main chip (serial link) or a computer (USB, plug turned over), and answers both. Bluetooth is off until
// it is needed.
//   hello           answers HELLO <version>; the first line after its sleep is lost, so this is sent until it answers
//   scan            look for speakers for 10 s        -> SPEAKER <address> <signal dBm> <name>, then SCAN done <count>
//   connect <addr>  pair if needed, and connect       -> STATE connecting | connected <addr> | idle | off
//   chime           three soft notes                  -> PLAY start, PLAY done
//   alarm           the same, again and again, until stop
//   tone <seconds>  a steady note, to listen for gaps
//   sound <rate> <channels>  16-bit sound follows in packets; end closes it -> TAKEN <bytes>, as it is played; PLAY done
//   volume <0-100>  the speaker's own volume          -> VOLUME <0-100> when it confirms
//   update <bytes>  new firmware follows in packets   -> TAKEN <bytes>; UPDATE ok, and it restarts, or UPDATE failed
//   avoid <1-13>    the Wi-Fi channel in use beside it, whose part of the band Bluetooth then leaves alone; 0: none
//   pool <2-53>     how finely the sound is packed for the air: 53 is about 330 kbit/s, 15 about 120, 10 about 90
//   stop, disconnect, forget [addr], off, status, baud <rate> (USB only)
// A packet: 0x01, length (2 bytes, low first, at most 1024), sum of the bytes (1), the bytes. For a sound, at most ROOM bytes may be on
// the way; for an update one packet, as the chip is deaf while it writes its flash.
#include <Arduino.h>
#include <Update.h>
#include <driver/gpio.h>
#include <esp_a2dp_api.h>
#include <esp_a2dp_legacy_api.h>
#include <esp_avrc_api.h>
#include <esp_bt.h>
#include <esp_bt_device.h>
#include <esp_bt_main.h>
#include <esp_gap_bt_api.h>
#include <esp_sleep.h>

// Without this the framework gives the Bluetooth memory away at the start.
extern "C" bool btClassicInUse(void) { return true; }

constexpr int DAC_MUTE = 32;                    // low keeps the headphone output silent; this chip doesn't use it
constexpr int RATE = 44100;
constexpr int LINK_RX = 18, LINK_TX = 23, LINK_BAUD = 2000000;  // to the main chip
constexpr int VERSION = 6;
constexpr size_t ROOM = 48 * 1024;              // sound waiting to be played
constexpr uint32_t IDLE_MS = 60000;             // with nothing connected and no command for this long, Bluetooth goes off and the chip sleeps

enum State { OFF, IDLE, CONNECTING, CONNECTED };
volatile State state = OFF;
volatile bool scanning = false, streaming = false, startWanted = false, volumeWorks = false, remoteUp = false;
volatile bool playDone = false;
esp_bd_addr_t peer = {};
uint32_t lastCommand = 0;

// ---- lines out: from several tasks, so each goes out whole
SemaphoreHandle_t outLock;
void say(const char *format, ...) {
  char text[200];
  va_list args;
  va_start(args, format);
  vsnprintf(text, sizeof text, format, args);
  va_end(args);
  xSemaphoreTake(outLock, portMAX_DELAY);
  Serial.println(text);
  Serial1.println(text);
  xSemaphoreGive(outLock);
}
const char *addressText(const uint8_t *a) {
  static char text[18];
  snprintf(text, sizeof text, "%02x:%02x:%02x:%02x:%02x:%02x", a[0], a[1], a[2], a[3], a[4], a[5]);
  return text;
}

// ---- the sound: notes one after the other, each with a soft start and end
struct Note { float hz; float seconds; };
Note notes[4];
volatile int noteCount = 0;
volatile uint32_t asked = 0, gaps = 0;          // samples the speaker's stream has taken; times it came late for more
volatile uint32_t lastAsk = 0;
int noteNow = 0;
uint32_t noteAt = 0;
float phase = 0;

// Sound from the main chip: a ring of bytes, written by the loop and read by the speaker's stream.
uint8_t *ring = nullptr;
volatile uint32_t ringIn = 0, ringOut = 0;      // bytes ever written and read
volatile bool soundOpen = false, soundEnding = false, soundRuns = false;
volatile int soundRate = 16000, soundChannels = 1;
volatile uint32_t shortages = 0;
volatile bool alarmOn = false;
float soundAt = 1;                              // between the last two samples taken
int16_t before[2] = {}, after[2] = {};
bool ringTake() {
  const uint32_t size = 2 * soundChannels;
  if (ringIn - ringOut < size) return false;
  for (int c = 0; c < 2; c++) before[c] = after[c];
  for (int c = 0; c < soundChannels; c++) {
    const uint32_t at = (ringOut + 2 * c) % ROOM;
    after[c] = (int16_t)(ring[at] | ring[(at + 1) % ROOM] << 8);
  }
  if (soundChannels == 1) after[1] = after[0];
  ringOut = ringOut + size;
  return true;
}
void fillSound(int16_t *out, int frames) {
  const uint32_t second = soundRate * soundChannels * 2, waiting = ringIn - ringOut;
  if (!soundRuns && (soundEnding || waiting >= min<uint32_t>(second / 5, ROOM / 2))) soundRuns = true;  // some in hand first
  const float step = (float)soundRate / RATE;
  for (int i = 0; i < frames; i++) {
    if (soundRuns) {
      soundAt += step;
      while (soundAt >= 1) {
        if (!ringTake()) {
          soundRuns = false, soundAt = 1;
          for (int c = 0; c < 2; c++) before[c] = after[c] = 0;
          if (soundEnding) soundOpen = soundEnding = false, playDone = true;
          else shortages = shortages + 1;
          break;
        }
        soundAt -= 1;
      }
    }
    for (int c = 0; c < 2; c++) out[2 * i + c] = soundRuns ? before[c] + (after[c] - before[c]) * soundAt : 0;
  }
}

constexpr int FADE = RATE / 25;
volatile int fadeLeft = 0;     // frames until a sound that is cut short is silent
volatile uint32_t cutAt = 0;   // then the stream ends, once the speaker has played that
int32_t fill(uint8_t *data, int32_t length) {
  if (!data || length <= 0) return 0;           // the stream is being emptied
  const uint32_t now = millis();
  if (lastAsk && now - lastAsk > 100) gaps = gaps + 1;
  lastAsk = now;
  int16_t *out = (int16_t *)data;
  const int frames = length / 4;
  if (soundOpen) {
    fillSound(out, frames);
    if (fadeLeft) {
      int left = fadeLeft;
      for (int i = 0; i < frames; i++) {
        for (int c = 0; c < 2; c++) out[2 * i + c] = out[2 * i + c] * left / FADE;
        if (left) left--;
      }
      fadeLeft = left;
      if (!left) soundOpen = soundEnding = false;
    }
    asked = asked + frames;
    return length;
  }
  for (int i = 0; i < frames; i++) {
    int16_t value = 0;
    if (noteNow < noteCount) {
      const Note &n = notes[noteNow];
      const uint32_t total = n.seconds * RATE, edge = RATE / 50;
      float level = 0.15f;
      if (noteAt < edge) level *= (float)noteAt / edge;
      if (total - noteAt < edge) level *= (float)(total - noteAt) / edge;
      value = 32767 * level * sinf(phase);
      phase += 2 * PI * n.hz / RATE;
      if (phase > 2 * PI) phase -= 2 * PI;
      if (++noteAt >= total) {
        noteAt = 0, phase = 0;
        if (++noteNow >= noteCount) alarmOn ? (void)(noteNow = 0) : (void)(playDone = true);
      }
    }
    out[2 * i] = out[2 * i + 1] = value;
  }
  asked = asked + frames;
  return length;
}
void streamOn() {
  if (!streaming) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);  // its answer starts the stream
}
void play(std::initializer_list<Note> list) {
  if (state != CONNECTED) return say("ERROR not connected");
  noteCount = 0, alarmOn = false, soundOpen = soundEnding = false;
  int n = 0;
  for (const Note &note : list) notes[n++] = note;
  noteNow = 0, noteAt = 0, phase = 0, playDone = false, asked = 0, gaps = 0, lastAsk = 0;
  cutAt = 0, fadeLeft = 0;
  noteCount = n;
  say("PLAY start");
  streamOn();
}
bool soundBegin(int rate, int channels) {
  cutAt = 0, fadeLeft = 0;
  if (state != CONNECTED) { say("ERROR not connected"); return false; }
  if (rate < 8000 || rate > 48000 || channels < 1 || channels > 2) { say("ERROR sound"); return false; }
  soundOpen = false, noteCount = 0, alarmOn = false, playDone = false;
  delay(5);                                     // the stream is done with the last one
  if (!ring) ring = (uint8_t *)malloc(ROOM);
  if (!ring) { say("ERROR no memory for sound"); return false; }
  ringIn = ringOut = 0, soundRate = rate, soundChannels = channels, soundEnding = soundRuns = false, soundAt = 1, shortages = 0, asked = 0, gaps = 0, lastAsk = 0;
  for (int c = 0; c < 2; c++) before[c] = after[c] = 0;
  soundOpen = true;
  say("PLAY start");
  streamOn();
  return true;
}

// ---- what Bluetooth reports
struct Found { esp_bd_addr_t address; char name[64]; int signal; };
Found found[20];
int foundCount = 0;

void onGap(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *p) {
  if (event == ESP_BT_GAP_DISC_RES_EVT) {
    uint32_t kind = 0;
    int signal = -127;
    char name[64] = "";
    for (int i = 0; i < p->disc_res.num_prop; i++) {
      const esp_bt_gap_dev_prop_t &prop = p->disc_res.prop[i];
      if (prop.type == ESP_BT_GAP_DEV_PROP_COD) kind = *(uint32_t *)prop.val;
      if (prop.type == ESP_BT_GAP_DEV_PROP_RSSI) signal = *(int8_t *)prop.val;
      if (prop.type == ESP_BT_GAP_DEV_PROP_BDNAME) snprintf(name, sizeof name, "%.*s", prop.len, (const char *)prop.val);
      if (prop.type == ESP_BT_GAP_DEV_PROP_EIR && !name[0]) {
        uint8_t length = 0;
        uint8_t *text = esp_bt_gap_resolve_eir_data((uint8_t *)prop.val, ESP_BT_EIR_TYPE_CMPL_LOCAL_NAME, &length);
        if (!text) text = esp_bt_gap_resolve_eir_data((uint8_t *)prop.val, ESP_BT_EIR_TYPE_SHORT_LOCAL_NAME, &length);
        if (text) snprintf(name, sizeof name, "%.*s", length, (const char *)text);
      }
    }
    // Only things that play sound: headphones, speakers, car kits.
    if (!esp_bt_gap_is_valid_cod(kind) || esp_bt_gap_get_cod_major_dev(kind) != ESP_BT_COD_MAJOR_DEV_AV) return;
    int at = 0;
    while (at < foundCount && memcmp(found[at].address, p->disc_res.bda, 6)) at++;
    if (at == foundCount) {
      if (foundCount == 20) return;
      memcpy(found[foundCount++].address, p->disc_res.bda, 6);
      found[at].name[0] = 0;
    } else if (!name[0] || found[at].name[0]) {
      return;                                   // seen before, and no name to add
    }
    strcpy(found[at].name, name);
    found[at].signal = signal;
    say("SPEAKER %s %d %s", addressText(p->disc_res.bda), signal, name[0] ? name : "(no name yet)");
  } else if (event == ESP_BT_GAP_DISC_STATE_CHANGED_EVT) {
    scanning = p->disc_st_chg.state == ESP_BT_GAP_DISCOVERY_STARTED;
    if (!scanning) say("SCAN done %d", foundCount);
  } else if (event == ESP_BT_GAP_AUTH_CMPL_EVT) {
    say("PAIR %s", p->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS ? "ok" : "failed");
  } else if (event == ESP_BT_GAP_PIN_REQ_EVT) {  // older speakers: always 0000
    esp_bt_pin_code_t pin = {'0', '0', '0', '0'};
    esp_bt_gap_pin_reply(p->pin_req.bda, !memcmp(p->pin_req.bda, peer, 6), 4, pin);
  } else if (event == ESP_BT_GAP_CFM_REQ_EVT) {  // only the speaker that was chosen
    esp_bt_gap_ssp_confirm_reply(p->cfm_req.bda, !memcmp(p->cfm_req.bda, peer, 6));
  }
}

void onAudio(esp_a2d_cb_event_t event, esp_a2d_cb_param_t *p) {
  if (event == ESP_A2D_CONNECTION_STATE_EVT) {
    if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_CONNECTED) {
      state = CONNECTED;
      say("STATE connected %s", addressText(p->conn_stat.remote_bda));
    } else if (p->conn_stat.state == ESP_A2D_CONNECTION_STATE_DISCONNECTED) {
      state = IDLE, streaming = false, noteCount = 0, alarmOn = false, soundOpen = soundEnding = false;
      say("STATE idle (%s)", p->conn_stat.disc_rsn == ESP_A2D_DISC_RSN_NORMAL ? "closed" : "lost or refused");
    }
  } else if (event == ESP_A2D_AUDIO_STATE_EVT) {
    streaming = p->audio_stat.state == ESP_A2D_AUDIO_STATE_STARTED;
    say("STREAM %s", streaming ? "on" : "off");
  } else if (event == ESP_A2D_MEDIA_CTRL_ACK_EVT) {
    const bool good = p->media_ctrl_stat.status == ESP_A2D_MEDIA_CTRL_ACK_SUCCESS;
    if (p->media_ctrl_stat.cmd == ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY && good) startWanted = true;
    else if (!good) say("ERROR stream command %d refused (%d)", p->media_ctrl_stat.cmd, p->media_ctrl_stat.status);
  } else if (event == ESP_A2D_REPORT_SNK_DELAY_VALUE_EVT) {
    say("DELAY %d.%d ms", p->a2d_report_delay_value_stat.delay_value / 10, p->a2d_report_delay_value_stat.delay_value % 10);
  }
}

void onRemote(esp_avrc_ct_cb_event_t event, esp_avrc_ct_cb_param_t *p) {
  if (event == ESP_AVRC_CT_CONNECTION_STATE_EVT) {
    remoteUp = p->conn_stat.connected;
    say("REMOTE %s", remoteUp ? "on" : "off");
  } else if (event == ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT) {
    volumeWorks = true;
    say("VOLUME %d", (p->set_volume_rsp.volume * 100 + 63) / 127);
  }
}

// The library always packs the sound as finely as the speaker allows. Its encoder reads the figure for every frame, and every frame tells the
// speaker its own, so a lower one only has to be put there: less to send, and more time to send again what got lost.
int pool = 15;
int poolMost = 53;                              // what the speaker takes
int16_t *encoder = nullptr;                     // SBC_ENC_PARAMS: seven 16-bit numbers first, the last of them is the bitpool
extern "C" void __real_SBC_Encoder_Init(int16_t *params);
extern "C" void __wrap_SBC_Encoder_Init(int16_t *params) {
  __real_SBC_Encoder_Init(params);
  encoder = params, poolMost = params[6];
  if (params[6] > pool) params[6] = pool;
}

int avoided = 0;
void avoid() {                                  // 79 channels of 1 MHz from 2402; a Wi-Fi one is about 20 wide
  if (state == OFF) return;
  esp_bt_gap_afh_channels use;
  memset(use, 0xff, sizeof use);
  use[9] = 0x7f;
  const int middle = 2412 + 5 * (avoided - 1) - 2402;
  if (avoided)
    for (int c = max(middle - 11, 0); c <= min(middle + 11, 78); c++) use[c / 8] &= ~(1 << c % 8);
  const esp_err_t e = esp_bt_gap_set_afh_channels(use);
  say("AVOID %d %s", avoided, esp_err_to_name(e));
}

// ---- Bluetooth on and off
bool bluetoothOn() {
  if (state != OFF) return true;
  esp_err_t e = ESP_OK;
  if (!btStartMode(BT_MODE_CLASSIC_BT)) { say("ERROR radio did not start"); return false; }
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_UNINITIALIZED) e = esp_bluedroid_init();
  if (e == ESP_OK) e = esp_bluedroid_enable();
  if (esp_bredr_tx_power_set(ESP_PWR_LVL_N0, ESP_PWR_LVL_P9) != ESP_OK) say("ERROR power");  // all it has: Wi-Fi is sent right beside it
  if (e != ESP_OK) { say("ERROR Bluetooth did not start: %s", esp_err_to_name(e)); return false; }
  esp_bt_gap_set_device_name("Desk Knob Sound");
  esp_bt_gap_register_callback(onGap);
  esp_bt_io_cap_t none = ESP_BT_IO_CAP_NONE;
  esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &none, sizeof none);
  esp_avrc_ct_register_callback(onRemote);
  esp_avrc_ct_init();                           // before the audio part, or it isn't offered to the speaker
  esp_a2d_register_callback(onAudio);
  esp_a2d_source_register_data_callback(fill);
  e = esp_a2d_source_init();
  if (e != ESP_OK) { say("ERROR audio did not start: %s", esp_err_to_name(e)); return false; }
  esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);  // nobody can find it or connect to it
  delay(300);
  state = IDLE;
  if (avoided) avoid();
  return true;
}
void bluetoothOff() {
  if (state == OFF) return;
  if (scanning) esp_bt_gap_cancel_discovery();
  if (state != IDLE) esp_a2d_source_disconnect(peer);
  delay(500);
  esp_a2d_source_deinit();
  esp_avrc_ct_deinit();
  delay(200);
  esp_bluedroid_disable();
  esp_bluedroid_deinit();
  btStop();
  state = OFF, streaming = false;
  free(ring), ring = nullptr;
  say("STATE off");
}

// ---- commands
unsigned damaged = 0;
size_t updateSize = 0, updateDone = 0;
bool bulk(const uint8_t *data, size_t length, bool good) {  // a packet arrived
  if (updateSize) {
    if (!good || Update.write((uint8_t *)data, length) != length) {
      say("UPDATE failed: %s", good ? Update.errorString() : "damaged on the way");
      Update.abort(), updateSize = 0;
      return false;
    }
    updateDone += length;
    say("TAKEN %u", (unsigned)updateDone);
    if (updateDone >= updateSize) {
      const bool ok = Update.end(true);
      updateSize = 0;
      say(ok ? "UPDATE ok" : "UPDATE failed: %s", Update.errorString());
      if (ok) delay(200), ESP.restart();
    }
  } else if (soundOpen && ring) {
    if (!good) damaged++, memset((uint8_t *)data, 0, length);  // a moment of silence, and the count stays right
    if (ringIn - ringOut + length > ROOM) return false;
    const size_t at = ringIn % ROOM, first = min(length, ROOM - at);
    memcpy(ring + at, data, first);
    memcpy(ring, data + first, length - first);
    ringIn = ringIn + length;
  }
  return true;
}
void command(char *line, bool usb) {
  lastCommand = millis();
  char *rest = strchr(line, ' ');
  if (rest) *rest++ = 0;
  const auto is = [&](const char *word) { return !strcmp(line, word); };
  if (is("hello")) {
    say("HELLO %d", VERSION);
  } else if (is("sound") && rest) {
    int rate = 0, channels = 1;
    sscanf(rest, "%d %d", &rate, &channels);
    damaged = 0;
    soundBegin(rate, channels);
  } else if (is("end")) {
    if (soundOpen) soundEnding = true;
  } else if (is("alarm")) {
    play({{659.3f, 0.2f}, {784.0f, 0.2f}, {1046.5f, 0.5f}, {0, 0.9f}});
    if (state == CONNECTED) alarmOn = true;
  } else if (is("update") && rest) {
    bluetoothOff();
    updateDone = 0, updateSize = atoi(rest);
    if (!Update.begin(updateSize)) say("UPDATE failed: %s", Update.errorString()), updateSize = 0;
    else say("UPDATE start");
  } else if (is("baud") && rest && usb) {
    say("BAUD");
    Serial.flush();
    Serial.updateBaudRate(atoi(rest));
  } else if (is("scan")) {
    if (!bluetoothOn()) return;
    if (scanning) return say("ERROR already looking");
    foundCount = 0;
    say("SCAN start");
    esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0);  // 8 x 1.28 s
  } else if (is("connect") && rest) {
    unsigned b[6];
    if (sscanf(rest, "%x:%x:%x:%x:%x:%x", b, b + 1, b + 2, b + 3, b + 4, b + 5) != 6) return say("ERROR address");
    if (!bluetoothOn()) return;
    if (state == CONNECTED) {                   // the main chip has restarted, and doesn't know
      for (int i = 0; i < 6; i++)
        if (peer[i] != b[i]) return say("ERROR busy");
      say("STATE connected %s", addressText(peer));
      if (remoteUp) say("REMOTE on");
      return;
    }
    if (state != IDLE) return say("ERROR busy");
    if (scanning) {
      esp_bt_gap_cancel_discovery();
      for (int i = 0; i < 50 && scanning; i++) delay(50);
    }
    for (int i = 0; i < 6; i++) peer[i] = b[i];
    state = CONNECTING;
    say("STATE connecting %s", addressText(peer));
    const esp_err_t e = esp_a2d_source_connect(peer);
    if (e != ESP_OK) state = IDLE, say("ERROR connect: %s", esp_err_to_name(e));
  } else if (is("chime")) {
    play({{659.3f, 0.25f}, {784.0f, 0.25f}, {1046.5f, 0.6f}});
  } else if (is("tone")) {
    play({{440, constrain(rest ? (float)atof(rest) : 3.0f, 0.2f, 60.0f)}});
  } else if (is("avoid") && rest) {
    avoided = constrain(atoi(rest), 0, 13);
    avoid();
  } else if (is("pool") && rest) {
    pool = constrain(atoi(rest), 2, 53);
    if (encoder && state == CONNECTED) encoder[6] = min(pool, poolMost);
    say("POOL %d", encoder ? encoder[6] : pool);
  } else if (is("volume") && rest) {
    if (state != CONNECTED) return say("ERROR not connected");
    esp_avrc_ct_send_set_absolute_volume_cmd(1, constrain(atoi(rest), 0, 100) * 127 / 100);
  } else if (is("stop")) {
    noteCount = 0, alarmOn = false;
    if (soundOpen && soundRuns && streaming) fadeLeft = FADE;
    else soundOpen = soundEnding = false;
    cutAt = millis() | 1;
  } else if (is("disconnect")) {
    if (state == CONNECTED || state == CONNECTING) esp_a2d_source_disconnect(peer);
  } else if (is("forget")) {
    if (!bluetoothOn()) return;
    esp_bd_addr_t list[10];
    int n = 10;
    if (esp_bt_gap_get_bond_device_list(&n, list) != ESP_OK) n = 0;
    int gone = 0;
    for (int i = 0; i < n; i++)
      if (!rest || !strcasecmp(rest, addressText(list[i]))) esp_bt_gap_remove_bond_device(list[i]), gone++;
    say("FORGOT %d", gone);
  } else if (is("off")) {
    bluetoothOff();
  } else if (is("status")) {
    const char *names[] = {"off", "idle", "connecting", "connected"};
    say("STATUS %s%s, %u samples, %u gaps, %u shortages, %u damaged, volume control %s, free memory %u (least %u)", names[state], streaming ? " playing" : "", (unsigned)asked,
        (unsigned)gaps, (unsigned)shortages, damaged, volumeWorks ? "yes" : "not seen", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
  } else if (line[0]) {
    say("ERROR unknown: %s", line);
  }
}

void setup() {
  pinMode(DAC_MUTE, OUTPUT);
  digitalWrite(DAC_MUTE, LOW);
  outLock = xSemaphoreCreateMutex();
  Serial.setRxBufferSize(8192);
  Serial.begin(115200);
  Serial1.setRxBufferSize(8192);
  Serial1.begin(LINK_BAUD, SERIAL_8N1, LINK_RX, LINK_TX);
  gpio_pullup_en((gpio_num_t)LINK_RX);          // quiet while the main chip sleeps or restarts
  say("READY desk-knob speaker %d", VERSION);
  lastCommand = millis();
}

struct Port {                                   // what has arrived on one of the two lines
  HardwareSerial &serial;
  bool usb;
  char line[80];
  int length = 0;
  uint8_t packet[1024];
  int packetAt = -1;                            // -1: not in a packet; 0 to 2: its head
  int packetLength = 0;
  uint8_t sum = 0, sumSaid = 0;
  uint32_t lastMs = 0;
  void read() {
    if (packetAt >= 0 && millis() - lastMs > 200) packetAt = -1, length = 0;  // the rest never came
    int most = 4096;
    while (serial.available() && most > 0) {
      lastMs = millis();
      if (packetAt >= 3) {
        const int got = serial.read(packet + packetAt - 3, min(serial.available(), packetLength - (packetAt - 3)));
        for (int i = 0; i < got; i++) sum += packet[packetAt - 3 + i];
        packetAt += got, most -= got;
        if (packetAt - 3 == packetLength) {
          lastCommand = millis();
          bulk(packet, packetLength, sum == sumSaid);
          packetAt = -1;
        }
        continue;
      }
      const uint8_t c = serial.read();
      most--;
      if (packetAt == 0) packetLength = c, packetAt = 1;
      else if (packetAt == 1) packetLength |= c << 8, packetAt = packetLength > 0 && packetLength <= (int)sizeof packet ? 2 : -1;
      else if (packetAt == 2) sumSaid = c, sum = 0, packetAt = 3;
      else if (c == 1 && !length) packetAt = 0;
      else if (c == '\n' || c == '\r') {
        line[length] = 0;
        if (length) command(line, usb);
        length = 0;
      } else if (c >= ' ' && length < (int)sizeof line - 1) line[length++] = c;
    }
  }
};
Port usbPort{Serial, true}, linkPort{Serial1, false};

void wakeOn(gpio_num_t pin, bool on) {          // low is the start of a character
  if (on) gpio_wakeup_enable(pin, GPIO_INTR_LOW_LEVEL);
  else gpio_wakeup_disable(pin), gpio_set_intr_type(pin, GPIO_INTR_DISABLE);
}

void loop() {
  usbPort.read();
  linkPort.read();
  static uint32_t takenSaid = 0, takenMs = 0;
  if (soundOpen && ringOut != takenSaid && millis() - takenMs > 30) {
    takenSaid = ringOut, takenMs = millis();
    say("TAKEN %u", (unsigned)takenSaid);
  }
  if (startWanted) {
    startWanted = false;
    esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
  }
  if (cutAt && millis() - cutAt > 400) {
    cutAt = 0, fadeLeft = 0, soundOpen = soundEnding = false;
    if (streaming) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
  }
  static uint32_t doneAt = 0;
  if (playDone) {
    playDone = false;
    doneAt = millis();
  }
  if (doneAt && millis() - doneAt > 700) {      // the speaker still has some of the sound to play
    doneAt = 0;
    say("PLAY done, %u samples, %u gaps, %u shortages, %u damaged", (unsigned)asked, (unsigned)gaps, (unsigned)shortages, damaged);
    if (!soundOpen && !alarmOn && noteNow >= noteCount && streaming) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
  }
  if ((state == OFF || state == IDLE) && !scanning && millis() - lastCommand > IDLE_MS) {
    bluetoothOff();
    say("SLEEP");
    Serial.flush();
    Serial1.flush();
    // Any character on either line wakes it; that first line is lost.
    wakeOn(GPIO_NUM_3, true), wakeOn((gpio_num_t)LINK_RX, true);
    esp_sleep_enable_gpio_wakeup();
    esp_light_sleep_start();
    wakeOn(GPIO_NUM_3, false), wakeOn((gpio_num_t)LINK_RX, false);
    lastCommand = millis();
    usbPort.length = linkPort.length = 0;
    say("AWAKE");
  }
  if (!Serial1.available()) delay(2);
}
