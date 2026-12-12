// rps/sim/stub/Arduino.h
// Minimal stand-in for Arduino.h so the shared headers and rps_core.cpp
// compile on a laptop (g++). Only what those files use.
#pragma once
#include <stdint.h>
#include <stddef.h>
enum { A0 = 14, A1, A2, A3, A4, A5 };
