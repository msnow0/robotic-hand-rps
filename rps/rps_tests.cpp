// rps/rps_tests.cpp
// Unit tests for the RPS game: mocks record every output call,
// then each test sets a start state and inputs, runs updateSM once and checks
// the end state, the state variables and the outputs.
// Runs on the board (uncomment #define TESTING in rps_core.h) or on a laptop
// (see README.md), from the same file.
#include "rps_core.h"

#ifdef TESTING
#include <stdio.h>
#include <string.h>

/* ---------- mocks: record what the outputs were asked to do ---------- */

struct Calls {
  int advertise, stopRadio, sent, saved, reports, displays;
  pose_msg lastMsg;
  disp_kind lastDisp;
  int lastDispA, lastDispB;
  int led;
};
static Calls calls;

static void resetCalls() {
  memset(&calls, 0, sizeof(calls));
  calls.led = -1;
  calls.lastDisp = (disp_kind) -1;
}

void startAdvertising() { calls.advertise++; }
void stopRadio() { calls.stopRadio++; }
void sendPoseMsg(pose_msg msg) { calls.sent++; calls.lastMsg = msg; }
void saveCalibration(calibration) { calls.saved++; }
void setLed(led_mode mode) { calls.led = mode; }
void showDisplay(disp_kind kind, int a, int b) {
  calls.displays++;
  calls.lastDisp = kind;
  calls.lastDispA = a;
  calls.lastDispB = b;
}
void reportRound(const full_state*) { calls.reports++; }

/* ---------- helpers ---------- */

static int failures = 0;
static int checks = 0;
static char buf[160];

/* Records one check; prints the test name and what failed */
static void check(bool ok, const char* test, const char* what) {
  checks++;
  if (!ok) {
    failures++;
    snprintf(buf, sizeof(buf), "FAIL %s: %s\n", test, what);
    testPrint(buf);
  }
}

// Calibrated so a raw reading equals its finger value: flat = 0, fist = FINGER_MAX
static calibration unitCal() {
  calibration c;
  for (int i = 0; i < NUM_FINGERS; i++) {
    c.flat[i] = 0;
    c.fist[i] = FINGER_MAX;
  }
  return c;
}

/* A linked state at time t, in state s, with nothing in progress */
static full_state linkedState(fsm_state s, unsigned long t) {
  full_state fs = initState(true, unitCal(), 1234, t);
  fs.state = s;
  fs.lastAckMs = t;
  fs.stateMs = t;
  return fs;
}

/* Flex readings for a hand shape (thumb, index, middle, ring, pinky) */
static void shape(uint16_t f[NUM_FINGERS], uint16_t t, uint16_t i, uint16_t m, uint16_t r, uint16_t p) {
  f[0] = t; f[1] = i; f[2] = m; f[3] = r; f[4] = p;
}

static const uint16_t B = FINGER_MAX; // bent
static const uint16_t S = 0;          // straight

/* ---------- rules and recognition ---------- */

static void testRules() {
  const char* T = "rules";
  check(beats(MOVE_ROCK) == MOVE_PAPER, T, "paper beats rock");
  check(beats(MOVE_PAPER) == MOVE_SCISSORS, T, "scissors beats paper");
  check(beats(MOVE_SCISSORS) == MOVE_ROCK, T, "rock beats scissors");
  for (int p = 0; p < 3; p++) {
    for (int a = 0; a < 3; a++) {
      rps_outcome o = judge((rps_move) p, (rps_move) a);
      rps_outcome want = p == a ? OUT_DRAW : ((rps_move) p == beats((rps_move) a) ? OUT_PLAYER : OUT_AI);
      check(o == want, T, "judge table");
    }
  }
  check(judge(MOVE_NONE, MOVE_ROCK) == OUT_NO_THROW, T, "no throw is not scored");
}

static void testClassify() {
  const char* T = "classify";
  uint16_t f[NUM_FINGERS];
  shape(f, S, B, B, B, B); check(classifyThrow(f) == MOVE_ROCK, T, "rock");
  shape(f, B, B, B, B, B); check(classifyThrow(f) == MOVE_ROCK, T, "rock, thumb ignored");
  shape(f, S, S, S, S, S); check(classifyThrow(f) == MOVE_PAPER, T, "paper");
  shape(f, B, S, S, B, B); check(classifyThrow(f) == MOVE_SCISSORS, T, "scissors");
  shape(f, S, S, B, B, B); check(classifyThrow(f) == MOVE_NONE, T, "pointing is not a throw");
  shape(f, S, 500, 500, 500, 500); check(classifyThrow(f) == MOVE_NONE, T, "half bent is unsure");
  shape(f, S, BENT_MIN, BENT_MIN, BENT_MIN, BENT_MIN); check(classifyThrow(f) == MOVE_ROCK, T, "bent threshold inclusive");
  shape(f, S, STRAIGHT_MAX + 1, S, S, S); check(classifyThrow(f) == MOVE_NONE, T, "just above straight is unsure");
  // Property: every pose the hand shows is recognised as that move
  for (int m = 0; m < 3; m++) {
    poseFor((rps_move) m, f);
    check(classifyThrow(f) == (rps_move) m, T, "hand poses classify as themselves");
  }
}

/* ---------- AI ---------- */

static void testAI() {
  const char* T = "ai";
  rps_ai ai;
  aiInit(&ai, 99);
  check(aiChoose(&ai) <= MOVE_SCISSORS, T, "first move is a real move");
  check(ai.used == -1, T, "first move is random (no history)");
  // Always-rock player: after a few rounds the AI should play paper almost always
  int paper = 0;
  for (int r = 0; r < 40; r++) {
    rps_move a = aiChoose(&ai);
    if (r >= 20 && a == MOVE_PAPER) paper++;
    aiUpdate(&ai, MOVE_ROCK, a);
  }
  check(paper >= 16, T, "learns an always-rock player (>= 16 of last 20 paper)");
  // Win-stay prior: the player just won with scissors, so WSLS predicts scissors again
  aiInit(&ai, 7);
  aiUpdate(&ai, MOVE_SCISSORS, MOVE_PAPER); // player won
  aiChoose(&ai);
  check(ai.predicted[P_WSLS] == MOVE_SCISSORS, T, "win-stay prediction");
  aiUpdate(&ai, MOVE_SCISSORS, MOVE_ROCK);  // player lost
  aiChoose(&ai);
  check(ai.predicted[P_WSLS] == MOVE_ROCK, T, "lose-shift prediction (R->P->S)");
}

/* ---------- state machine transitions ---------- */

static void testStart() {
  resetCalls();
  full_state fs = initState(true, unitCal(), 1, 0);
  check(fs.state == s_CONNECT && calls.advertise == 1 && calls.lastDisp == DISP_WAIT, "start-2", "saved calibration -> CONNECT, advertising");
  resetCalls();
  calibration bad = {};
  fs = initState(false, bad, 1, 0);
  check(fs.state == s_CALIBRATE && calls.advertise == 0 && calls.lastDisp == DISP_CAL, "start-1", "no calibration -> CALIBRATE");
  resetCalls();
  fs = initState(true, bad, 1, 0);
  check(fs.state == s_CALIBRATE, "start-1", "invalid saved calibration -> CALIBRATE");
}

static void testCalibrate() {
  uint16_t flat[NUM_FINGERS] = {100, 100, 100, 100, 100};
  uint16_t fist[NUM_FINGERS] = {900, 900, 900, 900, 900};
  uint16_t weak[NUM_FINGERS] = {900, 900, 900, 900, 300};
  calibration bad = {};
  full_state fs = initState(false, bad, 1, 0);

  resetCalls();
  full_state r = updateSM(fs, false, flat, false, false, false, 10);
  check(r.state == s_CALIBRATE && r.calStep == 0, "1-1 (none)", "no button: stays");

  resetCalls();
  r = updateSM(fs, false, flat, true, false, false, 10);
  check(r.state == s_CALIBRATE && r.calStep == 1 && r.cal.flat[0] == 100, "1-1a", "flat recorded");

  resetCalls();
  full_state r2 = updateSM(r, false, weak, true, false, false, 20);
  check(r2.state == s_CALIBRATE && r2.calStep == 0 && calls.saved == 0, "1-1b", "small range rejected, start over");

  resetCalls();
  r2 = updateSM(r, false, fist, true, false, false, 20);
  check(r2.state == s_CONNECT && calls.saved == 1 && calls.advertise == 1 && r2.cal.fist[0] == 900, "1-2", "fist recorded, saved, advertising");
}

static void testConnect() {
  uint16_t f[NUM_FINGERS] = {0};
  full_state fs = initState(true, unitCal(), 1, 0);

  resetCalls();
  full_state r = updateSM(fs, true, f, false, false, false, 10);
  check(r.state == s_CONNECT && calls.sent == 0, "2-2 (none)", "no link: waits, sends nothing");

  resetCalls();
  r = updateSM(fs, false, f, false, true, false, 10);
  check(r.state == s_READY && r.lastAckMs == 10 && calls.lastDisp == DISP_READY, "2-3", "link up -> READY");

  resetCalls();
  r = updateSM(fs, false, f, true, true, false, 10);
  check(r.state == s_CALIBRATE && calls.stopRadio == 1, "2-1", "button -> recalibrate (wins over link)");
}

static void testLinkLoss() {
  uint16_t f[NUM_FINGERS] = {0};
  fsm_state linkedStates[] = {s_READY, s_COUNTDOWN, s_THROW, s_REVEAL};
  for (fsm_state s : linkedStates) {
    full_state fs = linkedState(s, 0);
    resetCalls();
    full_state r = updateSM(fs, true, f, false, false, false, 10);
    check(r.state == s_CONNECT && calls.advertise == 1 && calls.sent == 0, "x-2", "link down -> CONNECT");
    resetCalls();
    r = updateSM(fs, true, f, false, true, false, ACK_TIMEOUT_MS);
    check(r.state == s_CONNECT, "x-2", "no ACK for ACK_TIMEOUT_MS -> CONNECT");
    resetCalls();
    r = updateSM(fs, true, f, false, true, true, ACK_TIMEOUT_MS);
    check(r.state != s_CONNECT && r.lastAckMs == ACK_TIMEOUT_MS, "x-x", "ACK this pass keeps the link");
  }
}

static void testReadyAndStreaming() {
  uint16_t f[NUM_FINGERS] = {0};
  full_state fs = linkedState(s_READY, 0);

  resetCalls();
  full_state r = updateSM(fs, true, f, false, true, false, 10);
  check(r.state == s_READY && calls.sent == 0 && r.sampleCount == 1, "3-3", "first tick counts, no send");
  resetCalls();
  r = updateSM(r, true, f, false, true, false, 20);
  check(calls.sent == 1 && r.sampleCount == 0 && r.seq == fs.seq + 1, "3-3", "second tick sends one pose");
  check(calls.lastMsg.finger[1] == 0, "3-3", "READY pose is the open hand");

  resetCalls();
  r = updateSM(fs, false, f, true, true, false, 30);
  check(r.state == s_COUNTDOWN && r.aiMove <= MOVE_SCISSORS && r.commitMs == 30, "3-4a", "button -> COUNTDOWN, AI committed");
  check(calls.lastDisp == DISP_COUNT && calls.lastDispA == 3, "3-4a", "shows 3");
  check(r.pose[1] == FINGER_MAX, "3-4a", "hand makes a fist during countdown");

  // Pointing held START_POINT_MS starts a round hands-free
  uint16_t point[NUM_FINGERS];
  shape(point, S, S, B, B, B);
  r = updateSM(fs, true, point, false, true, true, 100);
  check(r.state == s_READY && r.pointing && r.pointSinceMs == 100, "3-3", "pointing starts its timer");
  full_state p2 = updateSM(r, true, point, false, true, true, 100 + START_POINT_MS - 10);
  check(p2.state == s_READY, "3-3 (none)", "pointing not held long enough yet");
  uint16_t rockShape[NUM_FINGERS];
  shape(rockShape, S, B, B, B, B);
  full_state p3 = updateSM(r, true, rockShape, false, true, true, 500);
  check(p3.state == s_READY && !p3.pointing, "3-3", "stopping pointing resets");
  resetCalls();
  p2 = updateSM(r, true, point, false, true, true, 100 + START_POINT_MS);
  check(p2.state == s_COUNTDOWN && calls.lastDisp == DISP_COUNT && p2.commitMs == 100 + START_POINT_MS, "3-4b", "pointing held -> COUNTDOWN, AI committed");
}

static void testCountdown() {
  uint16_t f[NUM_FINGERS] = {0};
  full_state fs = linkedState(s_COUNTDOWN, 0);
  fs.aiMove = MOVE_SCISSORS;
  poseFor(MOVE_ROCK, fs.pose); // as set by 3-4

  resetCalls();
  full_state r = updateSM(fs, false, f, false, true, true, COUNT_STEP_MS - 1);
  check(r.state == s_COUNTDOWN && calls.displays == 0, "4-4 (none)", "before 600 ms nothing changes");
  r = updateSM(fs, false, f, false, true, true, COUNT_STEP_MS);
  check(calls.lastDisp == DISP_COUNT && calls.lastDispA == 2 && r.countStep == 1, "4-4", "shows 2");
  resetCalls();
  r = updateSM(r, false, f, false, true, true, 2 * COUNT_STEP_MS);
  check(calls.lastDispA == 1 && r.countStep == 2, "4-4", "shows 1");
  resetCalls();
  r = updateSM(r, false, f, true, true, true, 3 * COUNT_STEP_MS);
  check(r.state == s_THROW && calls.lastDisp == DISP_GO && r.goMs == 3 * COUNT_STEP_MS, "4-5", "GO -> THROW");
  check(r.pose[1] == FINGER_MAX && r.pose[2] == FINGER_MAX, "4-5", "hand keeps its fist at GO (AI move hidden)");
  check(r.aiMove == MOVE_SCISSORS, "4-5", "button during countdown does not change the AI move");
}

/* Steps the SM with one tick every 10 ms from fs.stateMs+10 to `until`, glove holding f */
static full_state runTicks(full_state fs, const uint16_t f[NUM_FINGERS], unsigned long from, unsigned long until) {
  for (unsigned long t = from; t <= until && fs.state == s_THROW; t += 10) {
    fs = updateSM(fs, true, f, false, true, true, t);
  }
  return fs;
}

static void testThrow() {
  uint16_t rock[NUM_FINGERS], paper[NUM_FINGERS], pointy[NUM_FINGERS];
  shape(rock, S, B, B, B, B);
  shape(paper, S, S, S, S, S);
  shape(pointy, S, S, B, B, B);
  full_state fs = linkedState(s_THROW, 0);
  fs.aiMove = MOVE_SCISSORS;
  fs.goMs = 0;
  fs.heldMove = MOVE_NONE;
  fs.heldSinceMs = 0;
  poseFor(MOVE_ROCK, fs.pose);

  // Fist still held from the countdown (shape at GO = rock): counts only at SETTLE_MS
  full_state held = fs;
  held.heldMove = MOVE_ROCK; // as 4-5 sets it when the player holds a fist at GO
  held.heldSinceMs = 0;
  resetCalls();
  full_state r2 = runTicks(held, rock, 10, SETTLE_MS - 10);
  check(r2.state == s_THROW && calls.reports == 0, "5-5 (none)", "fist held since GO: no lock before SETTLE_MS");
  check(r2.pose[1] == FINGER_MAX && r2.pose[3] == FINGER_MAX, "5-5 (none)", "hand still a fist while the throw is open");
  resetCalls();
  r2 = updateSM(r2, true, rock, false, true, true, SETTLE_MS);
  check(r2.state == s_REVEAL && r2.playerMove == MOVE_ROCK && r2.outcome == OUT_PLAYER, "5-6a", "rock held since GO locks at SETTLE_MS, beats scissors");
  check(r2.scorePlayer == 1 && r2.scoreAi == 0 && r2.round == 1 && calls.reports == 1, "5-6a", "score and round updated, round logged");
  check(r2.lockMs == SETTLE_MS && calls.lastDisp == DISP_MOVES, "5-6a", "lock time recorded, moves shown");
  check(r2.pose[1] == 0 && r2.pose[2] == 0 && r2.pose[3] == FINGER_MAX, "5-6a", "only now the hand shows the AI move (scissors)");
  check(r2.ai.rounds == 1 && r2.aiMove == MOVE_SCISSORS, "5-6a", "AI learns only after the lock; its move is unchanged");

  // A shape formed after GO locks as soon as it is held HOLD_MS
  resetCalls();
  full_state r = updateSM(fs, true, rock, false, true, true, 10);
  check(r.state == s_THROW && r.heldMove == MOVE_ROCK && r.heldSinceMs == 10, "5-5", "new shape starts the hold timer");
  full_state early = updateSM(r, true, rock, false, true, true, 10 + HOLD_MS - 10);
  check(early.state == s_THROW, "5-5 (none)", "held less than HOLD_MS: not locked");
  early = updateSM(early, true, rock, false, true, true, 10 + HOLD_MS);
  check(early.state == s_REVEAL && early.playerMove == MOVE_ROCK, "5-6a", "rock formed after GO locks after HOLD_MS");

  // A shape formed late locks HOLD_MS after it formed
  full_state late = updateSM(fs, true, paper, false, true, true, 600);
  check(late.heldMove == MOVE_PAPER && late.heldSinceMs == 600, "5-5", "paper formed at 600 ms");
  full_state lateR = updateSM(late, true, paper, false, true, true, 600 + HOLD_MS - 10);
  check(lateR.state == s_THROW, "5-5 (none)", "not yet held HOLD_MS");
  lateR = updateSM(lateR, true, paper, false, true, true, 600 + HOLD_MS);
  check(lateR.state == s_REVEAL && lateR.playerMove == MOVE_PAPER && lateR.outcome == OUT_AI, "5-6a", "paper locks HOLD_MS later, loses to scissors");

  // Changing shape restarts the timer
  full_state ch = updateSM(held, true, paper, false, true, true, 300);
  check(ch.state == s_THROW && ch.heldMove == MOVE_PAPER && ch.heldSinceMs == 300, "5-5", "changing shape restarts the hold");

  resetCalls();
  r = updateSM(fs, true, pointy, false, true, true, 10);
  check(r.heldMove == MOVE_NONE && r.state == s_THROW, "5-5 (none)", "not a throw: nothing held");
  r = runTicks(r, pointy, 20, THROW_WINDOW_MS);
  check(r.state == s_REVEAL && r.outcome == OUT_NO_THROW && r.round == 0 && r.ai.rounds == 0, "5-6b", "no throw in time: not scored, AI not updated");
  check(r.pose[3] == FINGER_MAX && r.pose[1] == 0, "5-6b", "the hand still reveals the AI move");
}

/* Hysteresis: a finger near a threshold keeps its state instead of flickering */
static void testHysteresis() {
  const char* T = "hysteresis";
  finger_state st[NUM_FINGERS] = {F_UNSURE, F_UNSURE, F_UNSURE, F_UNSURE, F_UNSURE};
  uint16_t f[NUM_FINGERS];
  shape(f, S, B, B, B, B);
  updateFingerStates(st, f);
  check(classifyStates(st) == MOVE_ROCK, T, "rock");
  shape(f, S, 500, 470, 520, 590); // relaxed fist: all between BENT_RELEASE and BENT_MIN
  updateFingerStates(st, f);
  check(classifyStates(st) == MOVE_ROCK, T, "relaxed fist stays rock");
  check(classifyThrow(f) == MOVE_NONE, T, "but is unsure with no history");
  shape(f, S, 440, B, B, B);
  updateFingerStates(st, f);
  check(classifyStates(st) == MOVE_NONE, T, "index below BENT_RELEASE leaves rock");
  shape(f, S, S, S, S, S);
  updateFingerStates(st, f);
  shape(f, S, 480, 400, 499, 360);
  updateFingerStates(st, f);
  check(classifyStates(st) == MOVE_PAPER, T, "slightly curled paper stays paper");
  shape(f, S, 510, S, S, S);
  updateFingerStates(st, f);
  check(classifyStates(st) == MOVE_NONE, T, "index above STRAIGHT_RELEASE leaves paper");
}

static void testReveal() {
  uint16_t f[NUM_FINGERS] = {0};
  full_state fs = linkedState(s_REVEAL, 0);
  fs.outcome = OUT_AI;
  fs.scorePlayer = 2;
  fs.scoreAi = 3;

  resetCalls();
  full_state r = updateSM(fs, false, f, false, true, true, REVEAL_MOVES_MS - 1);
  check(r.state == s_REVEAL && calls.displays == 0, "6-6 (none)", "moves stay on screen");
  r = updateSM(fs, false, f, false, true, true, REVEAL_MOVES_MS);
  check(r.revealPhase == 1 && calls.lastDisp == DISP_RESULT && calls.lastDispA == OUT_AI, "6-6a", "shows the result");
  resetCalls();
  r = updateSM(r, false, f, false, true, true, REVEAL_RESULT_MS);
  check(r.revealPhase == 2 && calls.lastDisp == DISP_SCORE && calls.lastDispA == 2 && calls.lastDispB == 3, "6-6b", "shows the score");
  resetCalls();
  r = updateSM(r, false, f, true, true, true, REVEAL_END_MS);
  check(r.state == s_READY && r.pose[1] == 0 && calls.lastDisp == DISP_READY, "6-3", "back to READY, hand opens");
}

/* Fairness property: whatever the glove reads during COUNTDOWN and THROW, the AI's
 * move stays what it committed at 3-4. */
static void testFairness() {
  uint16_t shapes[3][NUM_FINGERS];
  shape(shapes[0], S, B, B, B, B);
  shape(shapes[1], S, S, S, S, S);
  shape(shapes[2], S, S, S, B, B);
  for (int seed = 1; seed <= 30; seed++) {
    full_state fs = initState(true, unitCal(), (uint32_t) seed, 0);
    fs.state = s_READY;
    resetCalls();
    fs = updateSM(fs, false, shapes[0], true, true, true, 0);
    rps_move committed = fs.aiMove;
    unsigned long t = 0;
    while (fs.state != s_REVEAL && t < 5000) {
      t += 10;
      fs = updateSM(fs, true, shapes[(t / 70) % 3], false, true, true, t);
      check(fs.aiMove == committed, "fairness", "AI move never changes after commit");
      if (fs.state != s_REVEAL) {
        check(fs.pose[1] == FINGER_MAX && fs.pose[2] == FINGER_MAX, "fairness", "hand shows only a fist until the throw locks");
      }
    }
    check(fs.state == s_REVEAL, "fairness", "round reaches REVEAL");
  }
  // The committed move must not depend on what the glove reads: the same game
  // history with a different hand shape at the button press gives the same move.
  for (int seed = 1; seed <= 30; seed++) {
    rps_move moves[3];
    for (int k = 0; k < 3; k++) {
      full_state fs = initState(true, unitCal(), (uint32_t) seed, 0);
      fs.state = s_READY;
      resetCalls();
      fs = updateSM(fs, true, shapes[k], false, true, true, 10); // the glove already reads this shape
      moves[k] = updateSM(fs, true, shapes[k], true, true, true, 20).aiMove;
    }
    check(moves[0] == moves[1] && moves[1] == moves[2], "fairness", "AI move independent of the glove reading");
  }
}

/* Runs every test; prints a summary. Returns true if all checks passed. */
bool testAll() {
  failures = 0;
  checks = 0;
  testRules();
  testClassify();
  testAI();
  testStart();
  testCalibrate();
  testConnect();
  testLinkLoss();
  testReadyAndStreaming();
  testCountdown();
  testThrow();
  testHysteresis();
  testReveal();
  testFairness();
  snprintf(buf, sizeof(buf), "%s: %d checks, %d failed\n", failures ? "TESTS FAILED" : "All tests passed", checks, failures);
  testPrint(buf);
  return failures == 0;
}

#endif // TESTING
