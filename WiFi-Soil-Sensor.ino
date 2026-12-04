#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <time.h>
#include "secrets.h"

// ---------- Config ----------
const int   SENSOR_PIN = A0;
const int   DRY_MV = 2172;            // Set with a dry pot of soil
const int   WET_MV = 0;               // Set with a saturated pot of soil

const float THRESHOLD_PCT  = 30.0;    // water when moisture falls below this
const float WATER_JUMP_PCT = 15.0;    // rise this big = "you watered", reset trend
const int   NUM_READINGS   = 10;
const int   READING_GAP_MS = 50;   // 30 s between the 10 readings
const int   REPORT_HOUR    = 8;       // local hour to send
const bool  SEND_ON_BOOT   = true;    // set false after testing

const char* TZ_INFO = "CST6CDT,M3.2.0,M11.1.0";  // US Central with DST

// ---------- State ----------
const int MAX_DAYS = 7;
float hist[MAX_DAYS];
int   histCount = 0;
int   lastSentStamp = -1;
bool  bootReport = SEND_ON_BOOT;

Preferences prefs;

// ---------- Sensor ----------
float readMoisturePct() {
  uint32_t sum = 0;
  for (int i = 0; i < 16; i++) {
    sum += analogReadMilliVolts(SENSOR_PIN);
    delay(1);
  }
  int mv = sum / 16;
  float pct = (float)(DRY_MV - mv) * 100.0 / (DRY_MV - WET_MV);
  return constrain(pct, 0, 100);
}

float takeDailyAverage() {
  float sum = 0;
  for (int i = 0; i < NUM_READINGS; i++) {
    float p = readMoisturePct();
    Serial.printf("Reading %d: %.1f%%\n", i + 1, p);
    sum += p;
    if (i < NUM_READINGS - 1) delay(READING_GAP_MS);
  }
  return sum / NUM_READINGS;
}

// ---------- Persistent history ----------
void loadState() {
  prefs.begin("soil", false);
  histCount = prefs.getInt("count", 0);
  if (histCount < 0 || histCount > MAX_DAYS) histCount = 0;
  prefs.getBytes("hist", hist, sizeof(hist));
  lastSentStamp = prefs.getInt("lastDay", -1);
  prefs.end();
}

void saveState() {
  prefs.begin("soil", false);
  prefs.putInt("count", histCount);
  prefs.putBytes("hist", hist, sizeof(hist));
  prefs.putInt("lastDay", lastSentStamp);
  prefs.end();
}

void addToHistory(float avg) {
  // A big jump up means the plant was watered: start a new dry-down trend
  if (histCount > 0 && avg - hist[histCount - 1] > WATER_JUMP_PCT) {
    histCount = 0;
  }
  if (histCount == MAX_DAYS) {          // drop the oldest day
    for (int i = 1; i < MAX_DAYS; i++) hist[i - 1] = hist[i];
    histCount--;
  }
  hist[histCount++] = avg;
}

// ---------- Forecast ----------
String buildForecast(float current) {
  char buf[160];

  if (current <= THRESHOLD_PCT) {
    return "Water today. Moisture is already at or below the threshold.";
  }
  if (histCount < 2) {
    return "Not enough history yet. Need 2+ days since last watering.";
  }

  // Linear regression: x = day index, y = moisture %
  float n = histCount, sx = 0, sy = 0, sxy = 0, sxx = 0;
  for (int i = 0; i < histCount; i++) {
    sx += i; sy += hist[i]; sxy += i * hist[i]; sxx += i * i;
  }
  float slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);  // %/day

  if (slope > -0.2) {
    snprintf(buf, sizeof(buf),
             "Not drying measurably (%.2f%%/day). No water needed in the next 3 days.",
             slope);
    return String(buf);
  }

  float daysLeft = (current - THRESHOLD_PCT) / -slope;

  if (daysLeft > 3.0) {
    snprintf(buf, sizeof(buf),
             "Drying %.1f%%/day. Not expected to need water within 3 days (~%.1f days).",
             -slope, daysLeft);
    return String(buf);
  }

  time_t when = time(nullptr) + (time_t)(daysLeft * 86400);
  struct tm w;
  localtime_r(&when, &w);
  char dateStr[24];
  strftime(dateStr, sizeof(dateStr), "%a %b %d", &w);
  snprintf(buf, sizeof(buf),
           "Drying %.1f%%/day. Will need water in ~%.1f days (around %s).",
           -slope, daysLeft, dateStr);
  return String(buf);
}

// ---------- Email (Resend HTTP API) ----------
// JSON strings can't contain raw quotes, backslashes, or newlines
String jsonEscape(const String& s) {
  String out;
  for (char ch : s) {
    if (ch == '"')       out += "\\\"";
    else if (ch == '\\') out += "\\\\";
    else if (ch == '\n') out += "\\n";
    else if (ch != '\r') out += ch;
  }
  return out;
}

void sendEmail(const String& subject, const String& body) {
  WiFiClientSecure client;
  client.setInsecure();   // skips cert verification
  HTTPClient http;

  if (!http.begin(client, "https://api.resend.com/emails")) {
    Serial.println("HTTP begin failed");
    return;
  }
  http.addHeader("Authorization", String("Bearer ") + RESEND_API_KEY);
  http.addHeader("Content-Type", "application/json");

  String payload =
    String("{\"from\":\"Plant Monitor <onboarding@resend.dev>\",") +
    "\"to\":[\"" + RECIPIENT_EMAIL + "\"]," +
    "\"subject\":\"" + jsonEscape(subject) + "\"," +
    "\"text\":\"" + jsonEscape(body) + "\"}";

  int code = http.POST(payload);
  Serial.printf("Resend HTTP %d\n", code);
  Serial.println(http.getString());   // {"id":"..."} on success
  http.end();
}

// ---------- Daily job ----------
void runDailyReport(int stamp) {
  float avg = takeDailyAverage();
  addToHistory(avg);
  String forecast = buildForecast(avg);

  String body = "Soil moisture (avg of " + String(NUM_READINGS) + "): " +
                String(avg, 1) + "%\n" +
                "Threshold: " + String(THRESHOLD_PCT, 0) + "%\n" +
                "Days in current trend: " + String(histCount) + "\n\n" +
                forecast + "\n";

  Serial.println(body);
  sendEmail("Plant moisture report", body);

  lastSentStamp = stamp;
  saveState();
}

// ---------- Setup / loop ----------
void setup() {
  Serial.begin(115200);
  analogReadResolution(12);
  analogSetAttenuation(ADC_11db);

  loadState();

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println(" connected");

  configTzTime(TZ_INFO, "pool.ntp.org", "time.nist.gov");
}

void loop() {
  if (WiFi.status() != WL_CONNECTED) {
    WiFi.reconnect();
    delay(5000);
    return;
  }

  struct tm t;
  if (!getLocalTime(&t)) {    // waits for NTP sync
    delay(1000);
    return;
  }

  int stamp = (t.tm_year + 1900) * 1000 + t.tm_yday;   // unique per day

  if (bootReport || (t.tm_hour >= REPORT_HOUR && stamp != lastSentStamp)) {
    bootReport = false;
    runDailyReport(stamp);
  }

  delay(30000);
}