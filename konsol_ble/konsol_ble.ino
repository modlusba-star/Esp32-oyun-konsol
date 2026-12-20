#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>

#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define SDA_PIN 13
#define SCL_PIN 14
#define OLED_RESET -1

#define BTN_X       4
#define BTN_CIRCLE  5
#define BTN_TRI     6
#define BTN_SQUARE  7
#define BTN_DOWN    8
#define BTN_RIGHT   9
#define BTN_UP      10
#define BTN_LEFT    11
#define BUZZER_PIN  12
#define BTN_BOOT    0

#define GAME_COUNT 21
#define MENU_TOTAL 22
#define EXIT_HOLD_MS 3000UL

// --- BLE AYARLARI (Web Bluetooth icin UUID'ler kucuk harf olmali) ---
#define BLE_DEVICE_NAME "RetroKonsol"
#define SERVICE_UUID    "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define CHAR_UUID       "beb5483e-36e1-4688-b7f5-ea07361b26a8"

// Ortak 16-bit tus maskesi (Little-Endian: 2 byte)
#define MASK_X       (1 << 0)  // 1
#define MASK_CIRCLE  (1 << 1)  // 2
#define MASK_TRI     (1 << 2)  // 4
#define MASK_SQUARE  (1 << 3)  // 8
#define MASK_DOWN    (1 << 4)  // 16
#define MASK_RIGHT   (1 << 5)  // 32
#define MASK_UP      (1 << 6)  // 64
#define MASK_LEFT    (1 << 7)  // 128
#define MASK_BOOT    (1 << 8)  // 256 (Duraklat / Devam)

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);
Preferences prefs;

portMUX_TYPE bleMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint16_t bleMask = 0;
volatile uint16_t bleLatch = 0;
uint16_t activeBleMask = 0;
volatile bool bleConnected = false;
volatile bool needRestartAdv = false;
volatile unsigned long disconnectTime = 0;
BLEServer* pBleServer = nullptr;
BLECharacteristic* pInputChar = nullptr;

class KonsolServerCallbacks : public BLEServerCallbacks {
  void onConnect(BLEServer* pServer) override {
    bleConnected = true;
    needRestartAdv = false;
    Serial.println("BLE: Telefon baglandi");
  }
  void onDisconnect(BLEServer* pServer) override {
    portENTER_CRITICAL(&bleMux);
    bleMask = 0;
    bleLatch = 0;
    portEXIT_CRITICAL(&bleMux);
    bleConnected = false;
    disconnectTime = millis();
    needRestartAdv = true;
    Serial.println("BLE: Baglanti kesildi");
  }
};

class InputCharCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* pCharacteristic) override {
    uint8_t* data = pCharacteristic->getData();
    size_t len = pCharacteristic->getLength();
    if (!data || len == 0) return;

    uint16_t newMask = (len >= 2)
      ? ((uint16_t)data[0] | ((uint16_t)data[1] << 8))
      : (uint16_t)data[0];

    portENTER_CRITICAL(&bleMux);
    uint16_t rising = newMask & ~bleMask;
    bleLatch |= rising;
    bleMask = newMask;
    portEXIT_CRITICAL(&bleMux);
  }
};

const char* menuNames[MENU_TOTAL] = {
  "1.Yildiz Kacisi",   "2.Flappy Kus",      "3.Yilan",           "4.Pong Tekli",
  "5.Uzay Savunma",    "6.Yagmur Yakala",   "7.Mayin Mini",      "8.Refleks Testi",
  "9.Meteorlar",       "10.Hedef Vurma",    "11.3 Serit Yaris",  "12.Sifre Kirma",
  "13.2P Pong Duello", "14.Sekmeli Top",    "15.Sonsuz Kosu",    "16.2P Tank Savas",
  "17.2P Halat Cekme", "18.2P Tron Duello", "19.2P Yilan Kap",   "20.2P Refleks",
  "21.Block Blast",    "22.Ayarlar"
};

const char* diffNames[3] = {"KOLAY", "ORTA", "ZOR"};

int highScores[GAME_COUNT] = {0};
bool muteMode = false;
int soundLevel = 2;
bool sfx8Bit = true;
int settingsIdx = 0;

int menuIdx = 0;
bool inModeSelect = false;
bool inDiffSelect = false;
bool botEnabled = false;
int gameDiff = 1;
bool inGame = false;
bool inSettings = false;
bool pausedGame = false;
bool gameOverFlag = false;
int scoreVal = 0;
int p1Score = 0, p2Score = 0;
const char* winText = "";
unsigned long lastTick = 0;
unsigned long lastSnakeTick = 0;
unsigned long lastBotMoveTick = 0;
unsigned long lastBotFireTick = 0;
unsigned long lastBusCheck = 0;
unsigned long circlePressStart = 0;
bool circleHolding = false;

int px = 12, py = 28, vx = 2, vy = 0;
int p2x = 110, p2y = 28, p1Dir = 1, p2Dir = 3;
int ex = 100, ey = 28, evx = -2, evy = 0;
int bx = -1, by = -1;
bool bActive = false;
int b2x = -1, b2y = -1;
bool b2Active = false;

int snakeX[24], snakeY[24], snakeLen = 4, snakeDir = 1;
int s2x[24], s2y[24], s2Len = 4, s2Dir = 3;
int fruitX = 60, fruitY = 30;
int safeCell = 1, codeSeq[4], codePos = 0;
bool waitSignal = false, signalReady = false;
unsigned long waitUntil = 0;

uint8_t tronGrid[64][26];

struct BlastPiece {
  uint8_t cells[3][3];
  int w;
  int h;
  bool used;
};

static const uint8_t BLAST_SHAPES[7][3][3] = {
  {{1, 0, 0}, {0, 0, 0}, {0, 0, 0}},
  {{1, 1, 0}, {0, 0, 0}, {0, 0, 0}},
  {{1, 0, 0}, {1, 0, 0}, {0, 0, 0}},
  {{1, 1, 1}, {0, 0, 0}, {0, 0, 0}},
  {{1, 0, 0}, {1, 0, 0}, {1, 0, 0}},
  {{1, 1, 0}, {1, 1, 0}, {0, 0, 0}},
  {{1, 0, 0}, {1, 1, 0}, {0, 0, 0}}
};
static const int BLAST_W[7] = {1, 2, 1, 3, 1, 2, 2};
static const int BLAST_H[7] = {1, 1, 2, 1, 3, 2, 2};

uint8_t blastBoard[8][8];
BlastPiece blastTray[3];
int blastSelPiece = 0;
int blastCurX = 2, blastCurY = 2;
bool blastInputLock = false;

// Hem fiziksel tuslari hem telefondan gelen BLE maskesini tek yerde birlestirir
bool pressed(int pin) {
  if (digitalRead(pin) == LOW) return true;
  switch (pin) {
    case BTN_X:      return (activeBleMask & MASK_X) != 0;
    case BTN_CIRCLE: return (activeBleMask & MASK_CIRCLE) != 0;
    case BTN_TRI:    return (activeBleMask & MASK_TRI) != 0;
    case BTN_SQUARE: return (activeBleMask & MASK_SQUARE) != 0;
    case BTN_DOWN:   return (activeBleMask & MASK_DOWN) != 0;
    case BTN_RIGHT:  return (activeBleMask & MASK_RIGHT) != 0;
    case BTN_UP:     return (activeBleMask & MASK_UP) != 0;
    case BTN_LEFT:   return (activeBleMask & MASK_LEFT) != 0;
    case BTN_BOOT:   return (activeBleMask & MASK_BOOT) != 0;
    default:         return false;
  }
}

void setupBLE() {
  BLEDevice::init(BLE_DEVICE_NAME);
  pBleServer = BLEDevice::createServer();
  pBleServer->setCallbacks(new KonsolServerCallbacks());

  BLEService* pService = pBleServer->createService(SERVICE_UUID);
  pInputChar = pService->createCharacteristic(
    CHAR_UUID,
    BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR
  );
  pInputChar->setCallbacks(new InputCharCallbacks());
  pService->start();

  BLEAdvertising* pAdvertising = BLEDevice::getAdvertising();
  pAdvertising->addServiceUUID(SERVICE_UUID);
  pAdvertising->setScanResponse(true);
  pAdvertising->setMinPreferred(0x06);
  pAdvertising->setMaxPreferred(0x12);
  BLEDevice::startAdvertising();
  Serial.println("BLE hazir: " BLE_DEVICE_NAME);
}

bool isTwoPlayerGame(int g) {
  return (g == 12 || g == 15 || g == 16 || g == 17 || g == 18 || g == 19);
}

int diffSpeedBonus() {
  return (gameDiff == 0) ? 0 : ((gameDiff == 1) ? 1 : 2);
}

unsigned long snakeTickMs() {
  return (gameDiff == 0) ? 185 : ((gameDiff == 1) ? 150 : 110);
}

bool oledResponding() {
  Wire.beginTransmission(0x3C);
  if (Wire.endTransmission() == 0) return true;
  Wire.beginTransmission(0x3D);
  return (Wire.endTransmission() == 0);
}

void initOledOnce() {
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(100000);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    display.begin(SSD1306_SWITCHCAPVCC, 0x3D);
  }
  display.setRotation(2);
  display.clearDisplay();
  display.display();
}

void keepOledHealthy(unsigned long now) {
  if (now - lastBusCheck < 2000) return;
  lastBusCheck = now;
  if (!oledResponding()) {
    Wire.end();
    delay(4);
    initOledOnce();
  } else {
    display.setRotation(2);
  }
}

bool botStepReady(unsigned long now) {
  unsigned long interval = (gameDiff == 0) ? 130 : ((gameDiff == 1) ? 70 : 35);
  if (now - lastBotMoveTick >= interval) {
    lastBotMoveTick = now;
    return true;
  }
  return false;
}

bool botFireReady(unsigned long now) {
  unsigned long cd = (gameDiff == 0) ? 550 : ((gameDiff == 1) ? 340 : 190);
  if (now - lastBotFireTick >= cd) {
    lastBotFireTick = now;
    return true;
  }
  return false;
}

int botAimTolerance() {
  return (gameDiff == 0) ? 18 : ((gameDiff == 1) ? 12 : 7);
}

void saveSettings() {
  prefs.putBool("mute", muteMode);
  prefs.putInt("vol", soundLevel);
  prefs.putBool("sfx8", sfx8Bit);
}

void saveHighScore(int g, int s) {
  if (g >= 0 && g < GAME_COUNT && s > highScores[g]) {
    highScores[g] = s;
    char key[14];
    snprintf(key, sizeof(key), "hs_%d", g);
    prefs.putInt(key, s);
  }
}

void playToneScaled(int freq, int durMs) {
  if (muteMode || soundLevel <= 0 || freq <= 0 || durMs <= 0) {
    noTone(BUZZER_PIN);
    return;
  }
  int scaledDur = durMs;
  if (soundLevel == 1) scaledDur = max(8, durMs / 2);
  else if (soundLevel == 3) scaledDur = (durMs * 5) / 4;
  tone(BUZZER_PIN, freq, scaledDur);
  delay(scaledDur + 3);
  noTone(BUZZER_PIN);
}

void bip(int f, int d) {
  if (muteMode || soundLevel <= 0) return;
  tone(BUZZER_PIN, f, d);
}

void sfxJump() {
  if (muteMode || soundLevel <= 0) return;
  if (!sfx8Bit) { bip(1850, 25); return; }
  playToneScaled(420, 18); playToneScaled(780, 18); playToneScaled(1240, 22);
}

void sfxShoot() {
  if (muteMode || soundLevel <= 0) return;
  if (!sfx8Bit) { bip(1900, 20); return; }
  playToneScaled(1600, 14); playToneScaled(950, 14); playToneScaled(520, 16);
}

void sfxScore() {
  if (muteMode || soundLevel <= 0) return;
  if (!sfx8Bit) { bip(2100, 30); return; }
  playToneScaled(988, 22); playToneScaled(1319, 32);
}

void sfxGameOver() {
  if (muteMode || soundLevel <= 0) return;
  if (!sfx8Bit) { bip(300, 200); return; }
  playToneScaled(520, 55); playToneScaled(390, 55); playToneScaled(260, 110);
}

void sfxMenuMove() {
  if (muteMode || soundLevel <= 0) return;
  if (!sfx8Bit) { bip(1200, 18); return; }
  playToneScaled(1100, 12);
}

bool blastCanPlace(const BlastPiece &p, int gx, int gy) {
  if (p.used) return false;
  if (gx < 0 || gy < 0 || gx + p.w > 8 || gy + p.h > 8) return false;
  for (int y = 0; y < p.h; y++) {
    for (int x = 0; x < p.w; x++) {
      if (p.cells[y][x] && blastBoard[gy + y][gx + x]) return false;
    }
  }
  return true;
}

bool blastAnyMoveLeft() {
  for (int i = 0; i < 3; i++) {
    if (blastTray[i].used) continue;
    for (int y = 0; y < 8; y++) {
      for (int x = 0; x < 8; x++) {
        if (blastCanPlace(blastTray[i], x, y)) return true;
      }
    }
  }
  return false;
}

void blastRefillTray() {
  int maxShape = (gameDiff == 0) ? 4 : ((gameDiff == 1) ? 6 : 7);
  for (int i = 0; i < 3; i++) {
    int idx = random(0, maxShape);
    blastTray[i].w = BLAST_W[idx];
    blastTray[i].h = BLAST_H[idx];
    blastTray[i].used = false;
    for (int y = 0; y < 3; y++) {
      for (int x = 0; x < 3; x++) {
        blastTray[i].cells[y][x] = BLAST_SHAPES[idx][y][x];
      }
    }
  }
  blastSelPiece = 0;
  blastCurX = 2;
  blastCurY = 2;
}

void blastInitGame() {
  memset(blastBoard, 0, sizeof(blastBoard));
  int seedBlocks = (gameDiff == 0) ? 3 : ((gameDiff == 1) ? 7 : 12);
  for (int i = 0; i < seedBlocks; i++) {
    blastBoard[random(0, 8)][random(0, 8)] = 1;
  }
  blastRefillTray();
}

int blastClearLines() {
  bool fullRow[8] = {false};
  bool fullCol[8] = {false};
  for (int y = 0; y < 8; y++) {
    bool ok = true;
    for (int x = 0; x < 8; x++) if (!blastBoard[y][x]) { ok = false; break; }
    fullRow[y] = ok;
  }
  for (int x = 0; x < 8; x++) {
    bool ok = true;
    for (int y = 0; y < 8; y++) if (!blastBoard[y][x]) { ok = false; break; }
    fullCol[x] = ok;
  }
  int lines = 0;
  for (int y = 0; y < 8; y++) {
    if (fullRow[y]) { lines++; for (int x = 0; x < 8; x++) blastBoard[y][x] = 0; }
  }
  for (int x = 0; x < 8; x++) {
    if (fullCol[x]) { lines++; for (int y = 0; y < 8; y++) blastBoard[y][x] = 0; }
  }
  return lines;
}

void returnToMenu() {
  if (!isTwoPlayerGame(menuIdx)) {
    saveHighScore(menuIdx, scoreVal);
  }
  circleHolding = false;
  pausedGame = false;
  inGame = false;
  inModeSelect = false;
  inDiffSelect = false;
  gameOverFlag = false;
  bip(650, 100);
  delay(180);
}

void initGame(int g) {
  gameOverFlag = false;
  pausedGame = false;
  scoreVal = 0;
  p1Score = 0;
  p2Score = 0;
  winText = "";
  circleHolding = false;
  blastInputLock = false;
  lastBotMoveTick = millis();
  lastBotFireTick = millis();
  if (!isTwoPlayerGame(g)) botEnabled = false;
  px = 16; py = 28; vx = 2; vy = 0;
  p2x = 108; p2y = 28;
  ex = 110; ey = random(14, 50); evx = -(2 + diffSpeedBonus()); evy = 1;
  bActive = false; bx = -1; by = -1;
  b2Active = false; b2x = -1; b2y = -1;

  if (g == 1) {
    px = 24; py = 30; vy = 0; ex = 115; ey = 32;
  } else if (g == 2 || g == 18) {
    snakeLen = 4; snakeDir = 1;
    for (int i = 0; i < snakeLen; i++) { snakeX[i] = 28 - i * 4; snakeY[i] = 22; }
    s2Len = 4; s2Dir = 3;
    for (int i = 0; i < s2Len; i++) { s2x[i] = 96 + i * 4; s2y[i] = 44; }
    fruitX = 64; fruitY = 32;
    lastSnakeTick = millis();
  } else if (g == 5) {
    px = 56; ex = random(24, 104); ey = 12;
  } else if (g == 6) {
    safeCell = random(0, 4);
  } else if (g == 7 || g == 19) {
    waitSignal = true; signalReady = false;
    waitUntil = millis() + random(800, 2200);
  } else if (g == 11) {
    for (int i = 0; i < 4; i++) codeSeq[i] = random(0, 4);
    codePos = 0;
  } else if (g == 12) {
    py = 26; p2y = 26;
    int spd = 2 + diffSpeedBonus();
    bx = 64; by = 34; vx = (random(0, 2) == 0) ? spd : -spd; vy = spd;
  } else if (g == 13) {
    int spd = 2 + diffSpeedBonus();
    px = 64; py = 32; vx = spd; vy = spd; ex = 50;
  } else if (g == 14) {
    px = 18; py = 46; vy = 0; ex = 120; ey = 46;
  } else if (g == 15) {
    px = 10; py = 32; p2x = 112; p2y = 32;
  } else if (g == 16) {
    px = 64;
  } else if (g == 17) {
    memset(tronGrid, 0, sizeof(tronGrid));
    px = 14; py = 13; p1Dir = 1;
    p2x = 49; p2y = 13; p2Dir = 3;
  } else if (g == 20) {
    blastInitGame();
  }
  sfxScore();
}

void drawHeader(const char* title) {
  display.setCursor(0, 0); display.print(title);
  display.setCursor(86, 0); display.print("S:"); display.print(scoreVal);
}

void draw2PHeader(const char* title) {
  display.setCursor(0, 0); display.print("1P:"); display.print(p1Score);
  display.setCursor(36, 0); display.print(title);
  display.setCursor(88, 0); display.print(botEnabled ? "B:" : "2P:"); display.print(p2Score);
}

void drawExitBar(unsigned long now) {
  if (!circleHolding) return;
  int w = map(min(now - circlePressStart, EXIT_HOLD_MS), 0, EXIT_HOLD_MS, 0, 24);
  display.drawRect(102, 0, 26, 7, SSD1306_WHITE);
  display.fillRect(103, 1, w, 5, SSD1306_WHITE);
}

bool checkCircleExitInGame(unsigned long now) {
  if (pressed(BTN_CIRCLE)) {
    if (!circleHolding) { circleHolding = true; circlePressStart = now; }
    else if (now - circlePressStart >= EXIT_HOLD_MS) { returnToMenu(); return true; }
  } else {
    circleHolding = false;
  }
  return false;
}

void drawToggle(int x, int y, bool state) {
  display.drawRoundRect(x, y, 22, 10, 5, SSD1306_WHITE);
  if (state) {
    display.fillRoundRect(x, y, 22, 10, 5, SSD1306_WHITE);
    display.fillCircle(x + 16, y + 5, 3, SSD1306_BLACK);
  } else {
    display.fillCircle(x + 6, y + 5, 3, SSD1306_WHITE);
  }
}

void runModeSelect() {
  if (pressed(BTN_UP) || pressed(BTN_DOWN) || pressed(BTN_SQUARE)) {
    botEnabled = !botEnabled; sfxMenuMove(); delay(150);
  }
  if (pressed(BTN_CIRCLE)) { inModeSelect = false; sfxMenuMove(); delay(150); return; }
  if (pressed(BTN_X)) {
    delay(150); inModeSelect = false; inDiffSelect = true; sfxMenuMove();
    return;
  }

  display.clearDisplay();
  display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0); display.println(menuNames[menuIdx]);
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE);
  display.setCursor(8, 18); display.print(!botEnabled ? "> 2P INSAN" : "  2P INSAN");
  display.setCursor(8, 32); display.print(botEnabled  ? "> 2P ROBOT" : "  2P ROBOT");
  display.setCursor(8, 50); display.println("Ust/Alt:Degis X:Ileri");
  display.display();
}

void runDiffSelect() {
  if (pressed(BTN_DOWN)) { gameDiff = (gameDiff + 2) % 3; sfxMenuMove(); delay(140); }
  if (pressed(BTN_UP)) { gameDiff = (gameDiff + 1) % 3; sfxMenuMove(); delay(140); }
  if (pressed(BTN_CIRCLE)) {
    inDiffSelect = false;
    if (isTwoPlayerGame(menuIdx)) inModeSelect = true;
    sfxMenuMove(); delay(150); return;
  }
  if (pressed(BTN_X)) { delay(150); inDiffSelect = false; inGame = true; initGame(menuIdx); return; }

  display.clearDisplay();
  display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0); display.println("ZORLUK SECI");
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE);
  for (int i = 0; i < 3; i++) {
    display.setCursor(12, 16 + i * 11);
    display.print(gameDiff == i ? "> " : "  ");
    display.println(diffNames[i]);
  }
  display.setCursor(8, 52); display.println("Ust/Alt:Sec  X:Basla");
  display.display();
}

void runSettings() {
  if (pressed(BTN_DOWN)) { settingsIdx = (settingsIdx + 2) % 3; sfxMenuMove(); delay(140); }
  if (pressed(BTN_UP)) { settingsIdx = (settingsIdx + 1) % 3; sfxMenuMove(); delay(140); }
  if (pressed(BTN_X) || pressed(BTN_LEFT) || pressed(BTN_RIGHT)) {
    if (settingsIdx == 0) muteMode = !muteMode;
    else if (settingsIdx == 1) soundLevel = pressed(BTN_LEFT) ? max(0, soundLevel - 1) : (soundLevel + 1) % 4;
    else sfx8Bit = !sfx8Bit;
    saveSettings(); sfxMenuMove(); delay(160);
  }
  if (pressed(BTN_CIRCLE)) { inSettings = false; sfxMenuMove(); delay(160); return; }

  display.clearDisplay();
  display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0); display.println("22. AYARLAR (O:Geri)");
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE);
  display.setCursor(4, 15); display.print(settingsIdx == 0 ? ">" : " "); display.print("Sessiz Mod"); drawToggle(98, 14, muteMode);
  display.setCursor(4, 30); display.print(settingsIdx == 1 ? ">" : " "); display.print("Ses Sev:");
  display.drawRect(68, 29, 36, 9, SSD1306_WHITE); display.fillRect(70, 31, soundLevel * 10, 5, SSD1306_WHITE);
  display.setCursor(108, 30); display.print(soundLevel);
  display.setCursor(4, 45); display.print(settingsIdx == 2 ? ">" : " "); display.print("8-Bit Ses"); drawToggle(98, 44, sfx8Bit);
  display.display();
}

void runGame(int g, unsigned long now) {
  if (pressed(BTN_BOOT)) { pausedGame = !pausedGame; sfxMenuMove(); delay(200); }
  if (pausedGame) {
    display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
    display.setCursor(28, 12); display.println("OYUN DURAKLADI");
    display.setCursor(12, 28); display.println("BOOT / X : Devam");
    display.setCursor(12, 42); display.println("O        : Menu");
    display.display();
    if (pressed(BTN_X)) { pausedGame = false; sfxMenuMove(); delay(160); }
    else if (pressed(BTN_CIRCLE)) { delay(160); returnToMenu(); }
    return;
  }
  if (gameOverFlag) {
    if (!isTwoPlayerGame(g)) saveHighScore(g, scoreVal);
    display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
    if (isTwoPlayerGame(g)) {
      display.setCursor(12, 12); display.println(winText);
      display.setCursor(18, 28); display.print("1P: "); display.print(p1Score);
      display.print(" - "); display.print(botEnabled ? "BOT: " : "2P: "); display.println(p2Score);
      display.setCursor(8, 46); display.println("X:Tekrar  O:Menu");
    } else {
      display.setCursor(18, 10); display.println("OYUN BITTI!");
      display.setCursor(18, 23); display.print("Skor: "); display.print(scoreVal);
      display.print(" Rekor:"); display.print(highScores[g]);
      display.setCursor(8, 46); display.println("X:Tekrar  O:Menu");
    }
    display.display();
    if (pressed(BTN_CIRCLE)) { delay(150); returnToMenu(); return; }
    if (pressed(BTN_X)) { delay(150); initGame(g); }
    return;
  }
  if (checkCircleExitInGame(now)) return;

  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  switch (g) {
    case 0: {
      if (pressed(BTN_UP)) py -= 3; if (pressed(BTN_DOWN)) py += 3;
      if (pressed(BTN_X) && !bActive) { bActive = true; bx = px + 8; by = py + 2; sfxShoot(); }
      py = constrain(py, 10, 54);
      if (bActive) { bx += 6; if (bx > 127) bActive = false; }
      ex -= (2 + diffSpeedBonus() + scoreVal / 10);
      if (bActive && abs(bx - ex) < 6 && abs(by - ey) < 6) { bActive = false; scoreVal += 3; ex = 126; ey = random(10, 52); sfxScore(); }
      if (ex < 0) { scoreVal++; ex = 126; ey = random(10, 52); }
      if (abs(px - ex) < 7 && abs(py - ey) < 7) { gameOverFlag = true; sfxGameOver(); }
      drawHeader("YILDIZ");
      display.fillTriangle(px, py, px, py + 7, px + 8, py + 3, SSD1306_WHITE);
      if (bActive) display.fillRect(bx, by, 5, 2, SSD1306_WHITE);
      display.fillRect(ex, ey, 7, 7, SSD1306_WHITE);
      break;
    }
    case 1: {
      static bool jumpLock = false;
      bool jIn = pressed(BTN_X) || pressed(BTN_UP);
      if (jIn && !jumpLock) { vy = -5; jumpLock = true; sfxJump(); } else if (!jIn) jumpLock = false;
      vy += 1; if (vy > 4) vy = 4; py += vy;
      if (py < 11) { py = 11; vy = 0; }
      if (py > 58) { py = 58; gameOverFlag = true; sfxGameOver(); }
      ex -= (3 + diffSpeedBonus());
      if (ex < 0) { ex = 122; ey = random(20, 44); scoreVal++; sfxScore(); }
      if (abs(px - ex) < 6 && abs(py - ey) > 10) { gameOverFlag = true; sfxGameOver(); }
      drawHeader("FLAPPY");
      display.fillCircle(px, py, 3, SSD1306_WHITE);
      display.fillRect(ex, 8, 6, ey - 14, SSD1306_WHITE);
      display.fillRect(ex, ey + 9, 6, 55 - (ey + 9), SSD1306_WHITE);
      break;
    }
    case 2: {
      if (pressed(BTN_UP) && snakeDir != 2) snakeDir = 0;
      if (pressed(BTN_RIGHT) && snakeDir != 3) snakeDir = 1;
      if (pressed(BTN_DOWN) && snakeDir != 0) snakeDir = 2;
      if (pressed(BTN_LEFT) && snakeDir != 1) snakeDir = 3;
      if (now - lastSnakeTick >= snakeTickMs()) {
        lastSnakeTick = now;
        for (int i = snakeLen - 1; i > 0; i--) { snakeX[i] = snakeX[i - 1]; snakeY[i] = snakeY[i - 1]; }
        if (snakeDir == 0) snakeY[0] -= 4; if (snakeDir == 1) snakeX[0] += 4;
        if (snakeDir == 2) snakeY[0] += 4; if (snakeDir == 3) snakeX[0] -= 4;
        if (snakeX[0] < 0 || snakeX[0] > 124 || snakeY[0] < 10 || snakeY[0] > 60) { gameOverFlag = true; sfxGameOver(); }
        if (abs(snakeX[0] - fruitX) < 5 && abs(snakeY[0] - fruitY) < 5) {
          scoreVal++; if (snakeLen < 24) snakeLen++;
          fruitX = random(12, 116); fruitY = random(14, 54); sfxScore();
        }
      }
      drawHeader("YILAN");
      display.fillRect(fruitX, fruitY, 4, 4, SSD1306_WHITE);
      for (int i = 0; i < snakeLen; i++) display.fillRect(snakeX[i], snakeY[i], 3, 3, SSD1306_WHITE);
      break;
    }
    case 3: {
      if (pressed(BTN_UP)) py -= 3; if (pressed(BTN_DOWN)) py += 3;
      py = constrain(py, 10, 48);
      if (!bActive) { int s = 2 + diffSpeedBonus(); bx = 64; by = 32; vx = s; vy = s; bActive = true; }
      bx += vx; by += vy;
      if (by <= 10 || by >= 62) vy = -vy;
      if (bx >= 125) vx = -vx;
      if (bx <= 12 && by >= py && by <= py + 14) { vx = abs(vx); scoreVal++; sfxScore(); }
      if (bx < 2) { gameOverFlag = true; sfxGameOver(); }
      drawHeader("PONG");
      display.fillRect(8, py, 3, 14, SSD1306_WHITE);
      display.fillCircle(bx, by, 2, SSD1306_WHITE);
      break;
    }
    case 4: {
      if (pressed(BTN_LEFT)) px -= 3; if (pressed(BTN_RIGHT)) px += 3;
      if (pressed(BTN_X) && !bActive) { bActive = true; bx = px + 3; by = 52; sfxShoot(); }
      px = constrain(px, 6, 118);
      if (bActive) { by -= 5; if (by < 10) bActive = false; }
      ex += evx; if (ex < 10 || ex > 115) evx = -evx;
      if (bActive && abs(bx - ex) < 7 && abs(by - ey) < 6) { bActive = false; scoreVal += 2; ex = random(15, 110); sfxScore(); }
      drawHeader("UZAY");
      display.fillTriangle(px, 58, px + 4, 52, px + 8, 58, SSD1306_WHITE);
      display.fillRect(ex, ey, 10, 5, SSD1306_WHITE);
      if (bActive) display.fillRect(bx, by, 2, 4, SSD1306_WHITE);
      break;
    }
    case 5: {
      if (pressed(BTN_LEFT)) px -= 3; if (pressed(BTN_RIGHT)) px += 3;
      px = constrain(px, 16, 98);
      ey += (1 + (gameDiff == 2 ? 1 : 0));
      if (ey > 58) {
        if (abs(ex - (px + 7)) < 11) { scoreVal++; sfxScore(); }
        else { gameOverFlag = true; sfxGameOver(); }
        ey = 12; ex = constrain(random(px - 22, px + 36), 16, 112);
      }
      drawHeader("YAGMUR");
      display.fillRect(px, 56, 14, 4, SSD1306_WHITE);
      display.fillCircle(ex, ey, 3, SSD1306_WHITE);
      break;
    }
    case 6: {
      drawHeader("MAYIN");
      display.setCursor(4, 16); display.println("Guvenli tusu sec:");
      display.setCursor(4, 30); display.println("X:1  O:2  ^:3  []:4");
      int pick = -1;
      if (pressed(BTN_X)) pick = 0; if (pressed(BTN_TRI)) pick = 2; if (pressed(BTN_SQUARE)) pick = 3;
      if (pick != -1) {
        delay(160);
        if (pick == safeCell) { scoreVal++; safeCell = random(0, 4); sfxScore(); }
        else { gameOverFlag = true; sfxGameOver(); }
      }
      break;
    }
    case 7: {
      drawHeader("REFLEKS");
      if (waitSignal) {
        display.setCursor(10, 28); display.println("BEKLE...");
        if (millis() >= waitUntil) { waitSignal = false; signalReady = true; sfxScore(); }
      } else {
        display.setCursor(10, 24); display.println("BAS X TUSUNA!");
        display.fillRect(95, 22, 16, 16, SSD1306_WHITE);
        if (pressed(BTN_X)) { scoreVal++; waitSignal = true; waitUntil = millis() + random(800, 2000); delay(130); }
      }
      break;
    }
    case 8: {
      if (pressed(BTN_UP)) py -= 3; if (pressed(BTN_DOWN)) py += 3;
      py = constrain(py, 10, 56);
      ex -= (3 + diffSpeedBonus()); ey += evy;
      if (ey < 10 || ey > 56) evy = -evy;
      if (ex < 0) { ex = 124; ey = random(12, 52); scoreVal++; }
      if (abs(px - ex) < 6 && abs(py - ey) < 6) { gameOverFlag = true; sfxGameOver(); }
      drawHeader("METEOR");
      display.fillTriangle(px, py - 3, px, py + 3, px + 7, py, SSD1306_WHITE);
      display.fillCircle(ex, ey, 4, SSD1306_WHITE);
      break;
    }
    case 9: {
      ex += evx; if (ex < 12 || ex > 112) evx = -evx;
      if (pressed(BTN_X)) {
        delay(130);
        if (abs(ex - 64) <= 9) { scoreVal++; sfxScore(); }
        else { gameOverFlag = true; sfxGameOver(); }
      }
      drawHeader("HEDEF");
      display.drawLine(64, 10, 64, 62, SSD1306_WHITE);
      display.fillCircle(ex, 36, 5, SSD1306_WHITE);
      break;
    }
    case 10: {
      if (pressed(BTN_UP)) py = 18; if (pressed(BTN_DOWN)) py = 46; if (pressed(BTN_LEFT)) py = 32;
      ex -= (4 + diffSpeedBonus());
      if (ex < 0) { ex = 124; int lanes[3] = {18, 32, 46}; ey = lanes[random(0, 3)]; scoreVal++; }
      if (abs(px - ex) < 8 && abs(py - ey) < 6) { gameOverFlag = true; sfxGameOver(); }
      drawHeader("3 SERIT");
      display.drawLine(0, 25, 127, 25, SSD1306_WHITE); display.drawLine(0, 39, 127, 39, SSD1306_WHITE);
      display.fillRect(px, py - 2, 8, 5, SSD1306_WHITE); display.fillRect(ex, ey - 2, 8, 5, SSD1306_WHITE);
      break;
    }
    case 11: {
      drawHeader("SIFRE");
      display.setCursor(6, 20); display.print("Adim: "); display.print(codePos + 1); display.println("/4");
      display.setCursor(6, 36); display.println("X / ^ / [] bas");
      int hit = -1;
      if (pressed(BTN_X)) hit = 0; if (pressed(BTN_TRI)) hit = 2; if (pressed(BTN_SQUARE)) hit = 3;
      if (hit != -1) {
        delay(150);
        if (hit == codeSeq[codePos] || (codeSeq[codePos] == 1 && hit == 0)) {
          codePos++; sfxMenuMove();
          if (codePos >= 4) { scoreVal++; codePos = 0; for (int i = 0; i < 4; i++) codeSeq[i] = random(0, 4); sfxScore(); }
        } else { gameOverFlag = true; sfxGameOver(); }
      }
      break;
    }
    case 12: {
      if (pressed(BTN_UP)) py -= 3; if (pressed(BTN_DOWN)) py += 3;
      if (botEnabled && botStepReady(now)) {
        int step = (gameDiff == 0) ? 1 : ((gameDiff == 1) ? 2 : 3);
        if (by < p2y + 5) p2y -= step; else if (by > p2y + 8) p2y += step;
      } else if (!botEnabled) {
        if (pressed(BTN_TRI)) p2y -= 3; if (pressed(BTN_X)) p2y += 3;
      }
      py = constrain(py, 10, 48); p2y = constrain(p2y, 10, 48);
      bx += vx; by += vy;
      if (by <= 10 || by >= 61) vy = -vy;
      if (bx <= 10 && bx >= 6 && by >= py - 1 && by <= py + 15) { vx = abs(vx); sfxMenuMove(); }
      if (bx >= 117 && bx <= 121 && by >= p2y - 1 && by <= p2y + 15) { vx = -abs(vx); sfxMenuMove(); }
      int spd = 2 + diffSpeedBonus();
      if (bx < 1) { p2Score++; sfxScore(); bx = 64; by = 34; vx = spd; vy = (random(0, 2) == 0) ? spd : -spd; }
      else if (bx > 126) { p1Score++; sfxScore(); bx = 64; by = 34; vx = -spd; vy = (random(0, 2) == 0) ? spd : -spd; }
      if (p1Score >= 5) { gameOverFlag = true; winText = "1. OYUNCU KAZANDI!"; sfxScore(); }
      if (p2Score >= 5) { gameOverFlag = true; winText = botEnabled ? "ROBOT KAZANDI!" : "2. OYUNCU KAZANDI!"; sfxScore(); }
      draw2PHeader("PONG");
      for (int y = 10; y < 64; y += 6) display.drawFastVLine(64, y, 3, SSD1306_WHITE);
      display.fillRect(6, py, 3, 14, SSD1306_WHITE); display.fillRect(119, p2y, 3, 14, SSD1306_WHITE);
      display.fillCircle(bx, by, 2, SSD1306_WHITE);
      break;
    }
    case 13: {
      if (pressed(BTN_LEFT)) ex -= 4; if (pressed(BTN_RIGHT)) ex += 4;
      ex = constrain(ex, 4, 108);
      px += vx; py += vy;
      if (px <= 2 || px >= 125) vx = -vx;
      if (py <= 10) vy = abs(vy);
      if (py >= 55 && px >= ex && px <= ex + 18) { vy = -abs(vy); scoreVal++; sfxScore(); }
      if (py > 62) { gameOverFlag = true; sfxGameOver(); }
      drawHeader("TOP");
      display.fillCircle(px, py, 2, SSD1306_WHITE); display.fillRect(ex, 58, 18, 3, SSD1306_WHITE);
      break;
    }
    case 14: {
      if ((pressed(BTN_X) || pressed(BTN_UP)) && py >= 45) { vy = -6; sfxJump(); }
      vy += 1; py += vy; if (py > 46) { py = 46; vy = 0; }
      ex -= (3 + diffSpeedBonus() + scoreVal / 8);
      if (ex < 0) { ex = 124; scoreVal++; }
      if (abs(px - ex) < 5 && abs(py - ey) < 5) { gameOverFlag = true; sfxGameOver(); }
      drawHeader("KOSU");
      display.drawLine(0, 52, 127, 52, SSD1306_WHITE);
      display.fillRect(px, py, 5, 5, SSD1306_WHITE); display.fillRect(ex, ey, 5, 5, SSD1306_WHITE);
      break;
    }
    case 15: {
      if (pressed(BTN_UP)) py -= 2; if (pressed(BTN_DOWN)) py += 2;
      if (botEnabled) {
        if (botStepReady(now)) { if (py + 2 > p2y) p2y += 2; else if (py + 2 < p2y) p2y -= 2; }
        if (!b2Active && botFireReady(now) && abs(p2y - py) <= botAimTolerance() + 6) {
          b2Active = true; b2x = p2x - 4; b2y = p2y + 3; sfxShoot();
        }
      } else {
        if (pressed(BTN_TRI)) p2y -= 2; if (pressed(BTN_X)) p2y += 2;
        if (pressed(BTN_SQUARE) && !b2Active) { b2Active = true; b2x = p2x - 4; b2y = p2y + 3; sfxShoot(); }
      }
      py = constrain(py, 11, 54); p2y = constrain(p2y, 11, 54);
      if (pressed(BTN_RIGHT) && !bActive) { bActive = true; bx = px + 9; by = py + 3; sfxShoot(); }
      if (bActive) { bx += 5; if (bx > 127) bActive = false; if (abs(bx - p2x) < 6 && abs(by - (p2y + 3)) < 6) { bActive = false; p1Score++; sfxScore(); } }
      if (b2Active) { b2x -= 5; if (b2x < 0) b2Active = false; if (abs(b2x - (px + 4)) < 6 && abs(b2y - (py + 3)) < 6) { b2Active = false; p2Score++; sfxScore(); } }
      if (p1Score >= 5) { gameOverFlag = true; winText = "1. TANK KAZANDI!"; sfxScore(); }
      if (p2Score >= 5) { gameOverFlag = true; winText = botEnabled ? "ROBOT KAZANDI!" : "2. TANK KAZANDI!"; sfxScore(); }
      draw2PHeader("TANK");
      display.fillRect(62, 26, 4, 16, SSD1306_WHITE);
      if (bActive && bx >= 60 && bx <= 67 && by >= 25 && by <= 42) bActive = false;
      if (b2Active && b2x >= 60 && b2x <= 67 && b2y >= 25 && b2y <= 42) b2Active = false;
      display.fillRect(px, py, 7, 7, SSD1306_WHITE); display.fillRect(px + 7, py + 2, 3, 3, SSD1306_WHITE);
      display.fillRect(p2x, p2y, 7, 7, SSD1306_WHITE); display.fillRect(p2x - 3, p2y + 2, 3, 3, SSD1306_WHITE);
      if (bActive) display.fillRect(bx, by, 4, 2, SSD1306_WHITE);
      if (b2Active) display.fillRect(b2x, b2y, 4, 2, SSD1306_WHITE);
      break;
    }
    case 16: {
      static bool p1Lock = false, p2Lock = false;
      if (pressed(BTN_LEFT)) { if (!p1Lock) { px -= 3; p1Lock = true; sfxMenuMove(); } } else p1Lock = false;
      if (botEnabled) {
        unsigned long pullPeriod = (gameDiff == 0) ? 260 : ((gameDiff == 1) ? 165 : 105);
        if (now % pullPeriod < 35) { px += 3; sfxMenuMove(); }
      } else {
        if (pressed(BTN_SQUARE)) { if (!p2Lock) { px += 3; p2Lock = true; sfxMenuMove(); } } else p2Lock = false;
      }
      if (px <= 14) { p1Score++; px = 64; sfxScore(); } else if (px >= 114) { p2Score++; px = 64; sfxScore(); }
      if (p1Score >= 3) { gameOverFlag = true; winText = "1. OYUNCU CEKTI!"; sfxScore(); }
      if (p2Score >= 3) { gameOverFlag = true; winText = botEnabled ? "ROBOT CEKTI!" : "2. OYUNCU CEKTI!"; sfxScore(); }
      draw2PHeader("HALAT");
      display.setCursor(2, 14); display.print("1P: SOL"); display.setCursor(82, 14); display.print(botEnabled ? "BOT: AI" : "2P: []");
      display.drawLine(14, 28, 14, 48, SSD1306_WHITE); display.drawLine(114, 28, 114, 48, SSD1306_WHITE);
      display.drawLine(14, 38, 114, 38, SSD1306_WHITE); display.fillRect(px - 3, 33, 6, 10, SSD1306_WHITE);
      break;
    }
    case 17: {
      if (pressed(BTN_UP) && p1Dir != 2) p1Dir = 0; if (pressed(BTN_RIGHT) && p1Dir != 3) p1Dir = 1;
      if (pressed(BTN_DOWN) && p1Dir != 0) p1Dir = 2; if (pressed(BTN_LEFT) && p1Dir != 1) p1Dir = 3;
      if (botEnabled && botStepReady(now)) {
        int nx = p2x, ny = p2y;
        if (p2Dir == 0) ny--; if (p2Dir == 1) nx++; if (p2Dir == 2) ny++; if (p2Dir == 3) nx--;
        if (nx < 0 || nx >= 64 || ny < 0 || ny >= 26 || tronGrid[nx][ny] != 0) {
          for (int d = 0; d < 4; d++) {
            int tx = p2x + (d == 1 ? 1 : (d == 3 ? -1 : 0));
            int ty = p2y + (d == 2 ? 1 : (d == 0 ? -1 : 0));
            if (tx >= 0 && tx < 64 && ty >= 0 && ty < 26 && tronGrid[tx][ty] == 0) { p2Dir = d; break; }
          }
        }
      } else if (!botEnabled) {
        if (pressed(BTN_TRI) && p2Dir != 2) p2Dir = 0; if (pressed(BTN_CIRCLE) && p2Dir != 3) p2Dir = 1;
        if (pressed(BTN_X) && p2Dir != 0) p2Dir = 2; if (pressed(BTN_SQUARE) && p2Dir != 1) p2Dir = 3;
      }
      tronGrid[px][py] = 1; tronGrid[p2x][p2y] = 2;
      if (p1Dir == 0) py--; if (p1Dir == 1) px++; if (p1Dir == 2) py++; if (p1Dir == 3) px--;
      if (p2Dir == 0) p2y--; if (p2Dir == 1) p2x++; if (p2Dir == 2) p2y++; if (p2Dir == 3) p2x--;
      bool p1Dead = (px < 0 || px >= 64 || py < 0 || py >= 26 || tronGrid[px][py] != 0);
      bool p2Dead = (p2x < 0 || p2x >= 64 || p2y < 0 || p2y >= 26 || tronGrid[p2x][p2y] != 0);
      if (px == p2x && py == p2y) { p1Dead = true; p2Dead = true; }
      if (p1Dead || p2Dead) {
        gameOverFlag = true;
        if (p1Dead && p2Dead) winText = "BERABERE!";
        else if (p1Dead) { p2Score = 1; winText = botEnabled ? "ROBOT KAZANDI!" : "2. OYUNCU KAZANDI!"; }
        else { p1Score = 1; winText = "1. OYUNCU KAZANDI!"; }
        sfxGameOver(); break;
      }
      draw2PHeader("TRON"); display.drawRect(0, 10, 128, 52, SSD1306_WHITE);
      for (int x = 0; x < 64; x++) for (int y = 0; y < 26; y++) if (tronGrid[x][y] != 0) display.fillRect(x * 2, 10 + y * 2, 2, 2, SSD1306_WHITE);
      display.fillRect(px * 2, 10 + py * 2, 2, 2, SSD1306_WHITE); display.fillRect(p2x * 2, 10 + p2y * 2, 2, 2, SSD1306_WHITE);
      break;
    }
    case 18: {
      if (pressed(BTN_UP) && snakeDir != 2) snakeDir = 0; if (pressed(BTN_RIGHT) && snakeDir != 3) snakeDir = 1;
      if (pressed(BTN_DOWN) && snakeDir != 0) snakeDir = 2; if (pressed(BTN_LEFT) && snakeDir != 1) snakeDir = 3;
      if (botEnabled && botStepReady(now)) {
        if (abs(s2x[0] - fruitX) > abs(s2y[0] - fruitY)) {
          if (fruitX > s2x[0] && s2Dir != 3) s2Dir = 1; else if (fruitX < s2x[0] && s2Dir != 1) s2Dir = 3;
        } else {
          if (fruitY > s2y[0] && s2Dir != 0) s2Dir = 2; else if (fruitY < s2y[0] && s2Dir != 2) s2Dir = 0;
        }
      } else if (!botEnabled) {
        if (pressed(BTN_TRI) && s2Dir != 2) s2Dir = 0; if (pressed(BTN_CIRCLE) && s2Dir != 3) s2Dir = 1;
        if (pressed(BTN_X) && s2Dir != 0) s2Dir = 2; if (pressed(BTN_SQUARE) && s2Dir != 1) s2Dir = 3;
      }
      if (now - lastSnakeTick >= snakeTickMs()) {
        lastSnakeTick = now;
        for (int i = snakeLen - 1; i > 0; i--) { snakeX[i] = snakeX[i - 1]; snakeY[i] = snakeY[i - 1]; }
        for (int i = s2Len - 1; i > 0; i--) { s2x[i] = s2x[i - 1]; s2y[i] = s2y[i - 1]; }
        if (snakeDir == 0) snakeY[0] -= 4; if (snakeDir == 1) snakeX[0] += 4; if (snakeDir == 2) snakeY[0] += 4; if (snakeDir == 3) snakeX[0] -= 4;
        if (s2Dir == 0) s2y[0] -= 4; if (s2Dir == 1) s2x[0] += 4; if (s2Dir == 2) s2y[0] += 4; if (s2Dir == 3) s2x[0] -= 4;
        bool d1 = (snakeX[0] < 0 || snakeX[0] > 124 || snakeY[0] < 10 || snakeY[0] > 60);
        bool d2 = (s2x[0] < 0 || s2x[0] > 124 || s2y[0] < 10 || s2y[0] > 60);
        if (d1 || d2) {
          gameOverFlag = true;
          if (d1 && d2) winText = "BERABERE!";
          else if (d1) { p2Score++; winText = botEnabled ? "ROBOT KAZANDI!" : "2. OYUNCU KAZANDI!"; }
          else { p1Score++; winText = "1. OYUNCU KAZANDI!"; }
          sfxGameOver(); break;
        }
        if (abs(snakeX[0] - fruitX) < 5 && abs(snakeY[0] - fruitY) < 5) { p1Score++; if (snakeLen < 24) snakeLen++; fruitX = random(14, 114); fruitY = random(14, 54); sfxScore(); }
        if (abs(s2x[0] - fruitX) < 5 && abs(s2y[0] - fruitY) < 5) { p2Score++; if (s2Len < 24) s2Len++; fruitX = random(14, 114); fruitY = random(14, 54); sfxScore(); }
      }
      draw2PHeader("YILAN2"); display.fillRect(fruitX, fruitY, 4, 4, SSD1306_WHITE);
      for (int i = 0; i < snakeLen; i++) display.fillRect(snakeX[i], snakeY[i], 3, 3, SSD1306_WHITE);
      for (int i = 0; i < s2Len; i++) display.drawRect(s2x[i], s2y[i], 3, 3, SSD1306_WHITE);
      break;
    }
    case 19: {
      draw2PHeader("REFL2");
      if (waitSignal) {
        display.setCursor(28, 28); display.println("HAZIRLAN...");
        if (millis() >= waitUntil) { waitSignal = false; signalReady = true; sfxScore(); }
      } else {
        display.setCursor(22, 24); display.println("BAS! 1P:SOL 2P:[]");
        unsigned long reactMs = (gameDiff == 0) ? 460 : ((gameDiff == 1) ? 240 : 120);
        bool b1 = pressed(BTN_LEFT);
        bool b2 = botEnabled ? (millis() - waitUntil > reactMs) : pressed(BTN_SQUARE);
        if (b1 || b2) {
          if (b1) p1Score++; if (b2) p2Score++; sfxScore();
          waitSignal = true; waitUntil = millis() + random(900, 2200); delay(160);
          if (p1Score >= 5) { gameOverFlag = true; winText = "1. OYUNCU KAZANDI!"; }
          if (p2Score >= 5) { gameOverFlag = true; winText = botEnabled ? "ROBOT KAZANDI!" : "2. OYUNCU KAZANDI!"; }
        }
      }
      break;
    }
    case 20: {
      bool anyBtn = pressed(BTN_UP) || pressed(BTN_DOWN) || pressed(BTN_LEFT) ||
                    pressed(BTN_RIGHT) || pressed(BTN_SQUARE) || pressed(BTN_X);
      if (!anyBtn) {
        blastInputLock = false;
      } else if (!blastInputLock) {
        blastInputLock = true;
        BlastPiece &curP = blastTray[blastSelPiece];
        if (pressed(BTN_UP)) { blastCurY = max(0, blastCurY - 1); sfxMenuMove(); }
        if (pressed(BTN_DOWN)) { blastCurY = min(8 - max(1, curP.h), blastCurY + 1); sfxMenuMove(); }
        if (pressed(BTN_LEFT)) { blastCurX = max(0, blastCurX - 1); sfxMenuMove(); }
        if (pressed(BTN_RIGHT)) { blastCurX = min(8 - max(1, curP.w), blastCurX + 1); sfxMenuMove(); }
        if (pressed(BTN_SQUARE)) {
          for (int k = 1; k <= 3; k++) {
            int nxt = (blastSelPiece + k) % 3;
            if (!blastTray[nxt].used) {
              blastSelPiece = nxt;
              blastCurX = constrain(blastCurX, 0, 8 - max(1, blastTray[blastSelPiece].w));
              blastCurY = constrain(blastCurY, 0, 8 - max(1, blastTray[blastSelPiece].h));
              sfxMenuMove();
              break;
            }
          }
        }
        if (pressed(BTN_X) && blastCanPlace(curP, blastCurX, blastCurY)) {
          for (int y = 0; y < curP.h; y++) {
            for (int x = 0; x < curP.w; x++) {
              if (curP.cells[y][x]) { blastBoard[blastCurY + y][blastCurX + x] = 1; scoreVal += 1; }
            }
          }
          curP.used = true;
          int lines = blastClearLines();
          if (lines > 0) { scoreVal += lines * 10; sfxScore(); }
          else { sfxMenuMove(); }

          bool allUsed = blastTray[0].used && blastTray[1].used && blastTray[2].used;
          if (allUsed) {
            blastRefillTray();
          } else if (blastTray[blastSelPiece].used) {
            for (int i = 0; i < 3; i++) if (!blastTray[i].used) { blastSelPiece = i; break; }
          }
          if (!blastAnyMoveLeft()) { gameOverFlag = true; sfxGameOver(); }
        }
      }

      drawHeader("BLAST");
      const int ox = 6, oy = 11, cell = 6;
      display.drawRect(ox - 1, oy - 1, 8 * cell + 2, 8 * cell + 2, SSD1306_WHITE);
      for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
          if (blastBoard[y][x]) display.fillRect(ox + x * cell + 1, oy + y * cell + 1, cell - 2, cell - 2, SSD1306_WHITE);
        }
      }
      BlastPiece &sel = blastTray[blastSelPiece];
      if (!sel.used) {
        for (int y = 0; y < sel.h; y++) {
          for (int x = 0; x < sel.w; x++) {
            if (sel.cells[y][x]) {
              int rx = ox + (blastCurX + x) * cell;
              int ry = oy + (blastCurY + y) * cell;
              display.drawRect(rx + 1, ry + 1, cell - 2, cell - 2, SSD1306_WHITE);
            }
          }
        }
      }
      display.setCursor(62, 13); display.print("P:"); display.print(blastSelPiece + 1);
      display.print("/3 "); display.print(diffNames[gameDiff]);
      for (int i = 0; i < 3; i++) {
        int px0 = 62 + i * 20, py0 = 26;
        display.drawRect(px0, py0, 18, 18, (i == blastSelPiece) ? SSD1306_WHITE : SSD1306_BLACK);
        if (!blastTray[i].used) {
          for (int y = 0; y < blastTray[i].h; y++) {
            for (int x = 0; x < blastTray[i].w; x++) {
              if (blastTray[i].cells[y][x]) display.fillRect(px0 + 3 + x * 4, py0 + 3 + y * 4, 3, 3, SSD1306_WHITE);
            }
          }
        }
      }
      display.setCursor(62, 50); display.print("X:Koy []:Parca");
      break;
    }
  }
  drawExitBar(now); display.display();
}

void drawMenu() {
  display.clearDisplay(); display.setTextSize(1); display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0); display.print("KONSOL");
  if (bleConnected) display.fillCircle(44, 3, 2, SSD1306_WHITE);
  else display.drawCircle(44, 3, 2, SSD1306_WHITE);
  if (menuIdx < GAME_COUNT) { display.setCursor(52, 0); display.print("R:"); display.print(highScores[menuIdx]); }
  display.setCursor(92, 0); display.print(muteMode ? "SESSIZ" : "SES:ON");
  display.drawLine(0, 9, 127, 9, SSD1306_WHITE);
  for (int i = 0; i < 4; i++) {
    int idx = (menuIdx + i) % MENU_TOTAL;
    display.setCursor(4, 14 + i * 12);
    display.print(i == 0 ? ">" : " ");
    display.println(menuNames[idx]);
  }
  display.display();
}

void setup() {
  Serial.begin(115200); randomSeed(esp_random());
  int btns[] = {BTN_X, BTN_CIRCLE, BTN_TRI, BTN_SQUARE, BTN_DOWN, BTN_RIGHT, BTN_UP, BTN_LEFT};
  for (int i = 0; i < 8; i++) pinMode(btns[i], INPUT_PULLUP);
  pinMode(BTN_BOOT, INPUT_PULLUP); pinMode(BUZZER_PIN, OUTPUT);
  prefs.begin("retro20", false);
  muteMode = prefs.getBool("mute", false); soundLevel = prefs.getInt("vol", 2); sfx8Bit = prefs.getBool("sfx8", true);
  for (int i = 0; i < GAME_COUNT; i++) { char key[14]; snprintf(key, sizeof(key), "hs_%d", i); highScores[i] = prefs.getInt(key, 0); }
  initOledOnce();
  setupBLE();
  lastBusCheck = millis();
  sfxScore();
}

void loop() {
  unsigned long now = millis();

  if (needRestartAdv && (int32_t)(now - disconnectTime) >= 500) {
    needRestartAdv = false;
    if (!bleConnected) {
      BLEDevice::startAdvertising();
    }
  }

  if (now - lastTick < 35) return;
  lastTick = now;

  portENTER_CRITICAL(&bleMux);
  activeBleMask = bleMask | bleLatch;
  bleLatch = 0;
  portEXIT_CRITICAL(&bleMux);

  keepOledHealthy(now);
  if (inSettings) { runSettings(); return; }
  if (inModeSelect) { runModeSelect(); return; }
  if (inDiffSelect) { runDiffSelect(); return; }
  if (!inGame) {
    if (pressed(BTN_UP)) { menuIdx = (menuIdx - 1 + MENU_TOTAL) % MENU_TOTAL; sfxMenuMove(); delay(120); }
    if (pressed(BTN_DOWN)) { menuIdx = (menuIdx + 1) % MENU_TOTAL; sfxMenuMove(); delay(120); }
    if (pressed(BTN_X)) {
      delay(150);
      if (menuIdx == MENU_TOTAL - 1) { inSettings = true; settingsIdx = 0; sfxMenuMove(); }
      else if (isTwoPlayerGame(menuIdx)) { inModeSelect = true; botEnabled = false; sfxMenuMove(); }
      else { botEnabled = false; inDiffSelect = true; sfxMenuMove(); }
    }
    drawMenu();
  } else {
    runGame(menuIdx, now);
  }
}
