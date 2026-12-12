// rps/rps.ino
// Rock-paper-scissors game mode for the glove board.
// Upload this sketch to the glove's Arduino instead of glove/glove.ino. The hand
// runs its normal code unchanged: this sketch advertises the same Bluetooth
// service and sends the AI's move as ordinary pose messages.
//
// How to play: calibrate if asked (flat hand + button, fist + button), wait for
// the hand to connect, then press the button to start each round. The LED
// matrix counts 3-2-1-GO; throw at GO and hold your shape briefly.
//
// Game logic, AI and state machine: rps_core.cpp (tested by rps_tests.cpp and
// on a laptop with rps/sim). This file and rps_io.ino are the hardware glue.
#include "rps.h"

/* Set by the button ISR, read and cleared in loop() with interrupts off */
volatile bool buttonFlag = false;

full_state fs;

void setup() {
  Serial.begin(115200);

#ifdef TESTING
  while (!Serial);
  testAll();
  while (true);
#endif

  pinMode(LED_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  analogReadResolution(ADC_BITS);
  attachInterrupt(digitalPinToInterrupt(BUTTON_PIN), buttonISR, FALLING);

  initDisplay();
  initBLE();

  calibration saved;
  bool hasCal = loadCalibration(&saved);
  // Holding the button while the board starts (or resets) skips the saved
  // calibration, so you can calibrate again
  if (hasCal && digitalRead(BUTTON_PIN) == LOW) {
    hasCal = false;
    Serial.println("RPS: button held at start, ignoring the saved calibration. Release it.");
    while (digitalRead(BUTTON_PIN) == LOW) {
      delay(10);  // wait for release (the watchdog isn't started yet)
    }
    delay(300);           // let the release bounce settle
    buttonFlag = false;   // the release must not count as the first calibration press
  }
  uint32_t seed = ((uint32_t) analogRead(NOISE_PIN) << 16) ^ micros() ^ 0x5EED5EEDu;
  fs = initState(hasCal, saved, seed, millis());
  Serial.println(hasCal ? "RPS: loaded saved calibration" : "RPS: calibrate (flat hand + button, fist + button)");

  initWDT();
  petWDT(); // first pet starts the watchdog
}

void loop() {
  static uint16_t flex[NUM_FINGERS] = {0};
  static unsigned long lastTickMs = 0;
  static unsigned long maxLoopMs = 0;
  unsigned long loopStart = millis();

  petWDT();
  pollLink();

  noInterrupts();
  bool button = buttonFlag;
  buttonFlag = false;
  interrupts();

  // 10 ms sample tick from millis() (this sketch leaves the GPT timers to the LED matrix library)
  unsigned long now = millis();
  bool tick = now - lastTickMs >= RPS_TICK_MS;
  if (tick) {
    lastTickMs = (now - lastTickMs > 5 * RPS_TICK_MS) ? now : lastTickMs + RPS_TICK_MS;
    readFlex(flex);
  }

  fsm_state prevState = fs.state;
  full_state before = fs;
  fs = updateSM(fs, tick, flex, button, isLinkUp(), takeAck(), millis());
  if (button && before.state == s_CALIBRATE) {
    printCalibrationPress(before, flex);
  }
  if (tick && fs.state == s_THROW) {
    printThrowBends(flex);
  }
  updateLed(millis());

  if (fs.state != prevState) {
    Serial.print("State ");
    Serial.print(prevState);
    Serial.print(" -> ");
    Serial.println(fs.state);
  }

  unsigned long loopMs = millis() - loopStart;
  if (loopMs > maxLoopMs) {
    maxLoopMs = loopMs;
    Serial.print("Max loop time: ");
    Serial.print(maxLoopMs);
    Serial.println(" ms");
  }
}

/*
 * Prints what a calibration press recorded. For the fist press, prints each
 * finger's flat-to-fist change and which ones are below MIN_CAL_SPAN.
 * Inputs: the state before the press and the readings used. Output: Serial only.
 */
void printCalibrationPress(full_state before, const uint16_t flex[]) {
  Serial.print(before.calStep == 0 ? "Flat recorded:" : "Fist readings:");
  for (int i = 0; i < NUM_FINGERS; i++) {
    Serial.print(" ");
    Serial.print(flex[i]);
  }
  Serial.println();
  if (before.calStep != 1) {
    return;
  }
  bool ok = calValid(before.cal.flat, flex);
  Serial.print(ok ? "Accepted. Change per finger:" : "Rejected (each finger needs a change of 500). Change per finger:");
  const char* names[NUM_FINGERS] = {"thumb", "index", "middle", "ring", "pinky"};
  for (int i = 0; i < NUM_FINGERS; i++) {
    long d = (long) flex[i] - (long) before.cal.flat[i];
    if (d < 0) d = -d;
    Serial.print(" ");
    Serial.print(names[i]);
    Serial.print("=");
    Serial.print(d);
    if (d < MIN_CAL_SPAN) Serial.print("(too small)");
  }
  Serial.println();
}

/*
 * While a throw is being read: prints each finger's bend (0 flat .. 1000 fist)
 * and what it counts as (S straight <= 350, B bent >= 600, ? in between), every 100 ms.
 * Input: the readings. Output: Serial only.
 */
void printThrowBends(const uint16_t flex[]) {
  static unsigned long lastPrintMs = 0;
  unsigned long now = millis();
  if (now - lastPrintMs < 100) {
    return;
  }
  lastPrintMs = now;
  const char* names[NUM_FINGERS] = {"thumb", "index", "middle", "ring", "pinky"};
  Serial.print("bend:");
  for (int i = 0; i < NUM_FINGERS; i++) {
    Serial.print(" ");
    Serial.print(names[i]);
    Serial.print("=");
    Serial.print(normalizeBend(flex[i], fs.cal.flat[i], fs.cal.fist[i]));
    Serial.print(fs.fingers[i] == F_STRAIGHT ? "S" : (fs.fingers[i] == F_BENT ? "B" : "?"));
  }
  Serial.println();
}

/* ISR for the button (falling edge on BUTTON_PIN), with debounce. Only sets a flag. */
void buttonISR() {
  static unsigned long lastPressMs = 0;
  unsigned long t = millis();
  if (t - lastPressMs >= DEBOUNCE_MS) {
    buttonFlag = true;
    lastPressMs = t;
  }
}

#ifdef TESTING
/* Test output goes to the Serial Monitor */
void testPrint(const char* s) {
  Serial.print(s);
}
#endif
