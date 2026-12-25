// The board's second chip (ESP32-U4WDH): connects to a Bluetooth speaker and plays to it. It only does what it is told, one line per
// command, and answers in lines; Bluetooth is off until it is needed.
//   scan            look for speakers for 10 s        -> SPEAKER <address> <signal dBm> <name>, then SCAN done <count>
//   connect <addr>  pair if needed, and connect       -> STATE connecting | connected | off
//   chime           three soft notes                  -> PLAY start, PLAY done
//   tone <seconds>  a steady note, to listen for gaps
//   volume <0-100>  the speaker's own volume          -> VOLUME <0-100> when it confirms
//   stop, disconnect, forget, off, status
#include <Arduino.h>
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
constexpr uint32_t IDLE_MS = 120000;            // with nothing connected and no command for this long, Bluetooth goes off and the chip sleeps

enum State { OFF, IDLE, CONNECTING, CONNECTED };
volatile State state = OFF;
volatile bool scanning = false, streaming = false, startWanted = false, volumeWorks = false;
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

int32_t fill(uint8_t *data, int32_t length) {
  if (!data || length <= 0) return 0;           // the stream is being emptied
  const uint32_t now = millis();
  if (lastAsk && now - lastAsk > 100) gaps = gaps + 1;
  lastAsk = now;
  int16_t *out = (int16_t *)data;
  const int frames = length / 4;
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
        if (++noteNow >= noteCount) playDone = true;
      }
    }
    out[2 * i] = out[2 * i + 1] = value;
  }
  asked = asked + frames;
  return length;
}
void play(std::initializer_list<Note> list) {
  if (state != CONNECTED) return say("ERROR not connected");
  noteCount = 0;
  int n = 0;
  for (const Note &note : list) notes[n++] = note;
  noteNow = 0, noteAt = 0, phase = 0, playDone = false, asked = 0, gaps = 0, lastAsk = 0;
  noteCount = n;
  say("PLAY start");
  if (!streaming) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_CHECK_SRC_RDY);  // its answer starts the stream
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
      state = IDLE, streaming = false, noteCount = 0;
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
    say("REMOTE %s", p->conn_stat.connected ? "on" : "off");
  } else if (event == ESP_AVRC_CT_SET_ABSOLUTE_VOLUME_RSP_EVT) {
    volumeWorks = true;
    say("VOLUME %d", (p->set_volume_rsp.volume * 100 + 63) / 127);
  }
}

// ---- Bluetooth on and off
bool bluetoothOn() {
  if (state != OFF) return true;
  esp_err_t e = ESP_OK;
  if (!btStartMode(BT_MODE_CLASSIC_BT)) { say("ERROR radio did not start"); return false; }
  if (esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_UNINITIALIZED) e = esp_bluedroid_init();
  if (e == ESP_OK) e = esp_bluedroid_enable();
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
  say("STATE off");
}

// ---- commands
void command(char *line) {
  lastCommand = millis();
  char *rest = strchr(line, ' ');
  if (rest) *rest++ = 0;
  const auto is = [&](const char *word) { return !strcmp(line, word); };
  if (is("scan")) {
    if (!bluetoothOn()) return;
    if (scanning) return say("ERROR already looking");
    foundCount = 0;
    say("SCAN start");
    esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 8, 0);  // 8 x 1.28 s
  } else if (is("connect") && rest) {
    unsigned b[6];
    if (sscanf(rest, "%x:%x:%x:%x:%x:%x", b, b + 1, b + 2, b + 3, b + 4, b + 5) != 6) return say("ERROR address");
    if (!bluetoothOn()) return;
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
  } else if (is("volume") && rest) {
    if (state != CONNECTED) return say("ERROR not connected");
    esp_avrc_ct_send_set_absolute_volume_cmd(1, constrain(atoi(rest), 0, 100) * 127 / 100);
  } else if (is("stop")) {
    noteCount = 0;
    if (streaming) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
  } else if (is("disconnect")) {
    if (state == CONNECTED || state == CONNECTING) esp_a2d_source_disconnect(peer);
  } else if (is("forget")) {
    if (!bluetoothOn()) return;
    esp_bd_addr_t list[10];
    int n = 10;
    if (esp_bt_gap_get_bond_device_list(&n, list) != ESP_OK) n = 0;
    for (int i = 0; i < n; i++) esp_bt_gap_remove_bond_device(list[i]);
    say("FORGOT %d", n);
  } else if (is("off")) {
    bluetoothOff();
  } else if (is("status")) {
    const char *names[] = {"off", "idle", "connecting", "connected"};
    say("STATUS %s%s, %u samples, %u gaps, volume control %s, free memory %u (least %u)", names[state], streaming ? " playing" : "", (unsigned)asked,
        (unsigned)gaps, volumeWorks ? "yes" : "not seen", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
  } else if (line[0]) {
    say("ERROR unknown: %s", line);
  }
}

void setup() {
  pinMode(DAC_MUTE, OUTPUT);
  digitalWrite(DAC_MUTE, LOW);
  outLock = xSemaphoreCreateMutex();
  Serial.begin(115200);
  say("READY desk-knob speaker 1");
  lastCommand = millis();
}

void loop() {
  static char line[80];
  static int length = 0;
  while (Serial.available()) {
    const char c = Serial.read();
    if (c == '\n' || c == '\r') {
      line[length] = 0;
      if (length) command(line);
      length = 0;
    } else if (length < (int)sizeof line - 1) {
      line[length++] = c;
    }
  }
  if (startWanted) {
    startWanted = false;
    esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_START);
  }
  static uint32_t doneAt = 0;
  if (playDone) {
    playDone = false;
    doneAt = millis();
  }
  if (doneAt && millis() - doneAt > 700) {      // the speaker still has some of the sound to play
    doneAt = 0;
    say("PLAY done, %u samples, %u gaps", (unsigned)asked, (unsigned)gaps);
    if (noteNow >= noteCount && streaming) esp_a2d_media_ctrl(ESP_A2D_MEDIA_CTRL_SUSPEND);
  }
  if ((state == OFF || state == IDLE) && !scanning && millis() - lastCommand > IDLE_MS) {
    bluetoothOff();
    say("SLEEP");
    Serial.flush();
    // Any character on the serial line wakes it; that first line is lost.
    gpio_wakeup_enable(GPIO_NUM_3, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_light_sleep_start();
    gpio_wakeup_disable(GPIO_NUM_3);
    lastCommand = millis();
    length = 0;
    say("AWAKE");
  }
  delay(5);
}
