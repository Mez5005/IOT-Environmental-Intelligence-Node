#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include "secrets.h"  // WIFI_SSID, WIFI_PASSWORD, THINGSPEAK_API_KEY (never commit this file)

const char* serverName = "https://api.thingspeak.com/update";

// Pin 34 is input-only, which works for receiving data (RX).
// NOTE: the Mega sends 5V logic, the ESP32 is a 3.3V device.
// Put a voltage divider (e.g. 1k / 2k) between Mega TX1 and ESP32 RX.
#define RX2_PIN 34
#define TX2_PIN -1  // Transmit disabled, not needed

unsigned long lastWifiAttempt = 0;
const unsigned long wifiRetryInterval = 10000;  // retry every 10s

// Latest unsent reading, retried until ThingSpeak accepts it.
String pendingPayload;
unsigned long lastUploadAttempt = 0;
const unsigned long uploadRetryInterval = 16000;  // ThingSpeak free tier: 1 update / 15s

void connectWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;
  unsigned long now = millis();
  if (now - lastWifiAttempt < wifiRetryInterval && lastWifiAttempt != 0) return;
  lastWifiAttempt = now;
  Serial.println("Connecting to Wi-Fi...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
}

bool parsePayload(const String& raw, float& temp, float& hum, float& gas, float& ph) {
  if (!raw.startsWith("[") || !raw.endsWith("]")) return false;
  String body = raw.substring(1, raw.length() - 1);

  int c1 = body.indexOf(',');
  int c2 = (c1 < 0) ? -1 : body.indexOf(',', c1 + 1);
  int c3 = (c2 < 0) ? -1 : body.indexOf(',', c2 + 1);
  if (c1 < 0 || c2 < 0 || c3 < 0) return false;

  String parts[4] = {
    body.substring(0, c1),
    body.substring(c1 + 1, c2),
    body.substring(c2 + 1, c3),
    body.substring(c3 + 1)
  };

  float values[4];
  for (int i = 0; i < 4; i++) {
    parts[i].trim();
    if (parts[i].length() == 0) return false;
    char* endPtr = nullptr;
    values[i] = strtof(parts[i].c_str(), &endPtr);
    if (endPtr == parts[i].c_str() || *endPtr != '\0') return false;  // not a clean number
  }

  temp = values[0]; hum = values[1]; gas = values[2]; ph = values[3];

  // Reject impossible readings instead of uploading garbage.
  if (temp < -40 || temp > 80) return false;
  if (hum < 0 || hum > 100) return false;
  if (gas < 0 || gas > 10000) return false;
  if (ph < 0 || ph > 14) return false;
  return true;
}

bool uploadToThingSpeak(float temp, float hum, float gas, float ph) {
  WiFiClientSecure client;
  client.setInsecure();  // For production, pin ThingSpeak's root CA instead.
  HTTPClient http;
  http.setTimeout(8000);

  String url = String(serverName) + "?api_key=" + THINGSPEAK_API_KEY
               + "&field1=" + String(temp, 1)
               + "&field2=" + String(hum, 1)
               + "&field3=" + String(gas, 0)
               + "&field4=" + String(ph, 2);

  if (!http.begin(client, url)) return false;
  int code = http.GET();
  String response = http.getString();
  http.end();

  Serial.printf(">>> ThingSpeak status: %d (entry: %s)\n", code, response.c_str());
  // ThingSpeak returns the entry id, or 0 if the update was rejected
  // (e.g. sent faster than the 15s free-tier limit).
  return code == 200 && response.toInt() > 0;
}

void setup() {
  Serial.begin(115200);
  Serial2.begin(115200, SERIAL_8N1, RX2_PIN, TX2_PIN);
  Serial2.setTimeout(200);
  connectWiFi();
}

void loop() {
  connectWiFi();  // reconnects automatically if Wi-Fi drops

  if (Serial2.available() > 0) {
    String incoming = Serial2.readStringUntil('\n');
    incoming.trim();
    float temp, hum, gas, ph;
    if (parsePayload(incoming, temp, hum, gas, ph)) {
      Serial.printf("Received -> Temp: %.1f | Hum: %.1f | Gas: %.0f | pH: %.2f\n",
                    temp, hum, gas, ph);
      pendingPayload = incoming;  // keep only the newest reading
    } else if (incoming.length() > 0) {
      Serial.println("Ignored invalid packet: " + incoming);
    }
  }

  if (pendingPayload.length() > 0 && WiFi.status() == WL_CONNECTED) {
    unsigned long now = millis();
    if (now - lastUploadAttempt >= uploadRetryInterval || lastUploadAttempt == 0) {
      lastUploadAttempt = now;
      float temp, hum, gas, ph;
      if (parsePayload(pendingPayload, temp, hum, gas, ph) &&
          uploadToThingSpeak(temp, hum, gas, ph)) {
        pendingPayload = "";  // uploaded, clear queue
      }
      // On failure the payload stays queued and is retried after the interval.
    }
  }
}
