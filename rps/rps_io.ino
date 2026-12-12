// rps/rps_io.ino
// Hardware glue for the RPS sketch: Bluetooth (same service as the glove, so
// the hand connects unchanged), flex sensors, calibration storage, status LED,
// LED matrix display, round log and watchdog. Copied from the glove where noted.

#ifndef WIRED_LINK
/* ---------- Bluetooth (from glove/glove_ble.ino) ---------- */

BLEService handService(UUID_SERVICE_HAND);
BLECharacteristic poseCharacteristic(UUID_CHARACTERISTIC_POSE, BLERead | BLENotify, POSE_MSG_SIZE, true);
BLECharacteristic ackCharacteristic(UUID_CHARACTERISTIC_ACK, BLEWrite | BLEWriteWithoutResponse, ACK_MSG_SIZE, true);

/* Set by onAckWritten (runs inside BLE.poll(), not an ISR), cleared by takeAck */
static bool ackReceived = false;

/* Called by the BLE library when the hand writes the ACK characteristic. Side effect: sets ackReceived. */
void onAckWritten(BLEDevice central, BLECharacteristic characteristic) {
  uint16_t seq;
  if (decodeAckMsg(characteristic.value(), characteristic.valueLength(), &seq)) {
    ackReceived = true;
  }
}

/* Starts BLE and sets up the service without advertising yet. Resets the board if BLE fails. */
void initBLE() {
  if (!BLE.begin()) {
    Serial.println("BLE failed to start. Attempting a reset...");
    delay(1000);
    static const char RESET[] = "AT+RESET\n";
    Serial2.write(RESET, sizeof(RESET) - 1);
    delay(2000);
    NVIC_SystemReset();
  }
  BLE.setTimeout(1000);
  BLE.setLocalName(BLE_GLOVE_NAME);
  handService.addCharacteristic(poseCharacteristic);
  handService.addCharacteristic(ackCharacteristic);
  BLE.addService(handService);
  BLE.setAdvertisedService(handService);
  BLE.setAdvertisingInterval(200);
  ackCharacteristic.setEventHandler(BLEWritten, onAckWritten);
}

/* Input: the hand is connected and subscribed to pose messages */
bool isLinkUp() {
  return BLE.connected() && poseCharacteristic.subscribed();
}

/* Input: an ACK arrived since the last call. Side effect: clears the flag. */
bool takeAck() {
  bool a = ackReceived;
  ackReceived = false;
  return a;
}

#ifndef TESTING
/* Output: advertise so the hand can connect */
void startAdvertising() {
  BLE.advertise();
}

/* Output: disconnect from the hand (if connected) and stop advertising */
void stopRadio() {
  if (BLE.connected()) {
    BLE.disconnect();
  }
  BLE.stopAdvertise();
}

/* Output: send one pose message to the hand (BLE notification) */
void sendPoseMsg(pose_msg msg) {
  uint8_t buf[POSE_MSG_SIZE];
  encodePoseMsg(msg, buf);
  poseCharacteristic.writeValue(buf, POSE_MSG_SIZE);
}
#endif

/* Processes Bluetooth events (ACK writes arrive here); call once per loop */
void pollLink() {
  BLE.poll();
}

#else
/* ---------- Wired backup link (from glove/glove_wired.ino), when WIRED_LINK is defined in config.h ---------- */

static bool linkEnabled = false;          // between startAdvertising() and stopRadio()
static bool ackReceived = false;          // set by pollLink, cleared by takeAck
static uint8_t ackBuf[ACK_MSG_SIZE];
static uint8_t ackPos = 0;
static uint8_t syncSeen = 0;              // sync bytes matched so far (0..2)

/* Starts the serial port to the hand */
void initBLE() {
  Serial1.begin(WIRED_BAUD);
}

/* Reads any bytes from the hand and decodes complete ACK messages; call once per loop */
void pollLink() {
  while (Serial1.available()) {
    uint8_t b = (uint8_t) Serial1.read();
    if (syncSeen < 2) {
      if ((syncSeen == 0 && b == WIRED_SYNC1) || (syncSeen == 1 && b == WIRED_SYNC2)) {
        syncSeen++;
      } else {
        syncSeen = (b == WIRED_SYNC1) ? 1 : 0;
      }
      continue;
    }
    ackBuf[ackPos++] = b;
    if (ackPos == ACK_MSG_SIZE) {
      uint16_t seq;
      if (decodeAckMsg(ackBuf, ACK_MSG_SIZE, &seq) && linkEnabled) {
        ackReceived = true;
      }
      ackPos = 0;
      syncSeen = 0;
    }
  }
}

/* Input: the link is enabled (a missing hand shows up as the ACK timeout) */
bool isLinkUp() {
  return linkEnabled;
}

/* Input: an ACK arrived since the last call. Side effect: clears the flag. */
bool takeAck() {
  bool a = ackReceived;
  ackReceived = false;
  return a;
}

#ifndef TESTING
/* Output: enable the link (the wired equivalent of advertising) */
void startAdvertising() {
  linkEnabled = true;
}

/* Output: disable the link */
void stopRadio() {
  linkEnabled = false;
}

/* Output: send one pose message to the hand, framed with the sync bytes */
void sendPoseMsg(pose_msg msg) {
  uint8_t buf[POSE_MSG_SIZE];
  encodePoseMsg(msg, buf);
  Serial1.write(WIRED_SYNC1);
  Serial1.write(WIRED_SYNC2);
  Serial1.write(buf, POSE_MSG_SIZE);
}
#endif

#endif // WIRED_LINK

/* ---------- flex sensors (from glove/glove_utils.ino) ---------- */

/* Input processing: reads each flex sensor (averaging ADC_OVERSAMPLE readings) and low-pass filters it into flex[] */
void readFlex(uint16_t flex[]) {
  static bool primed = false;
  for (int i = 0; i < NUM_FINGERS; i++) {
    unsigned long sum = 0;
    for (int k = 0; k < ADC_OVERSAMPLE; k++) {
      sum += analogRead(FLEX_PINS[i]);
    }
    uint16_t reading = (uint16_t) (sum / ADC_OVERSAMPLE);
    flex[i] = primed ? (uint16_t) ((long) flex[i] + ((long) reading - (long) flex[i]) / (1 << SMOOTH_SHIFT)) : reading;
  }
  primed = true;
}

/* ---------- calibration storage (EEPROM), so a reset doesn't force recalibration ---------- */

typedef struct {
  uint32_t magic;
  calibration cal;
  uint8_t crc;
} saved_calibration;

const uint32_t CAL_MAGIC = 0x52484331; // change to discard saved calibrations
const int CAL_ADDR = 0;

/* Reads the saved calibration into *cal; false if none was saved or it is corrupted */
bool loadCalibration(calibration* cal) {
  saved_calibration saved;
  EEPROM.get(CAL_ADDR, saved);
  if (saved.magic != CAL_MAGIC) {
    return false;
  }
  if (crc8((const uint8_t*) &saved.cal, sizeof(saved.cal)) != saved.crc) {
    return false;
  }
  *cal = saved.cal;
  return true;
}

#ifndef TESTING
/* Output: save the calibration so it survives a reset */
void saveCalibration(calibration cal) {
  saved_calibration saved;
  saved.magic = CAL_MAGIC;
  saved.cal = cal;
  saved.crc = crc8((const uint8_t*) &saved.cal, sizeof(saved.cal));
  EEPROM.put(CAL_ADDR, saved);
}
#endif

/* ---------- status LED (from glove/glove_utils.ino) ---------- */

static led_mode ledMode = LED_OFF;

#ifndef TESTING
/* Output: choose the LED pattern */
void setLed(led_mode mode) {
  ledMode = mode;
}
#endif

/* Drives the LED for the current pattern; called every loop */
void updateLed(unsigned long mils) {
  bool on;
  switch (ledMode) {
    case LED_ON: on = true; break;
    case LED_BLINK_SLOW: on = (mils / 500) % 2; break;
    case LED_BLINK_FAST: on = (mils / 100) % 2; break;
    default: on = false;
  }
  digitalWrite(LED_PIN, on ? HIGH : LOW);
}

/* ---------- LED matrix (12 x 8 on the UNO R4 WiFi) ---------- */

#if USE_MATRIX
#include "Arduino_LED_Matrix.h"
ArduinoLEDMatrix matrix;
#endif

static uint8_t frame[8][12];

// 3 x 5 font: each glyph is 5 rows of 3 bits (bit 2 = left column)
static const uint8_t DIGITS[10][5] = {
  {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
  {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
};
static const uint8_t GLYPH_G[5] = {7, 4, 5, 5, 7};
static const uint8_t GLYPH_O[5] = {7, 5, 5, 5, 7};
static const uint8_t GLYPH_C[5] = {7, 4, 4, 4, 7};
static const uint8_t GLYPH_L[5] = {4, 4, 4, 4, 7};
static const uint8_t GLYPH_D[5] = {6, 5, 5, 5, 6};
static const uint8_t GLYPH_Q[5] = {7, 1, 2, 0, 2}; // "?"

// 5 x 5 move icons (bit 4 = left column)
static const uint8_t ICONS[4][5] = {
  {0x0E, 0x1F, 0x1F, 0x1F, 0x0E}, // rock: filled ball
  {0x1F, 0x11, 0x11, 0x11, 0x1F}, // paper: sheet
  {0x11, 0x0A, 0x04, 0x0A, 0x11}, // scissors: X
  {0x0E, 0x11, 0x02, 0x04, 0x04}, // none: ?
};
static const uint8_t GLYPH_W[5] = {0x11, 0x11, 0x15, 0x15, 0x0A}; // 5 wide

/* Draws a w-wide glyph (rows of w bits, leftmost = highest bit) at column x, row y */
static void drawGlyph(const uint8_t* rows, int w, int x, int y) {
  for (int r = 0; r < 5; r++) {
    for (int c = 0; c < w; c++) {
      if (rows[r] & (1 << (w - 1 - c))) {
        int px = x + c;
        int py = y + r;
        if (px >= 0 && px < 12 && py >= 0 && py < 8) {
          frame[py][px] = 1;
        }
      }
    }
  }
}

/* Draws a 0-9 digit (larger values show 9) at column x */
static void drawDigit(int d, int x) {
  if (d > 9) {
    d = 9;
  }
  if (d < 0) {
    d = 0;
  }
  drawGlyph(DIGITS[d], 3, x, 1);
}

/* Starts the matrix (call before initBLE) */
void initDisplay() {
#if USE_MATRIX
  matrix.begin();
#endif
}

static const char* const OUTCOME_TEXT[] = {"draw", "you win", "AI wins", "no throw"};

#ifndef TESTING
/*
 * Output: draws one screen on the LED matrix and prints the same thing to Serial.
 * kind and a, b as described for disp_kind in rps_core.h. Scores above 9 show as 9
 * on the matrix (Serial shows the real numbers).
 */
void showDisplay(disp_kind kind, int a, int b) {
  memset(frame, 0, sizeof(frame));
  switch (kind) {
    case DISP_CAL:
    drawGlyph(GLYPH_C, 3, 2, 1);
    drawDigit(a + 1, 7);
    Serial.println(a == 0 ? "Calibrate: hold your hand flat, press the button" : "Calibrate: make a fist, press the button");
    break;
    case DISP_WAIT:
    frame[4][3] = frame[4][6] = frame[4][9] = 1;
    Serial.println("Waiting for the hand...");
    break;
    case DISP_READY:
    case DISP_SCORE:
    drawDigit(a, 1);
    frame[3][5] = frame[3][6] = 1; // dash
    drawDigit(b, 8);
    Serial.print(kind == DISP_READY ? "Ready (press the button or point for 1 s). Score you " : "Score you ");
    Serial.print(a);
    Serial.print(" - AI ");
    Serial.println(b);
    break;
    case DISP_COUNT:
    drawDigit(a, 4);
    Serial.println(a);
    break;
    case DISP_GO:
    drawGlyph(GLYPH_G, 3, 2, 1);
    drawGlyph(GLYPH_O, 3, 7, 1);
    Serial.println("GO!");
    break;
    case DISP_MOVES:
    drawGlyph(ICONS[a], 5, 0, 1);
    drawGlyph(ICONS[b], 5, 7, 1);
    Serial.print("You: ");
    Serial.print(moveName((rps_move) a));
    Serial.print("  AI: ");
    Serial.println(moveName((rps_move) b));
    break;
    case DISP_RESULT:
    if (a == OUT_PLAYER) {
      drawGlyph(GLYPH_W, 5, 3, 1);
    } else if (a == OUT_AI) {
      drawGlyph(GLYPH_L, 3, 4, 1);
    } else if (a == OUT_DRAW) {
      drawGlyph(GLYPH_D, 3, 4, 1);
    } else {
      drawGlyph(GLYPH_Q, 3, 4, 1);
    }
    Serial.println(OUTCOME_TEXT[a]);
    break;
  }
#if USE_MATRIX
  matrix.renderBitmap(frame, 8, 12);
#endif
}

static const char* const PREDICTOR_NAMES[] = {"frequency", "after-move", "after-two", "after-result", "win-stay/lose-shift", "beat-AI"};

/* Output (instrumentation): one Serial line per round with the fairness timestamps */
void reportRound(const full_state* s) {
  Serial.print("ROUND ");
  Serial.print(s->round);
  Serial.print(" you=");
  Serial.print(moveName(s->playerMove));
  Serial.print(" ai=");
  Serial.print(moveName(s->aiMove));
  Serial.print(" -> ");
  Serial.print(OUTCOME_TEXT[s->outcome]);
  Serial.print(" | score ");
  Serial.print(s->scorePlayer);
  Serial.print("-");
  Serial.print(s->scoreAi);
  Serial.print(" draws ");
  Serial.print(s->draws);
  Serial.print(" | AI used ");
  Serial.print(s->ai.used >= 0 ? PREDICTOR_NAMES[s->ai.used] : "random");
  Serial.print(" | AI committed ");
  Serial.print(s->goMs - s->commitMs);
  Serial.print(" ms before GO; your shape formed GO+");
  Serial.print(s->heldSinceMs >= s->goMs ? s->heldSinceMs - s->goMs : 0);
  Serial.print(" ms (");
  Serial.print(moveName(s->heldMove));
  Serial.print("), locked GO+");
  Serial.print(s->lockMs - s->goMs);
  Serial.println(" ms; hand revealed at the lock");
}
#endif

/* ---------- watchdog (from glove/wdt.ino) ---------- */

/* Sets up the RA4M1 watchdog to reset the board after about 5.6 s without a pet */
void initWDT() {
  R_WDT->WDTCR = (0b11 << R_WDT_WDTCR_TOPS_Pos) | (0b1000 << R_WDT_WDTCR_CKS_Pos) |
                 (0b11 << R_WDT_WDTCR_RPES_Pos) | (0b11 << R_WDT_WDTCR_RPSS_Pos);
  R_DEBUG->DBGSTOPCR_b.DBGSTOP_WDT = 0;
  R_WDT->WDTSR = 0;
  R_WDT->WDTRCR = (1 << R_WDT_WDTRCR_RSTIRQS_Pos);
}

/* Pets the watchdog; called once per loop() and nowhere else */
void petWDT() {
  R_WDT->WDTRR = 0x00;
  R_WDT->WDTRR = 0xFF;
}
