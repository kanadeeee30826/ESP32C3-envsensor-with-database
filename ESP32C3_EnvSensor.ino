#include <WiFi.h>
#include <Wire.h>
#include <U8g2lib.h>
#include <Adafruit_AHTX0.h>
#include <time.h>
#include <HTTPClient.h>
#include "esp_sleep.h"

#include "config.h"

#define UI_INTERVAL 15000UL
#define WIFI_INTERVAL 120000UL

/* ===== OLED (SSD1306 I2C) ===== */
U8G2_SSD1306_128X64_NONAME_F_HW_I2C u8g2(U8G2_R0, U8X8_PIN_NONE);

/* ===== Sensor ===== */
Adafruit_AHTX0 aht;

/* ===== http client ===== */
HTTPClient http;

/* ===== Time ===== */
const char* ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 8 * 3600;
const int daylightOffset_sec = 0;

unsigned long lastUIUpdate = 0;
unsigned long lastWiFiSync = 0;

/* ===== apparentTemp ===== */
float apparentTemp(float T, float H) {
  float e = (H / 100.0) * 6.105 * exp((17.27 * T) / (237.7 + T));
  return T + 0.33 * e - 0.70 * 0.0 - 4.00;                         // indoor wind speed set to 0
}

void drawWiFiIcon(bool connected) {
  int cx = 118, cy = 12;
  u8g2.drawCircle(cx, cy, 1);
  u8g2.drawArc(cx, cy, 4, 32, 96);
  u8g2.drawArc(cx, cy, 7, 32, 96);
  u8g2.drawArc(cx, cy, 10, 32, 96);

  if (!connected) {
    u8g2.drawLine(cx - 10, cy - 12, cx + 10, cy);
  }
}

void updateDisplay(float temperature, float humidity, float AT) {
  struct tm timeinfo;
  getLocalTime(&timeinfo);

  bool isAM = timeinfo.tm_hour < 12;
  int hour12 = timeinfo.tm_hour % 12;
  if (hour12 == 0) hour12 = 12;

  u8g2.clearBuffer();

  /* ================= Top Yellow Area (status) ================= */
  u8g2.setFont(u8g2_font_unifont_t_chinese1);

  char timeStr[20];
  sprintf(timeStr, "%s %02d:%02d",
          isAM ? "上午" : "下午",
          hour12,
          timeinfo.tm_min);
  u8g2.drawUTF8(0, 14, timeStr);

  // WiFi icon
  drawWiFiIcon(WiFi.isConnected());

  /* ===== Blue Area Left (temperature and humidity) ===== */
  u8g2.setFont(u8g2_font_logisoso20_tn);
  u8g2.setCursor(5, 39);
  u8g2.print((int)temperature);

  u8g2.setFont(u8g2_font_10x20_tf);
  u8g2.print(" C");

  u8g2.setFont(u8g2_font_logisoso20_tn);
  u8g2.setCursor(5, 63);
  u8g2.print((int)humidity);

  u8g2.setFont(u8g2_font_10x20_tf);
  u8g2.print(" %");

  /* ===== Blue Area right (apparent temperature) ===== */
  u8g2.setFont(u8g2_font_6x13_tf);

  char atStr[8];
  sprintf(atStr, "%d C", (int)AT);
  u8g2.drawStr(96, 46, atStr);
  
  u8g2.setFont(u8g2_font_unifont_t_chinese1);
  u8g2.drawUTF8(96, 30, "體感");

  /* ===== Blue Area right (status strings) ===== */
  const char* status;
  if (humidity < 40) status = "乾燥";
  else if (humidity < 60) status = "舒適";
  else status = "除濕";

  // if (humidity >= 70 && blinkState) {
  //   u8g2.setDrawColor(0);
  //   u8g2.drawBox(96, 48, 32, 16);
  //   u8g2.setDrawColor(1);
  // }

  u8g2.setFont(u8g2_font_unifont_t_chinese1);
  u8g2.drawUTF8(96, 63, status);

  u8g2.sendBuffer();
}

void uploaddb(float T, float H, const char* Url, const char* Token) {
  /* ===== InfluxDB line protocol ===== */
  String payload = "";
  payload += "temperature,device=mini_c3 value=" + String(T) + "\n";
  payload += "humidity,device=mini_c3 value=" + String(H);

  http.begin(Url);
  http.addHeader("Content-Type", "text/plain");
  http.addHeader("Authorization", "Token " + String(Token));

  int httpResponseCode = http.POST(payload);
  if (httpResponseCode > 0) {
    Serial.printf("InfluxDB POST success, code: %d\n", httpResponseCode);
  } else {
    Serial.printf("InfluxDB POST failed, code: %d\n", httpResponseCode);
  }
  http.end();
}

void setup() {
  Serial.begin(115200);
  Wire.begin(6, 7);
  u8g2.begin();
  aht.begin();

  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\nWiFi connected");

  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
}

void loop() {
  sensors_event_t h, t;
  aht.getEvent(&h, &t);

  unsigned long now = millis();

  float temperature = t.temperature;
  float humidity = h.relative_humidity;
  float AT = apparentTemp(temperature, humidity);

  /* ===== UI update (15s inverval) ===== */
  if (now - lastUIUpdate >= UI_INTERVAL) {
    lastUIUpdate = now;

    sensors_event_t h, t;
    aht.getEvent(&h, &t);

    updateDisplay(temperature, humidity, AT);
  }

  /* ===== WiFi (2m interval) ===== */
  if (now - lastWiFiSync >= WIFI_INTERVAL) {
    lastWiFiSync = now;

    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, password);

    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED &&
           millis() - start < 10000) {
      delay(100);
    }

    if (WiFi.isConnected()) {
      configTime(8 * 3600, 0, "pool.ntp.org");
      uploaddb(temperature, humidity, influxUrl, influxToken);
    }

    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }

  /* ===== Count for next wakeup ===== */
  unsigned long nextEvent =
    min(lastUIUpdate + UI_INTERVAL,
        lastWiFiSync + WIFI_INTERVAL);

  long sleepMs = nextEvent - millis();
  if (sleepMs < 100) sleepMs = 100;

  // delay(500);
  esp_sleep_enable_timer_wakeup((uint64_t)sleepMs * 1000ULL);
  esp_light_sleep_start();
}
