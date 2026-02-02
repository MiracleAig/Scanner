#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <SPI.h>
#include <esp_system.h>

#define SERVICE_UUID        "12345678-1234-1234-1234-1234567890ab"
#define CHARACTERISTIC_UUID "abcd1234-1234-1234-1234-abcdefabcdef"

#define SCANNER_TX 17   // ESP32 TX -> scanner RX (optional)
#define SCANNER_RX 18   // ESP32 RX <- scanner TX (important)

// Display config
#define TFT_CS        10
#define TFT_RST       14
#define TFT_DC        13
#define TFT_MOSI      11
#define TFT_SCLK      12
#define TFT_BACKLIGHT 5

Adafruit_ST7789 tft = Adafruit_ST7789(TFT_CS, TFT_DC, TFT_MOSI, TFT_SCLK, TFT_RST);

BLECharacteristic *barcodeChar = nullptr;
static String buf = "";


RTC_DATA_ATTR uint8_t didSettleReboot = 0;

void powerSettleRebootIfNeeded() {
  if (didSettleReboot == 0) {
    didSettleReboot = 1;

    // Give power rails / boost / TFT backlight driver plenty of time
    delay(5000);

    // Reboot once after rails are definitely stable
    ESP.restart();
  }
}
// -------------------- Host connection tracking --------------------
static bool hostConnected = false;
static uint32_t lastHostSeenMs = 0;

// Print every N ms when no host
static const uint32_t HOST_WARN_INTERVAL_MS = 5000;

// If you want to treat "host missing" after a timeout since boot/disconnect:
static const uint32_t HOST_MISSING_AFTER_MS = 10000;

// Optional: show status on TFT without constantly repainting everything
void showStatusLine(const char* msg, uint16_t color) {
  // Clear a small status area and rewrite
  tft.fillRect(0, 80, 240, 40, ST77XX_BLACK);
  tft.setCursor(10, 85);
  tft.setTextColor(color);
  tft.setTextSize(2);
  tft.println(msg);
}

class ServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    hostConnected = true;
    lastHostSeenMs = millis();
    Serial.println("Host connected over BLE");
    showStatusLine("Host: CONNECTED", ST77XX_GREEN);
  }

  void onDisconnect(BLEServer* pServer) override {
    hostConnected = false;
    lastHostSeenMs = millis(); // record disconnect time
    Serial.println("Host disconnected");
    showStatusLine("Host: DISCONNECTED", ST77XX_YELLOW);

    // Resume advertising so host can reconnect
    BLEDevice::startAdvertising();
    Serial.println("BLE advertising restarted");
  }
};
// ------------------------------------------------------------------

void sendBarcode(const String &barcode) {
  if (!barcodeChar) return;

  // If you only want to send when a host is connected, uncomment:
  // if (!hostConnected) {
  //   Serial.println("Not sending barcode: no host connected");
  //   return;
  // }

  barcodeChar->setValue(barcode.c_str());
  barcodeChar->notify();

  Serial.print("Sent barcode over BLE: ");
  Serial.println(barcode);
}

void initDisplay() {
  pinMode(TFT_BACKLIGHT, OUTPUT);
  digitalWrite(TFT_BACKLIGHT, HIGH);   // backlight ON ASAP
  delay(50);                           // let power/backlight stabilize

  // If your TFT has a reset line, force it
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, LOW);
  delay(50);
  digitalWrite(TFT_RST, HIGH);
  delay(120);

  SPI.begin(TFT_SCLK, -1, TFT_MOSI, TFT_CS); // SCK, MISO(not used), MOSI, CS
  delay(10);

  tft.init(135, 240);
  tft.setRotation(3);
  tft.fillScreen(ST77XX_BLACK);

  tft.setTextColor(ST77XX_WHITE);
  tft.setTextSize(2);
  tft.setCursor(10, 10);
  tft.println("ScanGenie Ready");
}

void setup() {

  // IMPORTANT: do NOT wait on Serial
  Serial.begin(9600);

  // Turn backlight pin on ASAP (ScanGenie BL = IO5) :contentReference[oaicite:2]{index=2}
  pinMode(TFT_BACKLIGHT, OUTPUT);

  // "Kick" the backlight line in case the driver latches weird at cold boot
  digitalWrite(TFT_BACKLIGHT, LOW);
  delay(50);
  digitalWrite(TFT_BACKLIGHT, HIGH);
  delay(50);
  digitalWrite(TFT_BACKLIGHT, LOW);
  delay(50);
  digitalWrite(TFT_BACKLIGHT, HIGH);

  // Do the settle-reboot early (mimics the Serial Monitor reset effect)
  powerSettleRebootIfNeeded();

  initDisplay();

  Serial1.begin(9600, SERIAL_8N1, SCANNER_RX, SCANNER_TX);

  // Serial.begin(9600);
  // delay(1000);
  
  // Serial.println("Starting BLE Scanner...");
  
  // initDisplay();
  // delay(500);
  // initDisplay();
  // maybeSecondBoot();
  
  // Serial1.begin(9600, SERIAL_8N1, SCANNER_RX, SCANNER_TX);
  // Serial.println("Serial1 started on RX=18 TX=17 @ 9600 baud");

  // BLEDevice::init("ScanGenie-ESP32");

  // BLEServer *server = BLEDevice::createServer();
  // server->setCallbacks(new ServerCallbacks());

  // BLEService *service = server->createService(SERVICE_UUID);

  // barcodeChar = service->createCharacteristic(
  //   CHARACTERISTIC_UUID,
  //   BLECharacteristic::PROPERTY_NOTIFY | BLECharacteristic::PROPERTY_READ
  // );
  // barcodeChar->addDescriptor(new BLE2902());

  // service->start();

  // BLEAdvertising *adv = BLEDevice::getAdvertising();
  // adv->addServiceUUID(SERVICE_UUID);
  // adv->setScanResponse(true);
  // adv->start();

  // lastHostSeenMs = millis();
  // Serial.println("BLE advertising started");
}

void loop() {
  // -------- Host presence check (based on connection) --------
  static uint32_t lastWarnMs = 0;
  uint32_t now = millis();

  // Treat host "missing" if not connected after timeout
  if (!hostConnected && (now - lastHostSeenMs) > HOST_MISSING_AFTER_MS) {
    if (now - lastWarnMs > HOST_WARN_INTERVAL_MS) {
      lastWarnMs = now;
      Serial.println("Host NOT connected over BLE (still advertising)");
      showStatusLine("Host: NOT FOUND", ST77XX_RED);
    }
  }
  // ----------------------------------------------------------

  // Read scanner bytes and assemble a line
  while (Serial1.available()) {
    char c = (char)Serial1.read();

    // Many scanners end with CR (\r) or CRLF (\r\n)
    if (c == '\r' || c == '\n') {
      buf.trim();
      if (buf.length() > 0) {
        sendBarcode(buf);
      }
      buf = "";
    } else {
      buf += c;
      // Optional safety cap to avoid runaway buffer if terminator never arrives
      if (buf.length() > 128) buf = "";
    }
  }
}
