// rps/sim/rps_stress.cpp
// Closed-loop stress test of the RPS game: the real state machine (rps_core.cpp)
// runs against simulated players whose fingers move with human-like timing,
// noisy flex sensors (raw ADC values + the glove's smoothing filter), and a
// Bluetooth link with ACKs and occasional dropouts. Checks invariants every
// step and reports how often throws are read correctly.
// Build and run from rps/: see README.md
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../rps_core.h"

/* ---------- random numbers ---------- */
static uint64_t rs = 0x1234567;
static double urand() { // [0, 1)
  rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17;
  return (double) (rs >> 11) / 9007199254740992.0;
}
static double nrand(double mu, double sigma) {
  double u1 = urand() + 1e-12, u2 = urand();
  return mu + sigma * sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

/* ---------- outputs: recorded and checked ---------- */
static unsigned long simNow = 0;
static long lastSendMs = -1;
static unsigned long maxGapLinked = 0;
static uint16_t lastSeq = 0;
static bool haveSeq = false;
static long violations = 0;
static long sends = 0;
static long reports = 0;
static bool linkedForGap = false;

static void violation(const char* what) {
  violations++;
  if (violations <= 10) printf("  VIOLATION at %lu ms: %s\n", simNow, what);
}

void startAdvertising() {}
void stopRadio() { haveSeq = false; }
void saveCalibration(calibration) {}
void setLed(led_mode) {}
void showDisplay(disp_kind, int, int) {}
void reportRound(const full_state*) { reports++; }
void sendPoseMsg(pose_msg msg) {
  sends++;
  for (int i = 0; i < NUM_FINGERS; i++) {
    if (msg.finger[i] > FINGER_MAX) violation("finger value out of range");
  }
  if (haveSeq && msg.seq != (uint16_t) (lastSeq + 1)) violation("seq not consecutive");
  lastSeq = msg.seq;
  haveSeq = true;
  if (lastSendMs >= 0 && linkedForGap) {
    unsigned long gap = simNow - (unsigned long) lastSendMs;
    if (gap > maxGapLinked) maxGapLinked = gap;
  }
  lastSendMs = (long) simNow;
}

/* ---------- simulated player and sensors ---------- */
// Raw ADC per finger for flat and fist (some sensors read lower when bent)
static const int RAW_FLAT[NUM_FINGERS] = {7000, 6500, 9000, 7200, 6800};
static const int RAW_FIST[NUM_FINGERS] = {9500, 9400, 6000, 9800, 9100};

// Fingers do not move together: each starts up to 80 ms apart and moves at its own speed
struct Hand {
  double from[NUM_FINGERS], to[NUM_FINGERS];
  unsigned long startMs, durMs;
  unsigned long offs[NUM_FINGERS], durs[NUM_FINGERS];
  void stagger() {
    for (int i = 0; i < NUM_FINGERS; i++) {
      offs[i] = (unsigned long) (urand() * 80);
      durs[i] = (unsigned long) (durMs * (0.7 + 0.6 * urand()));
    }
  }
  double at(int i, unsigned long t) const {
    unsigned long s = startMs + offs[i], d = durs[i] ? durs[i] : 1;
    if (t <= s) return from[i];
    if (t >= s + d) return to[i];
    double a = (double) (t - s) / d;
    return from[i] + a * (to[i] - from[i]);
  }
};

/* True finger bend (0..1000) a person shows for a move; relaxed players bend less */
static void target(rps_move m, double relax, double out[NUM_FINGERS]) {
  double bent = 1000 - relax * 350 + nrand(0, 30);   // a relaxed fist only reaches ~650
  double straight = relax * 250 + fabs(nrand(0, 30));
  for (int i = 0; i < NUM_FINGERS; i++) {
    double b = bent + nrand(0, 25), s = straight + fabs(nrand(0, 25));
    if (m == MOVE_ROCK) out[i] = b;
    else if (m == MOVE_PAPER) out[i] = s;
    else if (m == MOVE_SCISSORS) out[i] = (i == 1 || i == 2) ? s : b;
    else out[i] = 450 + nrand(0, 40); // half curled, resting
    if (out[i] < 0) out[i] = 0;
    if (out[i] > 1000) out[i] = 1000;
  }
}

enum RestStyle { PUMP_FIST, REST_OPEN, REST_HALF };

struct Scenario {
  const char* name;
  RestStyle rest;
  double throwMeanMs;  // when the player starts forming the throw, relative to GO
  double throwSdMs;
  double relax;        // 0 = crisp shapes, 1 = lazy
  double linkDropPerRound;
};

struct Result {
  long rounds, correct, wrong, noThrow, dropped;
};

static Result run(const Scenario& sc, int nRounds) {
  Result res = {0, 0, 0, 0, 0};
  calibration cal;
  for (int i = 0; i < NUM_FINGERS; i++) {
    cal.flat[i] = RAW_FLAT[i];
    cal.fist[i] = RAW_FIST[i];
  }
  simNow = 0;
  lastSendMs = -1;
  haveSeq = false;
  full_state fs = initState(true, cal, 777, 0);
  uint16_t flex[NUM_FINGERS];
  double filt[NUM_FINGERS];
  bool primed = false;
  Hand hand = {};
  double rest[NUM_FINGERS];
  target(sc.rest == PUMP_FIST ? MOVE_ROCK : (sc.rest == REST_OPEN ? MOVE_PAPER : MOVE_NONE), sc.relax, rest);
  for (int i = 0; i < NUM_FINGERS; i++) hand.from[i] = hand.to[i] = rest[i];

  bool linkUp = true;
  unsigned long linkBackMs = 0;
  unsigned long lastAckMs = 0;
  unsigned long nextTick = 10;
  unsigned long readySince = 0;
  rps_move intended = MOVE_NONE;
  bool throwPlanned = false;
  unsigned long throwAt = 0;
  fsm_state prev = fs.state;
  rps_move committed = MOVE_NONE;
  bool dropThisRound = false;
  unsigned long dropAt = 0;
  int started = 0;

  for (simNow = 1; res.rounds + res.dropped < nRounds && simNow < 50000000UL; simNow++) {
    // Link: occasional dropouts mid-round; the hand reconnects 1-2 s later
    if (dropThisRound && simNow == dropAt) {
      linkUp = false;
      linkBackMs = simNow + 1000 + (unsigned long) (urand() * 1000);
      dropThisRound = false;
    }
    if (!linkUp && simNow >= linkBackMs) linkUp = true;
    bool ack = false;
    if (linkUp && fs.state >= s_READY && simNow - lastAckMs >= 100) { // the hand ACKs every 100 ms
      ack = urand() > 0.02;   // 2% of ACKs lost
      lastAckMs = simNow;
    }

    // Player: presses the button 300-900 ms after READY; plans a throw around GO
    bool button = false;
    if (fs.state == s_READY && simNow - readySince >= 300 + (unsigned long) (started * 37 % 600)) {
      button = true;
      intended = (rps_move) (urand() * 3);
      throwPlanned = false;
      dropThisRound = urand() < sc.linkDropPerRound;
      dropAt = simNow + 200 + (unsigned long) (urand() * 3000);
    }
    if (fs.state == s_THROW && !throwPlanned) {
      throwPlanned = true;
      double start = nrand(sc.throwMeanMs, sc.throwSdMs);
      long st = (long) fs.goMs + (long) start;
      throwAt = st < 0 ? 0 : (unsigned long) st;
      // the throw motion starts from wherever the fingers are now
      for (int i = 0; i < NUM_FINGERS; i++) hand.from[i] = hand.at(i, simNow);
      target(intended, sc.relax, hand.to);
      hand.startMs = throwAt > simNow ? throwAt : simNow;
      hand.durMs = 120 + (unsigned long) (urand() * 130);
      hand.stagger();
    }
    if (fs.state == s_READY && prev == s_REVEAL) { // back to rest pose between rounds
      for (int i = 0; i < NUM_FINGERS; i++) hand.from[i] = hand.at(i, simNow);
      target(sc.rest == PUMP_FIST ? MOVE_PAPER : (sc.rest == REST_OPEN ? MOVE_PAPER : MOVE_NONE), sc.relax, hand.to);
      hand.startMs = simNow + 300;
      hand.durMs = 300;
      hand.stagger();
    }
    if (fs.state == s_COUNTDOWN && prev == s_READY && sc.rest == PUMP_FIST) { // pumping a fist
      for (int i = 0; i < NUM_FINGERS; i++) hand.from[i] = hand.at(i, simNow);
      target(MOVE_ROCK, sc.relax, hand.to);
      hand.startMs = simNow;
      hand.durMs = 300;
      hand.stagger();
    }

    // Sensors: every 10 ms tick, raw ADC with noise, then the glove's smoothing filter
    bool tick = simNow >= nextTick;
    if (tick) {
      nextTick += 10;
      for (int i = 0; i < NUM_FINGERS; i++) {
        double b = hand.at(i, simNow);
        double raw = RAW_FLAT[i] + b / 1000.0 * (RAW_FIST[i] - RAW_FLAT[i]) + nrand(0, 60);
        filt[i] = primed ? filt[i] + (raw - filt[i]) / 2 : raw;
        flex[i] = (uint16_t) (filt[i] < 0 ? 0 : filt[i]);
      }
      primed = true;
    }

    linkedForGap = fs.state >= s_READY;
    fs = updateSM(fs, tick, flex, button, linkUp, ack, simNow);

    // Invariants
    if (prev == s_READY && fs.state == s_COUNTDOWN) {
      committed = fs.aiMove;
      started++;
    }
    if ((fs.state == s_COUNTDOWN || fs.state == s_THROW) && fs.aiMove != committed) violation("AI move changed after commit");
    if (fs.state == s_COUNTDOWN || fs.state == s_THROW) {
      for (int i = 0; i < NUM_FINGERS; i++) {
        if (fs.pose[i] != FINGER_MAX) violation("hand revealed something before the throw locked");
      }
    }
    if (fs.state == s_REVEAL && prev == s_THROW) {
      if (fs.playerMove == MOVE_NONE) res.noThrow++;
      else if (fs.playerMove == intended) res.correct++;
      else res.wrong++;
      res.rounds++;
    }
    if (fs.state == s_CONNECT && prev >= s_COUNTDOWN && prev <= s_THROW) res.dropped++;
    if (fs.state == s_READY && prev != s_READY) readySince = simNow;
    if (fs.state == s_CONNECT && prev >= s_READY) lastSendMs = -1; // gap check restarts after reconnect
    if (fs.state == s_CONNECT) lastAckMs = 0;
    prev = fs.state;
  }
  return res;
}

int main() {
  Scenario scs[] = {
    {"crisp, throws on the beat", PUMP_FIST, 0, 80, 0.0, 0.03},
    {"pumps fist, throws 150 ms late", PUMP_FIST, 150, 80, 0.2, 0.03},
    {"pumps fist, slow reactor (300 ms)", PUMP_FIST, 300, 100, 0.3, 0.03},
    {"rests open, on the beat", REST_OPEN, 0, 100, 0.2, 0.03},
    {"rests half-curled, 100 ms late", REST_HALF, 100, 100, 0.3, 0.03},
    {"lazy shapes (relax 0.6)", PUMP_FIST, 50, 100, 0.6, 0.0},
    {"very lazy shapes (relax 0.9)", PUMP_FIST, 50, 100, 0.9, 0.0},
    {"early anticipator (-150 ms)", PUMP_FIST, -150, 80, 0.2, 0.03},
  };
  printf("Closed-loop stress test: 2000 rounds per scenario\n");
  printf("%-38s %8s %8s %8s %8s\n", "scenario", "correct", "wrong", "nothrow", "dropped");
  for (const Scenario& sc : scs) {
    Result r = run(sc, 2000);
    double n = (double) r.rounds;
    printf("%-38s %7.1f%% %7.1f%% %7.1f%% %8ld\n", sc.name, 100 * r.correct / n, 100 * r.wrong / n,
           100 * r.noThrow / n, r.dropped);
  }
  printf("\nLongest gap between pose messages while linked: %lu ms (hand failsafe at %lu ms)\n", maxGapLinked, FAILSAFE_MS);
  printf("Messages sent: %ld, rounds logged: %ld, invariant violations: %ld\n", sends, reports, violations);
  return violations == 0 && maxGapLinked < FAILSAFE_MS ? 0 : 1;
}
