// rps/sim/test_main.cpp
// Runs the RPS unit tests on a laptop. Exit code 0 if every check passed.
#include <cstdio>
#include "../rps_core.h"

/* Prints test output to the terminal */
void testPrint(const char* s) {
  fputs(s, stdout);
}

int main() {
  return testAll() ? 0 : 1;
}
