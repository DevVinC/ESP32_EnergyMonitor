
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <DHT.h>
#include <DHT_U.h>
#include "ACS712.h"
#include <ArduinoJson.h> 
#include <SPIFFS.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

#define YELLOW_LED_PIN 27
#define GREEN_LED_PIN 25
#define RED_LED_PIN 32

#define INTERNAL_LED_PIN 2

#define RESET_FLASH_BUTTON_PIN 4

#define DHT_PIN 2
#define ACS712_PIN 14

#define EEPROM_ADDR 0x01
#define EEPROM_SIZE 512
#define AUTOSAVE_INTERVAL 1800000 // 30 minutes
#define LONG_PRESS_DURATION 3000 // 3 seconds

// Declaration for an SSD1306 display connected to I2C (SDA, SCL pins)
#define OLED_RESET -1
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

DHT dht(DHT_PIN, DHT11);
ACS712 acs712(ACS712_30A, 12);

void formatFloatToString(float value, char *buffer, size_t bufferSize);
String formatTime(unsigned long milliseconds);

struct DataBlock {
  unsigned long totalUptime = 0;
  double totalBill = 0;
};

DataBlock dataBlock;

void readFlashMemory() {
  File file = SPIFFS.open("/data.json", "r");
  if (!file) {
      Serial.println("Failed to open file for reading");
      return;
  }
  String jsonString = file.readString();
  file.close();

  // Deserialize the JSON string into the struct
  JsonDocument doc;
  deserializeJson(doc, jsonString);
  dataBlock.totalUptime = doc["totalUptime"].as<unsigned long>();
  dataBlock.totalBill = doc["totalBill"].as<double>();

  Serial.println("flash memory read complete!");
  Serial.println("total bill: " + String(dataBlock.totalBill));
  Serial.println("total elapsed time: " + String(dataBlock.totalUptime));
}

void writeFlashMemory() {
  // Serialize the struct into a JSON string
  JsonDocument doc;  // adjust the size as needed
  doc["totalUptime"] = dataBlock.totalUptime;
  doc["totalBill"] = dataBlock.totalBill;
  String jsonString;
  serializeJson(doc, jsonString);

  // Write the JSON string to a file
  File file = SPIFFS.open("/data.json", "w");
  if (!file) {
      Serial.println("Failed to open file for writing");
      return;
  }
  file.println(jsonString);
  file.close();

  Serial.println("Saved data to EEPROM");
  Serial.println("total bill: " + String(dataBlock.totalBill));
  Serial.println("total elapsed time: " + String(dataBlock.totalUptime));
}

double zeroCurrentVoltage = 1.65; // Zero current output voltage (2.5V for 5V supply)

bool isCompressorRunning = 0;
bool isFanRunning = 0;



void setup() {
  Serial.begin(115200);

  pinMode(YELLOW_LED_PIN, OUTPUT);
  pinMode(GREEN_LED_PIN, OUTPUT);
  pinMode(RED_LED_PIN, OUTPUT);

  pinMode(RESET_FLASH_BUTTON_PIN, INPUT);

  // Initialize the flash memory
  if (!SPIFFS.begin(true)) {
      Serial.println("Failed to mount file system");
      return;
  }

  // Initialize the display
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println(F("SSD1306 allocation failed"));
    for (;;);
  }

  delay(1000);

  if (digitalRead(RESET_FLASH_BUTTON_PIN) == HIGH) {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.println("Flash Memory\nResetting..");
    display.display();
    Serial.println("Flash memory has been reset!");
    
    delay(3000);

    dataBlock.totalUptime = 0;
    dataBlock.totalBill = 0;

    writeFlashMemory();
  }

  Wire.begin(21, 22); // sda, scl

  

  Serial.println("Calibrating current sensor");

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("Calibrating Sensor..");
  display.display();

  // get zero current voltage
  double readingSum = 0;
  for (int i = 0; i < 10; i++) {
    readingSum += analogRead(ACS712_PIN) * (3.3 / 4096.0);

    switch (i % 3) {
      case 0:
        digitalWrite(YELLOW_LED_PIN, HIGH);
        digitalWrite(GREEN_LED_PIN, LOW);
        digitalWrite(RED_LED_PIN, LOW);
        break;

      case 1:
        digitalWrite(YELLOW_LED_PIN, HIGH);
        digitalWrite(GREEN_LED_PIN, HIGH);
        digitalWrite(RED_LED_PIN, LOW);
        break;

      case 2:
        digitalWrite(YELLOW_LED_PIN, HIGH);
        digitalWrite(GREEN_LED_PIN, HIGH);
        digitalWrite(RED_LED_PIN, HIGH);
    }

    delay(300);
  }

  zeroCurrentVoltage = readingSum / 10.f;

  // reset LEDs
  digitalWrite(YELLOW_LED_PIN, HIGH);
  digitalWrite(GREEN_LED_PIN, LOW);
  digitalWrite(RED_LED_PIN, LOW);

  // Read EEPROM
  Serial.println("Reading the flash memory..");

  readFlashMemory();

  delay(1000);
}

void loop() {
  double voltage = 237.0;
  double current = 0;
  double temperature = 0;
  double humidity = 0;
  double price = 9.4516;
  double kWh = 0;
  double rate = 0;
  
  static unsigned long previousMillis = 0;
  unsigned long currentMillis = millis();
  unsigned long elapsedMillis = currentMillis - previousMillis;

  // Read DHT11 sensor
  temperature = dht.readTemperature();
  humidity = dht.readHumidity();

  // Read current sensor
  const int numSamples = 1000;
  const double sensitivity = 0.04356; // 43mV/A, 3.3v supply
  double sumOfSquares = 0;
  for (int i = 0; i < numSamples; i++) {
    int analogValue = analogRead(ACS712_PIN);
    double voltage = analogValue * (3.3 / 4096.0);
    double current = (voltage - zeroCurrentVoltage) / sensitivity;
    sumOfSquares += current * current;
    delay(1); // for stability
  }

  // calculate RMS current
  current = max(sqrt(sumOfSquares / numSamples), 0.0);

  // temporarily ignore noise
  if (current < 0.30f) {
    current = 0;
  }

  // process collected readings
  kWh = voltage * current / 1000.f;
  rate = kWh * price;
  dataBlock.totalBill += elapsedMillis / (1000.f * 60.f * 60.f) * rate;

  static unsigned long elapsedUptime = 0;

  // check if fan running
  if (current >= 0.35f) {
    digitalWrite(GREEN_LED_PIN, HIGH);
    digitalWrite(RED_LED_PIN, LOW);
    isFanRunning = true;

    // check if compressor running
    if (current >= 1.f) {
      digitalWrite(RED_LED_PIN, HIGH);
      isCompressorRunning = true;
    }

    // update aircon uptime
    elapsedUptime += elapsedMillis;
    dataBlock.totalUptime += elapsedMillis;
  } else {
    digitalWrite(GREEN_LED_PIN, LOW);
    digitalWrite(RED_LED_PIN, LOW);
    isFanRunning = false;
    isCompressorRunning = false;
    elapsedUptime = 0;
  }

  // if (flashResetFlag) {
  //   elapsedUptime = 0;
  //   totalBill = 0;

  //   // prevent from triggering again
  //   flashResetFlag = 0;
  // }

  // update EEPROM
  static unsigned long lastUpdate = millis();
  if (millis() - lastUpdate >= AUTOSAVE_INTERVAL) {
    lastUpdate = millis();
    digitalWrite(INTERNAL_LED_PIN, HIGH);
    writeFlashMemory();
    delay(500);    
    digitalWrite(INTERNAL_LED_PIN, LOW);
  }

  // Display info on display
  char voltageStr[10];
  char currentStr[10];
  char temperatureStr[10];
  char humidityStr[10];
  char priceStr[10];
  char rateStr[10];
  char kWhStr[10];

  formatFloatToString(voltage, voltageStr, sizeof(voltageStr));
  formatFloatToString(current, currentStr, sizeof(currentStr));
  formatFloatToString(temperature, temperatureStr, sizeof(temperatureStr));
  formatFloatToString(humidity, humidityStr, sizeof(humidityStr));
  formatFloatToString(price, priceStr, sizeof(priceStr));
  formatFloatToString(rate, rateStr, sizeof(rateStr));
  formatFloatToString(kWh, kWhStr, sizeof(kWhStr));

  char totalBillStr[20];
  formatFloatToString((float)dataBlock.totalBill, totalBillStr, sizeof(totalBillStr));

  // Clear the buffer
  display.clearDisplay();

  // Set text size and color
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("V=" + String(voltageStr) + " T=" + String(temperatureStr) + "C P=" + String(priceStr));
  display.println("A=" + String(currentStr) + " H=" + String(humidityStr) + "% R=" + String(rateStr));
  display.println("TUP=" + formatTime(dataBlock.totalUptime));
  display.println("EUP=" + formatTime(elapsedUptime));
  display.println("kWh=" + String(kWhStr));
  display.setTextSize(3);
  display.println("P" + String(totalBillStr));
  display.display();

  previousMillis = currentMillis;  
}

void formatFloatToString(float value, char *buffer, size_t bufferSize) {
  char tempBuffer[20];

  dtostrf(value, 4, 2, tempBuffer);
  if (abs(value) < 10) {
    snprintf(buffer, bufferSize, "%.2f", value);
  } else if (abs(value) < 100) {
    snprintf(buffer, bufferSize, "%.1f", value);
  } else {
    snprintf(buffer, bufferSize, "%.0f", value);
  }
}

String formatTime(unsigned long milliseconds) {
  unsigned long totalSeconds = milliseconds / 1000;

  unsigned int hours = totalSeconds / 3600;
  unsigned int minutes = (totalSeconds % 3600) / 60;
  unsigned int seconds = totalSeconds % 60;

  char buffer[12];
  snprintf(buffer, sizeof(buffer), "[%02u:%02u:%02u]", hours, minutes, seconds);

  return String(buffer);
}
