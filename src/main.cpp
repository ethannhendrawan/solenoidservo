#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include "RTClib.h"
#include <Adafruit_AHTX0.h>
#include <LiquidCrystal_I2C.h>
#include <ESP32Servo.h>
#include <Bounce2.h>

// -------------------- RTC --------------------
RTC_DS3231 rtc;
#define SDA_PIN 8
#define SCL_PIN 9

// -------------------- Sensors --------------------
Adafruit_AHTX0 aht;
LiquidCrystal_I2C lcd(0x27, 16, 2); // LCD 16x2

#define IR_PIN 13
#define TRIG_WATER 5
#define ECHO_WATER 6
#define TRIG_FOOD 18
#define ECHO_FOOD 19
#define MIC_PIN 4

// -------------------- Button --------------------
#define BUTTON_PIN 10
Bounce debouncer = Bounce();
int currentPage = 0;
const int totalPages = 6;
int lastPage = -1;
unsigned long lastPageSwitch = 0;
const unsigned long pageInterval = 3000; // auto-rotate every 3s

// -------------------- Servo --------------------
Servo feederServo;
#define SERVO_PIN 11
int feedHour = 12;
int feedMinute = 0;
bool hasFed = false;

// -------------------- Solenoid Lock --------------------
#define SOLENOID_PIN 14
bool solenoidState = true; // true = locked, false = unlocked

// -------------------- WiFi --------------------
#define WIFI_SSID "Tracksound"
#define WIFI_PASSWORD "btth@2121"

// -------------------- Firebase --------------------
#define DATABASE_URL "https://smart-pet-cage-default-rtdb.asia-southeast1.firebasedatabase.app/"

// -------------------- Vars --------------------
float temperature, humidity;
float waterLevel, foodLevel;
String irStatus;
int micLevel;

// Timing
unsigned long lastMicUpdate = 0;
unsigned long lastIRUpdate = 0;
unsigned long lastMainUpdate = 0;
const unsigned long micInterval = 10;    // 10 ms
const unsigned long irInterval = 1000;   // 1 s
const unsigned long mainInterval = 5000; // 5 s

// -------------------- Functions --------------------
float readUltrasonicCM(int trigPin, int echoPin)
{
  digitalWrite(trigPin, LOW);
  delayMicroseconds(2);
  digitalWrite(trigPin, HIGH);
  delayMicroseconds(10);
  digitalWrite(trigPin, LOW);

  long duration = pulseIn(echoPin, HIGH, 30000);
  return duration * 0.034 / 2;
}

void feedPet()
{
  Serial.println("🍖 Feeding: Rotating servo...");
  feederServo.write(90);
  delay(2000);
  feederServo.write(0);
  delay(1000);
  Serial.println("✅ Feeding done!");
}

void updateLCD(DateTime now)
{
  if (currentPage == lastPage)
    return;
  lastPage = currentPage;

  lcd.clear();
  switch (currentPage)
  {
  case 0:
    lcd.setCursor(0, 0);
    lcd.printf("Time:%02d:%02d:%02d", now.hour(), now.minute(), now.second());
    lcd.setCursor(0, 1);
    lcd.printf("%04d-%02d-%02d", now.year(), now.month(), now.day());
    break;
  case 1:
    lcd.setCursor(0, 0);
    lcd.print("Temperature:");
    lcd.setCursor(0, 1);
    lcd.print(temperature, 1);
    lcd.print(" C");
    break;
  case 2:
    lcd.setCursor(0, 0);
    lcd.print("Humidity:");
    lcd.setCursor(0, 1);
    lcd.print(humidity, 1);
    lcd.print(" %");
    break;
  case 3:
    lcd.setCursor(0, 0);
    lcd.print("Water Level:");
    lcd.setCursor(0, 1);
    lcd.print(waterLevel, 1);
    lcd.print(" cm");
    break;
  case 4:
    lcd.setCursor(0, 0);
    lcd.print("Food Level:");
    lcd.setCursor(0, 1);
    lcd.print(foodLevel, 1);
    lcd.print(" cm");
    break;
  case 5:
    lcd.setCursor(0, 0);
    lcd.print("IR Sensor:");
    lcd.setCursor(0, 1);
    lcd.print(irStatus);
    break;
  case 6:
    lcd.setCursor(0, 0);
    lcd.print("Mic Level:");
    lcd.setCursor(0, 1);
    lcd.print(micLevel);
    break;
  }
}

void handleButtonPress(DateTime now)
{
  debouncer.update();
  if (debouncer.fell())
  {
    currentPage++;
    if (currentPage > totalPages)
      currentPage = 0;
    lastPage = -1;
    updateLCD(now);
    lastPageSwitch = millis();
  }
}

void autoRotatePages(DateTime now)
{
  if (millis() - lastPageSwitch >= pageInterval)
  {
    currentPage++;
    if (currentPage > totalPages)
      currentPage = 0;
    lastPage = -1;
    updateLCD(now);
    lastPageSwitch = millis();
  }
}

void sendToFirebase(String path, String jsonPayload)
{
  if (WiFi.status() == WL_CONNECTED)
  {
    HTTPClient http;
    String url = String(DATABASE_URL) + path;
    http.begin(url);
    http.addHeader("Content-Type", "application/json");
    http.PUT(jsonPayload);
    http.end();
  }
}

void controlSolenoid()
{
  if (temperature > 30.0 && solenoidState == true)
  {
    digitalWrite(SOLENOID_PIN, LOW); // unlock
    solenoidState = false;
    Serial.println("🔓 Solenoid UNLOCKED (Temp > 30C)");
    sendToFirebase("/SmartCage/solenoid.json", "\"UNLOCKED\"");
  }
  else if (temperature <= 30.0 && solenoidState == false)
  {
    digitalWrite(SOLENOID_PIN, HIGH); // lock
    solenoidState = true;
    Serial.println("🔒 Solenoid LOCKED (Temp <= 30C)");
    sendToFirebase("/SmartCage/solenoid.json", "\"LOCKED\"");
  }
}

// -------------------- Setup --------------------
void setup()
{
  Serial.begin(115200);

  pinMode(IR_PIN, INPUT);
  pinMode(TRIG_WATER, OUTPUT);
  pinMode(ECHO_WATER, INPUT);
  pinMode(TRIG_FOOD, OUTPUT);
  pinMode(ECHO_FOOD, INPUT);
  pinMode(SOLENOID_PIN, OUTPUT);
  digitalWrite(SOLENOID_PIN, HIGH); // start locked

  debouncer.attach(BUTTON_PIN, INPUT_PULLUP);
  debouncer.interval(25);

  feederServo.attach(SERVO_PIN);
  feederServo.write(0);

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED)
  {
    delay(500);
    Serial.print(".");
  }
  Serial.println("\n✅ WiFi connected!");

  Wire.begin(SDA_PIN, SCL_PIN);
  rtc.begin();
  if (rtc.lostPower())
    rtc.adjust(DateTime(__DATE__, __TIME__));

  aht.begin();

  lcd.init();
  lcd.backlight();
  lcd.print("Smart Pet Cage");
  delay(2000);

  Serial.println("Enter feeding HOUR (0-23):");
  while (Serial.available() == 0)
  {
  }
  feedHour = Serial.parseInt();
  Serial.println(feedHour);

  Serial.println("Enter feeding MINUTE (0-59):");
  while (Serial.available() == 0)
  {
  }
  feedMinute = Serial.parseInt();
  Serial.println(feedMinute);

  Serial.printf("✅ Feeding schedule set to %02d:%02d\n", feedHour, feedMinute);
}

// -------------------- Loop --------------------
void loop()
{
  DateTime now = rtc.now();
  handleButtonPress(now);
  autoRotatePages(now);

  if (now.hour() == feedHour && now.minute() == feedMinute && !hasFed)
  {
    feedPet();
    hasFed = true;
  }
  if (now.minute() != feedMinute)
    hasFed = false;

  if (millis() - lastMicUpdate >= micInterval)
  {
    lastMicUpdate = millis();
    micLevel = analogRead(MIC_PIN);
    Serial.printf("Mic: %d\n", micLevel);
    sendToFirebase("/SmartCage/mic.json", String(micLevel));
  }

  if (millis() - lastIRUpdate >= irInterval)
  {
    lastIRUpdate = millis();
    int irValue = digitalRead(IR_PIN);
    irStatus = (irValue == LOW) ? "Object Detected" : "No Object";
    Serial.printf("IR: %s\n", irStatus.c_str());
    sendToFirebase("/SmartCage/ir.json", "\"" + irStatus + "\"");
  }

  if (millis() - lastMainUpdate >= mainInterval)
  {
    lastMainUpdate = millis();
    sensors_event_t humidityEvent, tempEvent;
    aht.getEvent(&humidityEvent, &tempEvent);
    temperature = tempEvent.temperature;
    humidity = humidityEvent.relative_humidity;
    waterLevel = readUltrasonicCM(TRIG_WATER, ECHO_WATER);
    foodLevel = readUltrasonicCM(TRIG_FOOD, ECHO_FOOD);

    controlSolenoid();

    char timeStamp[25];
    sprintf(timeStamp, "%04d-%02d-%02d %02d:%02d:%02d",
            now.year(), now.month(), now.day(),
            now.hour(), now.minute(), now.second());

    String jsonPayload = "{";
    jsonPayload += "\"time\":\"" + String(timeStamp) + "\",";
    jsonPayload += "\"temperature\":" + String(temperature, 1) + ",";
    jsonPayload += "\"humidity\":" + String(humidity, 1) + ",";
    jsonPayload += "\"waterLevel\":" + String(waterLevel, 1) + ",";
    jsonPayload += "\"foodLevel\":" + String(foodLevel, 1);
    jsonPayload += "}";

    Serial.println(jsonPayload);
    sendToFirebase("/SmartCage/data.json", jsonPayload);
  }

  updateLCD(now);
}
