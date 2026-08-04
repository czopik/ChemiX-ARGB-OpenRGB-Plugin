#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <ArduinoJson.h>
#include <FastLED.h>
#include <EEPROM.h>

#if __has_include("secrets.h")
#include "secrets.h"
#else
#define WIFI_SSID ""
#define WIFI_PASSWORD ""
#endif

// ---- constants ----

constexpr uint8_t ZONE_COUNT = 5;
constexpr uint8_t MAX_LEDS_PER_ZONE = 100;
constexpr uint8_t DEFAULT_LEDS_PER_ZONE = 26;
constexpr uint8_t DEFAULT_DATA_PINS[ZONE_COUNT] = {0, 4, 2, 14, 12};
constexpr char const *ZONE_NAMES[ZONE_COUNT] = {"Fan1", "Fan2", "Fan3", "Fan4", "TopStrip"};
constexpr uint16_t FRAME_INTERVAL_MS = 20;

// Valid GPIOs for FastLED on ESP8266 & pump PWM
constexpr uint8_t VALID_LED_PINS[] = {0, 2, 4, 5, 12, 13, 14, 15};
constexpr uint8_t VALID_LED_PIN_COUNT = sizeof(VALID_LED_PINS);

// Pump defaults
constexpr uint8_t PUMP_DEFAULT_PWM_PIN = 15;
constexpr uint8_t PUMP_DEFAULT_TACH_PIN = 13;
constexpr uint16_t PUMP_READ_INTERVAL_MS = 1000;

// EEPROM layout (23 bytes):
//   0-4:   ledCount per zone
//   5-9:   dataPin per zone
//   10:    pump pwmPin
//   11:    pump tachPin (255 = disabled)
//   12:    pump mode (0=manual, 1=auto)
//   13:    pump manualSpeed
//   14:    pump minSpeed
//   15:    pump maxSpeed
//   16:    pump enabled
//   17:    magic 0xA5
//   18-22: direction per zone (0=right, 1=left)
//   23:    pump tachSource (0=pump TACH RPM, 1=mobo PWM duty)
constexpr uint8_t EEPROM_SIZE = 24;
constexpr uint8_t EEPROM_MAGIC = 0xA5;
constexpr uint8_t EEPROM_MAGIC_ADDR = 17;

enum class Effect : uint8_t { Off, Solid, Rainbow, Chase, Breathe, Fan, Direct };

// ---- data structures ----

struct Zone {
  CRGB pixels[MAX_LEDS_PER_ZONE];
  Effect effect = Effect::Rainbow;
  CRGB color = CRGB::White;
  uint8_t brightness = 180;
  uint8_t speed = 90;
  uint8_t hue = 0;
  uint8_t ledCount = DEFAULT_LEDS_PER_ZONE;
  bool calibrating = false;
  uint8_t calibrationLed = 0;
  uint8_t dataPin = 0;
  uint8_t direction = 0;   // 0 = right →, 1 = left ←
};

struct Pump {
  bool enabled = true;
  uint8_t pwmPin = PUMP_DEFAULT_PWM_PIN;
  uint8_t tachPin = PUMP_DEFAULT_TACH_PIN;
  uint8_t mode = 0;          // 0 = manual, 1 = auto
  uint8_t tachSource = 0;    // 0 = pump TACH RPM, 1 = mobo PWM duty%
  uint8_t manualSpeed = 128;
  uint8_t minSpeed = 30;
  uint8_t maxSpeed = 255;
  volatile uint16_t rpm = 0;
  volatile uint8_t pwmDuty = 0;       // measured PWM duty 0-100%
  volatile uint32_t tachRiseMicros = 0;
  volatile uint32_t tachHighUs = 0;
  volatile uint32_t tachPeriodUs = 0;
  volatile bool tachValid = false;
  uint32_t lastPumpRead = 0;
};

Zone zones[ZONE_COUNT];
Pump pump;
ESP8266WebServer server(80);
uint32_t lastFrameAt = 0;

// ---- tachometer ISR ----

void IRAM_ATTR tachISR() {
  uint32_t now = micros();
  int state = digitalRead(pump.tachPin);
  if (state == HIGH) {
    pump.tachRiseMicros = now;
  } else {
    uint32_t highUs = now - pump.tachRiseMicros;
    if (highUs > 5 && highUs < 50000) {
      pump.tachHighUs = highUs;
      static uint32_t lastFall = 0;
      uint32_t period = now - lastFall;
      lastFall = now;
      if (period > 10 && period < 100000) {
        pump.tachPeriodUs = period;
        pump.pwmDuty = (highUs * 100) / period;
        pump.tachValid = true;
      }
    }
  }
}

// ---- persistence ----

bool isValidLedPin(uint8_t pin) {
  for (uint8_t i = 0; i < VALID_LED_PIN_COUNT; ++i)
    if (VALID_LED_PINS[i] == pin) return true;
  return false;
}

void loadConfig() {
  EEPROM.begin(EEPROM_SIZE);
  if (EEPROM.read(EEPROM_MAGIC_ADDR) == EEPROM_MAGIC) {
    for (uint8_t i = 0; i < ZONE_COUNT; ++i) {
      uint8_t val = EEPROM.read(i);
      if (val >= 1 && val <= MAX_LEDS_PER_ZONE) zones[i].ledCount = val;
    }
    for (uint8_t i = 0; i < ZONE_COUNT; ++i) {
      uint8_t val = EEPROM.read(5 + i);
      if (isValidLedPin(val)) zones[i].dataPin = val;
    }
    uint8_t pp = EEPROM.read(10); if (pp <= 16) pump.pwmPin = pp;
    uint8_t pt = EEPROM.read(11); if (pt <= 16 || pt == 255) pump.tachPin = pt;
    uint8_t pm = EEPROM.read(12); if (pm <= 1) pump.mode = pm;
    pump.manualSpeed = EEPROM.read(13);
    pump.minSpeed = EEPROM.read(14);
    pump.maxSpeed = EEPROM.read(15);
    pump.enabled = EEPROM.read(16) != 0;
    for (uint8_t i = 0; i < ZONE_COUNT; ++i) {
      uint8_t dir = EEPROM.read(18 + i);
      if (dir <= 1) zones[i].direction = dir;
    }
    uint8_t ts = EEPROM.read(23); if (ts <= 1) pump.tachSource = ts;
  } else {
    for (uint8_t i = 0; i < ZONE_COUNT; ++i) zones[i].dataPin = DEFAULT_DATA_PINS[i];
  }
  EEPROM.end();
}

void saveConfig() {
  EEPROM.begin(EEPROM_SIZE);
  for (uint8_t i = 0; i < ZONE_COUNT; ++i) EEPROM.write(i, zones[i].ledCount);
  for (uint8_t i = 0; i < ZONE_COUNT; ++i) EEPROM.write(5 + i, zones[i].dataPin);
  EEPROM.write(10, pump.pwmPin);
  EEPROM.write(11, pump.tachPin);
  EEPROM.write(12, pump.mode);
  EEPROM.write(13, pump.manualSpeed);
  EEPROM.write(14, pump.minSpeed);
  EEPROM.write(15, pump.maxSpeed);
  EEPROM.write(16, pump.enabled ? 1 : 0);
  for (uint8_t i = 0; i < ZONE_COUNT; ++i) EEPROM.write(18 + i, zones[i].direction);
  EEPROM.write(23, pump.tachSource);
  EEPROM.write(EEPROM_MAGIC_ADDR, EEPROM_MAGIC);
  EEPROM.commit();
  EEPROM.end();
}

// ---- FastLED pin dispatcher ----

void addStrip(uint8_t zoneIndex) {
  uint8_t pin = zones[zoneIndex].dataPin;
  switch (pin) {
    case 0:  FastLED.addLeds<WS2812B, 0, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    case 2:  FastLED.addLeds<WS2812B, 2, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    case 4:  FastLED.addLeds<WS2812B, 4, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    case 5:  FastLED.addLeds<WS2812B, 5, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    case 12: FastLED.addLeds<WS2812B, 12, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    case 13: FastLED.addLeds<WS2812B, 13, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    case 14: FastLED.addLeds<WS2812B, 14, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    case 15: FastLED.addLeds<WS2812B, 15, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
    default: FastLED.addLeds<WS2812B, 0, GRB>(zones[zoneIndex].pixels, MAX_LEDS_PER_ZONE); break;
  }
}

// ---- effect helpers ----

char const *effectName(Effect effect) {
  switch (effect) {
    case Effect::Off: return "off";
    case Effect::Solid: return "solid";
    case Effect::Rainbow: return "rainbow";
    case Effect::Chase: return "chase";
    case Effect::Breathe: return "breathe";
    case Effect::Fan: return "fan";
    case Effect::Direct: return "direct";
  }
  return "solid";
}

bool parseEffect(String const &name, Effect &effect) {
  if (name == "off") effect = Effect::Off;
  else if (name == "solid") effect = Effect::Solid;
  else if (name == "rainbow") effect = Effect::Rainbow;
  else if (name == "chase") effect = Effect::Chase;
  else if (name == "breathe") effect = Effect::Breathe;
  else if (name == "fan") effect = Effect::Fan;
  else if (name == "direct") effect = Effect::Direct;
  else return false;
  return true;
}

bool parseColor(char const *value, CRGB &color) {
  if (value == nullptr || strlen(value) != 7 || value[0] != '#') return false;
  char *end = nullptr;
  uint32_t raw = strtoul(value + 1, &end, 16);
  if (*end != '\0') return false;
  color = CRGB((raw >> 16) & 0xff, (raw >> 8) & 0xff, raw & 0xff);
  return true;
}

// ---- rendering ----

void renderZone(Zone &zone, uint32_t now) {
  uint8_t count = zone.ledCount;
  bool rev = zone.direction == 1;
  if (zone.calibrating) {
    fill_solid(zone.pixels, MAX_LEDS_PER_ZONE, CRGB::Black);
    if (zone.calibrationLed < count)
      zone.pixels[zone.calibrationLed] = CRGB(255, 200, 100);
    return;
  }
  uint8_t phase = (now / max<uint8_t>(1, 260 - zone.speed)) & 0xff;
  switch (zone.effect) {
    case Effect::Off:
      fill_solid(zone.pixels, MAX_LEDS_PER_ZONE, CRGB::Black);
      break;
    case Effect::Solid:
      fill_solid(zone.pixels, count, zone.color);
      fill_solid(zone.pixels + count, MAX_LEDS_PER_ZONE - count, CRGB::Black);
      break;
    case Effect::Rainbow:
      if (rev)
        fill_rainbow(zone.pixels, count, zone.hue - phase, -255 / count);
      else
        fill_rainbow(zone.pixels, count, zone.hue + phase, 255 / count);
      fill_solid(zone.pixels + count, MAX_LEDS_PER_ZONE - count, CRGB::Black);
      break;
    case Effect::Chase: {
      fill_solid(zone.pixels, MAX_LEDS_PER_ZONE, CRGB::Black);
      uint8_t pos = (phase / 8) % count;
      if (rev) pos = count - 1 - pos;
      zone.pixels[pos] = zone.color;
      break;
    }
    case Effect::Breathe: {
      uint8_t level = beatsin8(max<uint8_t>(1, zone.speed / 12), 8, zone.brightness);
      CRGB color = zone.color;
      color.nscale8_video(level);
      fill_solid(zone.pixels, count, color);
      fill_solid(zone.pixels + count, MAX_LEDS_PER_ZONE - count, CRGB::Black);
      break;
    }
    case Effect::Fan:
      for (uint8_t i = 0; i < count; ++i) {
        uint8_t idx = rev ? count - 1 - i : i;
        uint8_t wave = sin8(idx * (256 / count) + phase);
        CRGB color = zone.color;
        color.nscale8_video(wave);
        zone.pixels[i] = color;
      }
      fill_solid(zone.pixels + count, MAX_LEDS_PER_ZONE - count, CRGB::Black);
      break;
    case Effect::Direct:
      break;
  }
}

void updatePump() {
  uint32_t now = millis();
  if (now - pump.lastPumpRead < PUMP_READ_INTERVAL_MS) return;
  pump.lastPumpRead = now;

  // Read tachometer / PWM input
  if (pump.tachPin != 255 && pump.tachValid) {
    noInterrupts();
    uint32_t period = pump.tachPeriodUs;
    uint8_t duty = pump.pwmDuty;
    pump.tachValid = false;
    interrupts();
    if (period > 0) {
      pump.rpm = 60000000UL / period;
      pump.pwmDuty = duty;
    }
  }

  // Pump control
  if (!pump.enabled) {
    analogWrite(pump.pwmPin, 0);
    return;
  }

  uint16_t target = 0;
  if (pump.mode == 1) {
    if (pump.tachSource == 0) {
      // Source: pump TACH RPM -> map RPM to PWM
      if (pump.rpm > 0) {
        int32_t mapped = map(constrain((int32_t)pump.rpm, 800L, 4000L), 800, 4000, pump.minSpeed, pump.maxSpeed);
        target = constrain(mapped, pump.minSpeed, pump.maxSpeed);
      } else {
        target = pump.minSpeed;
      }
    } else {
      // Source: motherboard PWM duty -> mirror to pump
      target = map(pump.pwmDuty, 0, 100, pump.minSpeed, pump.maxSpeed);
      target = constrain(target, pump.minSpeed, pump.maxSpeed);
    }
  } else {
    target = pump.manualSpeed;
  }
  analogWrite(pump.pwmPin, target * 4); // ESP8266 analogWrite: 0-1023
}

void render() {
  uint32_t now = millis();
  if (now - lastFrameAt < FRAME_INTERVAL_MS) return;
  lastFrameAt = now;
  for (auto &zone : zones) renderZone(zone, now);
  FastLED.show();
  updatePump();
}

// ---- API ----

void sendState() {
  JsonDocument doc;
  doc["ip"] = WiFi.localIP().toString();
  JsonArray allZones = doc["zones"].to<JsonArray>();
  for (uint8_t i = 0; i < ZONE_COUNT; ++i) {
    JsonObject item = allZones.add<JsonObject>();
    item["id"] = i;
    item["name"] = ZONE_NAMES[i];
    item["leds"] = zones[i].ledCount;
    item["gpio"] = zones[i].dataPin;
    item["effect"] = effectName(zones[i].effect);
    item["brightness"] = zones[i].brightness;
    item["speed"] = zones[i].speed;
    item["direction"] = zones[i].direction;
    item["calibrating"] = zones[i].calibrating;
    if (zones[i].calibrating) item["calLed"] = zones[i].calibrationLed;
  }
  JsonObject p = doc["pump"].to<JsonObject>();
  p["enabled"] = pump.enabled;
  p["pwmPin"] = pump.pwmPin;
  p["tachPin"] = pump.tachPin;
  p["mode"] = pump.mode;
  p["manualSpeed"] = pump.manualSpeed;
  p["minSpeed"] = pump.minSpeed;
  p["maxSpeed"] = pump.maxSpeed;
  p["tachSource"] = pump.tachSource;
  p["pwmDuty"] = pump.pwmDuty;
  p["rpm"] = pump.rpm;
  String response;
  serializeJson(doc, response);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(200, "application/json", response);
}

void sendJsonError(int status, char const *message) {
  JsonDocument doc;
  doc["error"] = message;
  String response;
  serializeJson(doc, response);
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.send(status, "application/json", response);
}

bool zoneIdFromPath(uint8_t &zoneId) {
  String suffix = server.uri().substring(String("/api/zones/").length());
  int slashPos = suffix.indexOf('/');
  if (slashPos >= 0) suffix = suffix.substring(0, slashPos);
  int value = suffix.toInt();
  if (suffix.length() == 0 || value < 0 || value >= ZONE_COUNT) return false;
  zoneId = static_cast<uint8_t>(value);
  return true;
}

void updateZone() {
  uint8_t zoneId;
  if (!zoneIdFromPath(zoneId)) return sendJsonError(404, "unknown zone");
  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain"))) return sendJsonError(400, "invalid JSON");
  Zone &zone = zones[zoneId];
  if (doc["effect"].is<const char *>()) {
    Effect effect;
    if (!parseEffect(doc["effect"].as<String>(), effect)) return sendJsonError(400, "unknown effect");
    zone.effect = effect;
  }
  if (doc["color"].is<const char *>() && !parseColor(doc["color"], zone.color))
    return sendJsonError(400, "invalid color");
  if (doc["brightness"].is<uint8_t>()) zone.brightness = doc["brightness"];
  if (doc["speed"].is<uint8_t>()) zone.speed = doc["speed"];
  if (doc["leds"].is<uint8_t>()) {
    uint8_t val = doc["leds"];
    if (val < 1 || val > MAX_LEDS_PER_ZONE) return sendJsonError(400, "leds must be 1-100");
    zone.ledCount = val;
    saveConfig();
  }
  if (doc["gpio"].is<uint8_t>()) {
    uint8_t val = doc["gpio"];
    if (!isValidLedPin(val)) return sendJsonError(400, "invalid GPIO pin");
    zone.dataPin = val;
    saveConfig();
  }
  if (doc["direction"].is<uint8_t>()) {
    uint8_t val = doc["direction"];
    if (val <= 1) { zone.direction = val; saveConfig(); }
  }
  sendState();
}

void handleCalibrate() {
  uint8_t zoneId;
  if (!zoneIdFromPath(zoneId)) return sendJsonError(404, "unknown zone");
  JsonDocument req;
  if (deserializeJson(req, server.arg("plain"))) return sendJsonError(400, "invalid JSON");
  Zone &zone = zones[zoneId];
  const char *action = req["action"];
  if (!action) return sendJsonError(400, "action required");

  if (strcmp(action, "start") == 0) {
    zone.calibrating = true;
    zone.calibrationLed = 0;
  } else if (strcmp(action, "stop") == 0) {
    zone.calibrating = false;
  } else if (strcmp(action, "prev") == 0) {
    if (zone.calibrationLed > 0) zone.calibrationLed--;
  } else if (strcmp(action, "next") == 0) {
    if (zone.calibrationLed < zone.ledCount - 1) zone.calibrationLed++;
  } else if (strcmp(action, "set") == 0) {
    if (!req["led"].is<uint8_t>()) return sendJsonError(400, "led number required");
    uint8_t val = req["led"];
    if (val >= zone.ledCount) return sendJsonError(400, "led out of range");
    zone.calibrationLed = val;
  } else {
    return sendJsonError(400, "unknown action");
  }
  sendState();
}

void updatePumpAPI() {
  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain"))) return sendJsonError(400, "invalid JSON");

  if (doc["enabled"].is<bool>()) pump.enabled = doc["enabled"];
  if (doc["pwmPin"].is<uint8_t>()) {
    uint8_t v = doc["pwmPin"];
    if (v <= 16) pump.pwmPin = v;
  }
  if (doc["tachPin"].is<uint8_t>()) {
    uint8_t v = doc["tachPin"];
    if (v <= 16 || v == 255) {
      // Detach old ISR, attach new
      if (pump.tachPin != 255 && pump.tachPin != v)
        detachInterrupt(digitalPinToInterrupt(pump.tachPin));
      pump.tachPin = v;
      if (v != 255)
        attachInterrupt(digitalPinToInterrupt(v), tachISR, CHANGE);
    }
  }
  if (doc["mode"].is<uint8_t>()) {
    uint8_t v = doc["mode"];
    if (v <= 1) pump.mode = v;
  }
  if (doc["manualSpeed"].is<uint8_t>()) pump.manualSpeed = doc["manualSpeed"];
  if (doc["minSpeed"].is<uint8_t>()) pump.minSpeed = doc["minSpeed"];
  if (doc["maxSpeed"].is<uint8_t>()) pump.maxSpeed = doc["maxSpeed"];
  if (doc["tachSource"].is<uint8_t>()) {
    uint8_t v = doc["tachSource"];
    if (v <= 1) pump.tachSource = v;
  }
  saveConfig();
  sendState();
}

void applyFrame() {
  JsonDocument doc;
  if (deserializeJson(doc, server.arg("plain"))) return sendJsonError(400, "invalid JSON");
  if (!doc["zone"].is<uint8_t>() || !doc["pixels"].is<JsonArray>())
    return sendJsonError(400, "zone and pixels are required");
  uint8_t zoneId = doc["zone"];
  if (zoneId >= ZONE_COUNT) return sendJsonError(404, "unknown zone");
  uint8_t count = zones[zoneId].ledCount;
  JsonArray pixels = doc["pixels"].as<JsonArray>();
  if (pixels.size() != count)
    return sendJsonError(400, ("expected exactly " + String(count) + " pixels").c_str());
  for (uint8_t i = 0; i < count; ++i) {
    JsonArray rgb = pixels[i].as<JsonArray>();
    if (rgb.size() != 3) return sendJsonError(400, "each pixel must be [r,g,b]");
    zones[zoneId].pixels[i] = CRGB(rgb[0] | 0, rgb[1] | 0, rgb[2] | 0);
  }
  zones[zoneId].effect = Effect::Direct;
  FastLED.show();
  server.send(204, "text/plain", "");
}

// ---- web panel ----

void setupRoutes() {
  static char const PAGE[] PROGMEM = R"HTML(<!doctype html>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>ChemiX ARGB</title>
<style>
body{font:16px system-ui;background:#111;color:#eee;max-width:820px;margin:auto;padding:18px}
h1{margin:0 0 12px;display:flex;justify-content:space-between;align-items:center}
h2{font-size:18px;margin:16px 0 8px;color:#6c4cff}
.z{background:#202020;padding:14px;margin:10px 0;border-radius:10px}
.z h3{margin:0 0 8px;display:flex;justify-content:space-between;align-items:center}
.z h3 small{font-weight:400;color:#999;font-size:13px}
.grid{display:grid;gap:8px;grid-template-columns:1fr 1fr 1fr 1fr}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
label{font-size:13px;color:#aaa;display:block;margin-bottom:2px}
select,input,button{font:inherit;padding:6px 8px;border-radius:6px;box-sizing:border-box}
select,input{background:#333;color:#eee;border:1px solid #444}
input[type=color]{width:100%;height:36px;padding:2px}
input[type=range]{width:100%;padding:0}
button{border:0;cursor:pointer;font-weight:600;white-space:nowrap}
button.prim{background:#6c4cff;color:#fff}
button.dim{background:#444;color:#ccc}
button.warn{background:#e67e22;color:#fff}
button.done{background:#27ae60;color:#fff}
button.danger{background:#c0392b;color:#fff}
.dirbtn{display:flex;gap:2px}
.dirbtn button{flex:1;font-size:20px;padding:4px;border-radius:4px;background:#333;color:#888;border:1px solid #444}
.dirbtn button.active{background:#6c4cff;color:#fff;border-color:#6c4cff}
.calbox{background:#1a1a2e;border:1px solid #6c4cff;border-radius:8px;padding:12px;margin-top:10px}
.calbox .big{font-size:36px;font-weight:700;text-align:center;color:#6c4cff;margin:6px 0}
.ledcount{display:inline-flex;align-items:center;gap:4px}
.ledcount input{width:60px;text-align:center}
.ledcount button{width:32px;height:32px;font-size:18px;line-height:1;padding:0}
.pumpbox{background:#1a281a;border:1px solid #27ae60;border-radius:10px;padding:14px;margin:10px 0}
.pumpbox h3{margin:0 0 8px;color:#27ae60}
.rpm{font-size:28px;font-weight:700;color:#27ae60;text-align:center}
.tag{display:inline-block;padding:2px 8px;border-radius:4px;font-size:12px;font-weight:600}
.tag.auto{background:#27ae60;color:#fff}
.tag.manual{background:#e67e22;color:#fff}
.gpiosel{display:flex;gap:4px;align-items:center}
.gpiosel select{flex:1}
.gpiosel span{font-size:11px;color:#888;white-space:nowrap}
</style>
<h1>ChemiX ARGB<span id=ip></span></h1>
<main id=z></main>
<script>
const effects=['off','solid','rainbow','chase','breathe','fan'];
const validPins=[0,2,4,5,12,13,14,15];
const validPwmPins=[0,2,4,5,12,13,14,15,16];
const pumpPins=[13,15,16];
let state={};

async function api(url,opts={}){
  let r=await fetch(url,{headers:{'Content-Type':'application/json'},...opts});
  if(r.status===204)return null;
  return r.json();
}

async function load(){
  try{state=await api('/api/state');}catch(e){setTimeout(load,1000);return;}
  document.getElementById('ip').textContent=state.ip?' - '+state.ip:'';
  render();
}

function pinOpts(cur,list){return list.map(p=>`<option value=${p} ${p===cur?'selected':''}>GPIO ${p}</option>`).join('');}

function render(){
  let html='<h2>&#128065; Strefy ARGB</h2>';
  html+=state.zones.map(x=>{
    let cal=x.calibrating?`<div class=calbox>
      <div class=big>LED #<span id=lnum${x.id}>${x.calLed}</span></div>
      <div class=row style=justify-content:center>
        <button class=dim onclick="cal(${x.id},'prev')">&#9664; Poprzednia</button>
        <button class=dim onclick="cal(${x.id},'next')">Nast&#281;pna &#9654;</button>
        <input id=ljump${x.id} type=number min=0 max=${x.leds-1} value=${x.calLed} style=width:64px onchange="cal(${x.id},'set',this.value)">
        <button class=done onclick="cal(${x.id},'stop')">Zako&#324;cz test</button>
      </div>
    </div>`:'';
    return `<section class=z>
      <h3>${x.name}<small><span id=lc${x.id}>${x.leds}</span> LED &middot; <span id=gp${x.id}>GPIO ${x.gpio}</span></small></h3>
      <div class=grid>
        <div><label>Efekt</label>
          <select id=e${x.id} onchange="save(${x.id})">${effects.map(e=>`<option ${e===x.effect?'selected':''}>${e}</option>`).join('')}</select></div>
        <div><label>Kolor</label>
          <input id=c${x.id} type=color value=#ffffff onchange="save(${x.id})"></div>
        <div><label>GPIO</label>
          <div class=gpiosel><select id=g${x.id} onchange="savePin(${x.id},this.value)">${pinOpts(x.gpio,validPins)}</select></div></div>
        <div><label>Kierunek</label>
          <div class=dirbtn>
            <button class="${x.direction?'':'active'}" onclick="setDir(${x.id},0)">&#9654;</button>
            <button class="${x.direction?'active':''}" onclick="setDir(${x.id},1)">&#9664;</button>
          </div></div>
        <div><label>Liczba LED</label>
          <div class=ledcount>
            <button class=dim onclick="adjLeds(${x.id},-1)">&minus;</button>
            <input id=ll${x.id} type=number min=1 max=100 value=${x.leds} onchange="setLeds(${x.id},this.value)">
            <button class=dim onclick="adjLeds(${x.id},1)">+</button>
          </div></div>
        <div><label>Jasno&#347;&#263; <span id=bl${x.id}>${x.brightness}</span></label>
          <input id=b${x.id} type=range min=0 max=255 value=${x.brightness} oninput="document.getElementById('bl${x.id}').textContent=this.value;save(${x.id})"></div>
        <div><label>Pr&#281;dko&#347;&#263; <span id=vl${x.id}>${x.speed}</span></label>
          <input id=v${x.id} type=range min=1 max=255 value=${x.speed} oninput="document.getElementById('vl${x.id}').textContent=this.value;save(${x.id})"></div>
        <div><label>&nbsp;</label>
          ${x.calibrating
            ?`<button class=done onclick="cal(${x.id},'stop')" style=width:100%>Zako&#324;cz test</button>`
            :`<button class=warn onclick="cal(${x.id},'start')" style=width:100%>Kalibruj LED</button>`}
        </div>
      </div>${cal}
    </section>`;
  }).join('');

  let p=state.pump||{};
  html+=`<h2>&#128167; Pompa WC</h2>
  <section class=pumpbox>
    <h3>Pompa <span class="tag ${p.mode?'auto':'manual'}">${p.mode?'AUTO':'R&#304;CZNIE'}</span> <small>${p.rpm||0} RPM ${p.pwmDuty||0}%</small></h3>
    <div class=grid>
      <div><label>Tryb</label>
        <select id=pmode onchange="savePump()">${['Ręczny','Auto'].map((m,i)=>`<option value=${i} ${p.mode===i?'selected':''}>${m}</option>`).join('')}</select></div>
      <div><label>PWM Out GPIO</label>
        <select id=ppwm onchange="savePump()">${pinOpts(p.pwmPin,validPwmPins)}</select></div>
      <div><label>Tach In GPIO</label>
        <select id=ptach onchange="savePump()"><option value=255 ${p.tachPin===255?'selected':''}>wy&#322;&#261;czony</option>${pinOpts(p.tachPin,pumpPins)}</select></div>
      <div id=psrccell style="display:${p.mode?'block':'none'}"><label>&#377;r&#243;d&#322;o AUTO</label>
        <select id=psrc onchange="savePump()"><option value=0 ${p.tachSource===0?'selected':''}>TACH pompy</option><option value=1 ${p.tachSource===1?'selected':''}>PWM z mobo</option></select></div>
      <div><label>Pr&#281;dko&#347;&#263; ${p.mode?'(min)':''} <span id=psl>${p.mode?p.minSpeed:p.manualSpeed}</span></label>
        <input id=pspeed type=range min=0 max=255 value=${p.mode?p.minSpeed:p.manualSpeed} oninput="document.getElementById('psl').textContent=this.value" onchange="savePump()"></div>
      <div id=pautoextra style="display:${p.mode?'block':'none'}"><label>Pr&#281;dko&#347;&#263; max <span id=psl2>${p.maxSpeed}</span></label>
        <input id=pmax type=range min=0 max=255 value=${p.maxSpeed} oninput="document.getElementById('psl2').textContent=this.value" onchange="savePump()"></div>
      ${p.mode?`<div style="display:flex;align-items:center;justify-content:center;gap:20px"><div class=rpm>${p.rpm||0} RPM</div><div class=rpm>${p.pwmDuty||0}% PWM</div></div>`:`<div><label>&nbsp;</label><button class=prim onclick="savePump()" style=width:100%>Zastosuj pomp&#281;</button></div>`}
    </div>
  </section>`;
  z.innerHTML=html;
}

let saveTimer=null;
function save(i){
  clearTimeout(saveTimer);
  saveTimer=setTimeout(async()=>{
    await api('/api/zones/'+i,{method:'POST',body:JSON.stringify({
      effect:e(i).value,color:c(i).value,
      brightness:+b(i).value,speed:+v(i).value
    })});
    state=await api('/api/state');render();
  },150);
}
async function savePin(i,v){
  await api('/api/zones/'+i,{method:'POST',body:JSON.stringify({gpio:parseInt(v)})});
  state=await api('/api/state');render();
}
async function setDir(i,d){
  await api('/api/zones/'+i,{method:'POST',body:JSON.stringify({direction:d})});
  state=await api('/api/state');render();
}
async function setLeds(i,val){
  let v=parseInt(val);
  if(isNaN(v)||v<1)v=1;if(v>100)v=100;
  await api('/api/zones/'+i,{method:'POST',body:JSON.stringify({leds:v})});
  state=await api('/api/state');render();
}
async function adjLeds(i,d){
  let el=document.getElementById('ll'+i);
  let v=parseInt(el.value)+d;
  if(v<1)v=1;if(v>100)v=100;
  el.value=v;setLeds(i,v);
}
async function cal(i,action,val){
  let body={action};
  if(val!==undefined)body.led=parseInt(val);
  await api('/api/zones/'+i+'/calibrate',{method:'POST',body:JSON.stringify(body)});
  state=await api('/api/state');render();
}
let pumpTimer=null;
function savePump(){
  clearTimeout(pumpTimer);
  pumpTimer=setTimeout(async()=>{
    let psrc=document.getElementById('psrc');
    await api('/api/pump',{method:'POST',body:JSON.stringify({
      mode:+pmode.value,pwmPin:+ppwm.value,tachPin:+ptach.value,
      tachSource:psrc?+psrc.value:0,
      manualSpeed:+pspeed.value,minSpeed:+pspeed.value,maxSpeed:+pmax.value
    })});
    state=await api('/api/state');render();
  },200);
}
function e(i){return document.getElementById('e'+i)}
function c(i){return document.getElementById('c'+i)}
function b(i){return document.getElementById('b'+i)}
function v(i){return document.getElementById('v'+i)}
load();
setInterval(load,3000);
</script>)HTML";

  server.on("/", HTTP_GET, []() { server.send_P(200, "text/html", PAGE); });
  server.on("/api/state", HTTP_GET, sendState);
  server.on("/api/frame", HTTP_POST, applyFrame);
  server.on("/api/pump", HTTP_POST, updatePumpAPI);

  server.onNotFound([]() {
    if (server.method() == HTTP_OPTIONS) {
      server.sendHeader("Access-Control-Allow-Origin", "*");
      server.sendHeader("Access-Control-Allow-Methods", "GET,POST,OPTIONS");
      server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
      return server.send(204);
    }
    String uri = server.uri();
    if (server.method() == HTTP_POST && uri.startsWith("/api/zones/") && uri.endsWith("/calibrate"))
      return handleCalibrate();
    if (server.method() == HTTP_POST && uri.startsWith("/api/zones/"))
      return updateZone();
    sendJsonError(404, "not found");
  });

  server.begin();
}

// ---- setup ----

void setupLeds() {
  for (uint8_t i = 0; i < ZONE_COUNT; ++i) addStrip(i);
  FastLED.setBrightness(255);
  FastLED.clear(true);
}

void setupPump() {
  pinMode(pump.pwmPin, OUTPUT);
  analogWrite(pump.pwmPin, 0);
  if (pump.tachPin != 255) {
    pinMode(pump.tachPin, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(pump.tachPin), tachISR, CHANGE);
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println("ESP8266 ARGB controller boot");
  loadConfig();
  for (uint8_t i = 0; i < ZONE_COUNT; ++i)
    Serial.printf("%s: gpio=%u, count=%u\n", ZONE_NAMES[i], zones[i].dataPin, zones[i].ledCount);
  Serial.printf("Pump: pwmPin=%u, tachPin=%u, mode=%s\n",
    pump.pwmPin, pump.tachPin, pump.mode ? "auto" : "manual");
  setupLeds();
  setupPump();
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.printf("Configured SSID: %s\n", WIFI_SSID);
  for (uint8_t i = 0; WiFi.status() != WL_CONNECTED && i < 40; ++i) delay(250);
  if (WiFi.status() == WL_CONNECTED)
    Serial.printf("IP address: %s\n", WiFi.localIP().toString().c_str());
  else
    Serial.println("Wi-Fi connection failed; retrying in background");
  setupRoutes();
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) WiFi.reconnect();
  server.handleClient();
  render();
}
