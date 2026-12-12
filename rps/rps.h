// rps/rps.h
// Pins, constants and prototypes for the RPS sketch's hardware glue (rps.ino,
// rps_io.ino). The game itself is declared in rps_core.h.
#pragma once
#include <ArduinoBLE.h>
#include <EEPROM.h>
#include "rps_core.h"

#define USE_MATRIX 1 // set to 0 if the LED matrix interferes with Bluetooth; Serial still shows everything

/* Pins (flex sensor pins are in shared config.h) */
const int BUTTON_PIN = 2;  // button between D2 and GND, internal pull-up (same as the glove)
const int LED_PIN = LED_BUILTIN;
const int NOISE_PIN = A5;  // unconnected analog pin, read once to seed the AI's random generator

/* Signal processing (same values as glove.h) */
const uint8_t ADC_BITS = 14;
const uint8_t ADC_OVERSAMPLE = 4;
const uint8_t SMOOTH_SHIFT = 1;
const unsigned long DEBOUNCE_MS = 250; // the breadboard button bounces for up to ~160 ms

/* Interrupts (rps.ino) */
void buttonISR();
void printCalibrationPress(full_state before, const uint16_t flex[]);
void printThrowBends(const uint16_t flex[]);

/* Bluetooth (rps_io.ino) */
void initBLE();
void pollLink();
bool isLinkUp();
bool takeAck();

/* Sensors, calibration, LED, display (rps_io.ino) */
void readFlex(uint16_t flex[]);
bool loadCalibration(calibration* cal);
void updateLed(unsigned long mils);
void initDisplay();

/* Watchdog (rps_io.ino) */
void initWDT();
void petWDT();
