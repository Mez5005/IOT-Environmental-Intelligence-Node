#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <DHT.h>

// --- LCD ---
LiquidCrystal_I2C lcd(0x27, 20, 4);

// --- DHT11 ---
#define DHTPIN 2
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

// --- Analog Pins ---
const int PH_PIN    = A0;
const int MQ135_PIN = A1;

// --- Calibration constants (tune these for your sensors) ---
// MQ135: this factor is a rough estimate only. For real PPM, calibrate
// against the sensor's Rs/R0 curve from the datasheet.
const float GAS_PPM_FACTOR = 0.33;
// pH probe: voltage measured in pH 7.0 buffer, and slope per pH unit.
// Calibrate with two buffers (pH 7 and pH 4) for accurate readings.
const float PH_VOLTAGE_AT_7 = 1.44;
const float PH_SLOPE = 3.5;

// --- Smoothing ---
const int NUM_READINGS = 10;
int gasReadings[NUM_READINGS];
int phReadings[NUM_READINGS];
int readIndex = 0;
long gasTotal = 0;
long phTotal  = 0;
bool smoothingReady = false;

// --- Timing ---
unsigned long lastSample = 0;
const long sampleInterval = 100;  // 10 samples x 100ms = 1s smoothing window

unsigned long lastScreenUpdate = 0;
const long screenInterval = 1000;

unsigned long lastCloudUpdate = 0;
const long cloudInterval = 15000;

// --- Sensor Values ---
float temperature = 0.0;
float humidity    = 0.0;
int   averagedGas = 0;
float averagedPH  = 0.0;
bool  dhtValid = false;
unsigned long lastValidDht = 0;
const unsigned long dhtStaleAfter = 10000;  // readings older than 10s are stale

void setup() {
  Serial.begin(115200);
  Serial1.begin(115200);  // to ESP32 (use a voltage divider: Mega TX is 5V, ESP32 is 3.3V)

  dht.begin();
  lcd.init();
  lcd.backlight();
  lcd.clear();
}

void loop() {
  unsigned long currentMillis = millis();

  // --- Sample analog sensors every 100ms ---
  if (currentMillis - lastSample >= sampleInterval) {
    lastSample = currentMillis;

    int gasRaw = analogRead(MQ135_PIN);
    int phRaw  = analogRead(PH_PIN);

    if (!smoothingReady) {
      // Seed the average with the first real reading instead of zeros,
      // so early values are not dragged down.
      for (int i = 0; i < NUM_READINGS; i++) {
        gasReadings[i] = gasRaw;
        phReadings[i]  = phRaw;
      }
      gasTotal = (long)gasRaw * NUM_READINGS;
      phTotal  = (long)phRaw * NUM_READINGS;
      smoothingReady = true;
    } else {
      gasTotal -= gasReadings[readIndex];
      phTotal  -= phReadings[readIndex];
      gasReadings[readIndex] = gasRaw;
      phReadings[readIndex]  = phRaw;
      gasTotal += gasRaw;
      phTotal  += phRaw;
      readIndex++;
      if (readIndex >= NUM_READINGS) readIndex = 0;
    }

    int rawGasAvg = gasTotal / NUM_READINGS;
    int rawPHAvg  = phTotal  / NUM_READINGS;

    averagedGas = rawGasAvg * GAS_PPM_FACTOR;
    if (averagedGas < 0) averagedGas = 0;

    float voltagePH = rawPHAvg * (5.0 / 1023.0);
    averagedPH = 7.0 + ((PH_VOLTAGE_AT_7 - voltagePH) * PH_SLOPE);
    if (averagedPH < 0.0)  averagedPH = 0.0;
    if (averagedPH > 14.0) averagedPH = 14.0;
  }

  // --- 1s: Read DHT11 + Update LCD & Serial ---
  if (currentMillis - lastScreenUpdate >= screenInterval) {
    lastScreenUpdate = currentMillis;

    float newTemp = dht.readTemperature();
    float newHum  = dht.readHumidity();

    if (!isnan(newTemp) && !isnan(newHum)) {
      temperature = newTemp;
      humidity    = newHum;
      dhtValid = true;
      lastValidDht = currentMillis;
    } else {
      Serial.println("WARNING: DHT11 read failed");
    }

    bool stale = !dhtValid || (currentMillis - lastValidDht > dhtStaleAfter);

    Serial.print("Local Stream (1s) -> Temp: ");
    Serial.print(temperature, 1);
    Serial.print("C | Hum: ");
    Serial.print(humidity, 0);
    Serial.print("% | Gas: ");
    Serial.print(averagedGas);
    Serial.print(" PPM (est.) | pH: ");
    Serial.print(averagedPH, 2);
    if (stale) Serial.print("  [DHT STALE]");
    Serial.println();

    lcd.setCursor(0, 0);
    lcd.print(stale ? "--- SENSOR ERROR ---" : "--- MONITOR LIVE ---");
    lcd.setCursor(0, 1);
    lcd.print("  T: " + String(temperature, 1) + "C | H: " + String(humidity, 0) + "%  ");
    lcd.setCursor(0, 2);
    lcd.print("Air Quality: " + String(averagedGas) + " PPM   ");
    lcd.setCursor(0, 3);
    lcd.print("Water pH: " + String(averagedPH, 2) + "    ");
  }

  // --- 15s: Send to ESP32 (only fresh, valid data) ---
  if (currentMillis - lastCloudUpdate >= cloudInterval) {
    lastCloudUpdate = currentMillis;

    bool stale = !dhtValid || (currentMillis - lastValidDht > dhtStaleAfter);
    if (stale) {
      Serial.println(">> Cloud sync skipped: DHT data is stale/invalid");
    } else {
      String payload = "[" + String(temperature, 1) + ","
                           + String(humidity, 1)    + ","
                           + String(averagedGas)    + ","
                           + String(averagedPH, 2)  + "]";
      Serial1.println(payload);
      Serial.println(">> Cloud Sync Packet Dispatched: " + payload);
    }
  }
}
