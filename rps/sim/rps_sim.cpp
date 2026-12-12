// rps/sim/rps_sim.cpp
// Plays the glove's AI (rps_core.cpp, the same code that runs on the Arduino)
// against simulated players and prints how often it wins.
// Build and run from rps/: see README.md
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../rps_core.h"

// Output functions the core declares; the simulator never calls the game SM.
void startAdvertising() {}
void stopRadio() {}
void sendPoseMsg(pose_msg) {}
void saveCalibration(calibration) {}
void setLed(led_mode) {}
void showDisplay(disp_kind, int, int) {}
void reportRound(const full_state*) {}

static uint32_t rngState = 12345;
/* Random number in [0, n) for the simulated players (separate from the AI's generator) */
static int rnd(int n) {
  rngState ^= rngState << 13;
  rngState ^= rngState >> 17;
  rngState ^= rngState << 5;
  return (int) (rngState % (uint32_t) n);
}

/* What a simulated player knows: its own last move, the AI's last move, the last result */
struct History {
  int round;
  rps_move myLast;
  rps_move aiLast;
  rps_outcome lastResult; // from the player's side: OUT_PLAYER = I won
};

typedef rps_move (*player_fn)(const History& h);

/* Uniformly random: the AI cannot beat this on average */
static rps_move pRandom(const History&) {
  return (rps_move) rnd(3);
}

/* Beginner bias: 50% rock, 25% paper, 25% scissors */
static rps_move pRockHeavy(const History&) {
  int r = rnd(4);
  return r < 2 ? MOVE_ROCK : (r == 2 ? MOVE_PAPER : MOVE_SCISSORS);
}

/* Person-like: win -> stay, lose -> next move (R->P->S), draw -> random; 30% random anyway */
static rps_move pWSLS(const History& h) {
  if (h.round == 0 || rnd(100) < 30 || h.lastResult == OUT_DRAW) {
    return (rps_move) rnd(3);
  }
  return h.lastResult == OUT_PLAYER ? h.myLast : beats(h.myLast);
}

/* Cycles rock, paper, scissors with 20% noise */
static rps_move pCycle(const History& h) {
  if (h.round == 0 || rnd(100) < 20) {
    return (rps_move) rnd(3);
  }
  return beats(h.myLast);
}

/* Throws what beats the AI's last move, 25% noise */
static rps_move pBeatAI(const History& h) {
  if (h.round == 0 || rnd(100) < 25) {
    return (rps_move) rnd(3);
  }
  return beats(h.aiLast);
}

/* Changes strategy halfway: rock-heavy for the first half, then cycling */
static int switchAt = 0;
static rps_move pSwitcher(const History& h) {
  return h.round < switchAt ? pRockHeavy(h) : pCycle(h);
}

struct Tally {
  long ai, player, draw;
};

/* Plays `matches` separate matches of `rounds` rounds each against a fresh AI */
static Tally play(player_fn player, int matches, int rounds) {
  Tally t = {0, 0, 0};
  for (int m = 0; m < matches; m++) {
    rps_ai ai;
    aiInit(&ai, 0xC0FFEEu + (uint32_t) m * 7919u);
    History h = {0, MOVE_NONE, MOVE_NONE, OUT_NO_THROW};
    switchAt = rounds / 2;
    for (int r = 0; r < rounds; r++) {
      h.round = r;
      rps_move a = aiChoose(&ai);   // the AI commits first...
      rps_move p = player(h);       // ...then the player throws
      rps_outcome o = judge(p, a);
      aiUpdate(&ai, p, a);
      if (o == OUT_AI) t.ai++;
      else if (o == OUT_PLAYER) t.player++;
      else t.draw++;
      h.myLast = p;
      h.aiLast = a;
      h.lastResult = o;
    }
  }
  return t;
}

int main() {
  struct { const char* name; player_fn fn; } players[] = {
    {"random", pRandom},
    {"rock-heavy beginner", pRockHeavy},
    {"win-stay lose-shift", pWSLS},
    {"cycler R->P->S", pCycle},
    {"beats AI's last move", pBeatAI},
    {"switcher (rock-heavy, then cycler)", pSwitcher},
  };
  const int lengths[] = {20, 50, 200};
  printf("AI results vs simulated players (1000 matches per cell; win / draw / loss %%, AI's view)\n");
  printf("%-36s", "player");
  for (int len : lengths) printf(" | %3d rounds        ", len);
  printf("\n");
  for (auto& p : players) {
    printf("%-36s", p.name);
    for (int len : lengths) {
      Tally t = play(p.fn, 1000, len);
      double n = (double) (t.ai + t.player + t.draw);
      printf(" | %4.1f / %4.1f / %4.1f", 100 * t.ai / n, 100 * t.draw / n, 100 * t.player / n);
    }
    printf("\n");
  }
  return 0;
}
