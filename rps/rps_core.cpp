// rps/rps_core.cpp
// Rules, throw recognition, the adaptive AI and the game state machine.
// No hardware calls: outputs go through the functions declared in rps_core.h.
#include "rps_core.h"

/* ---------- moves and rules ---------- */

/* Returns the move that beats m. Input must be ROCK, PAPER or SCISSORS. */
rps_move beats(rps_move m) {
  return (rps_move) ((m + 1) % 3);
}

/* Returns the winner of player move p against AI move a; OUT_NO_THROW if p is NONE. */
rps_outcome judge(rps_move p, rps_move a) {
  if (p == MOVE_NONE) {
    return OUT_NO_THROW;
  }
  if (p == a) {
    return OUT_DRAW;
  }
  return (p == beats(a)) ? OUT_PLAYER : OUT_AI;
}

/* Returns a printable name for a move. No side effects. */
const char* moveName(rps_move m) {
  switch (m) {
    case MOVE_ROCK: return "rock";
    case MOVE_PAPER: return "paper";
    case MOVE_SCISSORS: return "scissors";
    default: return "none";
  }
}

/* ---------- throw recognition ---------- */

/*
 * Updates st[] (index..pinky) from bend[] with hysteresis: a finger enters a
 * state at BENT_MIN / STRAIGHT_MAX and leaves it only past BENT_RELEASE /
 * STRAIGHT_RELEASE. The thumb (index 0) is left UNSURE. Side effect: writes st[].
 */
void updateFingerStates(finger_state st[NUM_FINGERS], const uint16_t bend[NUM_FINGERS]) {
  st[0] = F_UNSURE;
  for (int i = 1; i < NUM_FINGERS; i++) {
    if (bend[i] >= BENT_MIN) {
      st[i] = F_BENT;
    } else if (bend[i] <= STRAIGHT_MAX) {
      st[i] = F_STRAIGHT;
    } else if (st[i] == F_BENT && bend[i] >= BENT_RELEASE) {
      st[i] = F_BENT;
    } else if (st[i] == F_STRAIGHT && bend[i] <= STRAIGHT_RELEASE) {
      st[i] = F_STRAIGHT;
    } else {
      st[i] = F_UNSURE;
    }
  }
}

/* Output: the throw matching the finger states, or MOVE_NONE. No side effects. */
rps_move classifyStates(const finger_state st[NUM_FINGERS]) {
  bool bent[NUM_FINGERS];
  bool straight[NUM_FINGERS];
  for (int i = 1; i < NUM_FINGERS; i++) {
    bent[i] = st[i] == F_BENT;
    straight[i] = st[i] == F_STRAIGHT;
  }
  if (bent[1] && bent[2] && bent[3] && bent[4]) {
    return MOVE_ROCK;
  }
  if (straight[1] && straight[2] && straight[3] && straight[4]) {
    return MOVE_PAPER;
  }
  if (straight[1] && straight[2] && bent[3] && bent[4]) {
    return MOVE_SCISSORS;
  }
  return MOVE_NONE;
}

/* True when index is straight and middle, ring and pinky are bent. No side effects. */
bool isPointing(const finger_state st[NUM_FINGERS]) {
  return st[1] == F_STRAIGHT && st[2] == F_BENT && st[3] == F_BENT && st[4] == F_BENT;
}

/* Classifies bend values with no history (every finger starts unsure). No side effects. */
rps_move classifyThrow(const uint16_t bend[NUM_FINGERS]) {
  finger_state st[NUM_FINGERS] = {F_UNSURE, F_UNSURE, F_UNSURE, F_UNSURE, F_UNSURE};
  updateFingerStates(st, bend);
  return classifyStates(st);
}

/* Fills finger[] with the hand pose for move m (MOVE_NONE = open hand). No other side effects. */
void poseFor(rps_move m, uint16_t finger[NUM_FINGERS]) {
  for (int i = 0; i < NUM_FINGERS; i++) {
    finger[i] = 0;
  }
  if (m == MOVE_ROCK) {
    for (int i = 0; i < NUM_FINGERS; i++) {
      finger[i] = FINGER_MAX;
    }
  } else if (m == MOVE_SCISSORS) {
    finger[0] = FINGER_MAX; // thumb, ring and pinky closed; index and middle open
    finger[3] = FINGER_MAX;
    finger[4] = FINGER_MAX;
  }
}

/* ---------- calibration helpers (same math as the glove's normalize and calValid) ---------- */

/* Maps a raw ADC reading to 0 (flat) .. FINGER_MAX (fist), clamped. Works either sensor direction. */
uint16_t normalizeBend(uint16_t reading, uint16_t flat, uint16_t fist) {
  long span = (long) fist - (long) flat;
  if (span == 0) {
    return 0;
  }
  long v = ((long) reading - (long) flat) * (long) FINGER_MAX / span;
  if (v < 0) {
    v = 0;
  }
  if (v > FINGER_MAX) {
    v = FINGER_MAX;
  }
  return (uint16_t) v;
}

/* True if every finger's flat and fist readings differ by at least MIN_CAL_SPAN */
bool calValid(const uint16_t flat[], const uint16_t fist[]) {
  for (int i = 0; i < NUM_FINGERS; i++) {
    long span = (long) fist[i] - (long) flat[i];
    if (span < 0) {
      span = -span;
    }
    if (span < MIN_CAL_SPAN) {
      return false;
    }
  }
  return true;
}

/* ---------- adaptive AI ---------- */

/* Returns a pseudo-random number in [0, n). Side effect: advances ai->rng (xorshift32). */
uint32_t aiRandom(rps_ai* ai, uint32_t n) {
  uint32_t x = ai->rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  ai->rng = x;
  return x % n;
}

/* Resets every count and score; seeds the generator (0 is replaced, xorshift needs a nonzero seed). */
void aiInit(rps_ai* ai, uint32_t seed) {
  *ai = rps_ai();
  for (int i = 0; i < NUM_PREDICTORS; i++) {
    ai->score[i] = 0;
    ai->predicted[i] = -1;
  }
  ai->score[P_WSLS] = WSLS_PRIOR;
  ai->used = -1;
  ai->playerLast = MOVE_NONE;
  ai->playerLast2 = MOVE_NONE;
  ai->aiLast = MOVE_NONE;
  ai->lastResult = OUT_NO_THROW;
  ai->rounds = 0;
  ai->rng = seed ? seed : 0x9E3779B9u;
}

/* Index of the largest of three counts, ties broken at random; -1 if all are zero. */
static int8_t argmax3(rps_ai* ai, const uint16_t c[3]) {
  uint16_t best = 0;
  int8_t idx[3];
  int n = 0;
  for (int i = 0; i < 3; i++) {
    if (c[i] > best) {
      best = c[i];
      n = 0;
    }
    if (c[i] == best && best > 0) {
      idx[n++] = (int8_t) i;
    }
  }
  if (n == 0) {
    return -1;
  }
  return idx[aiRandom(ai, n)];
}

/* Result of the player's last round from their side: 0 draw, 1 won, 2 lost */
static int resultRow(rps_outcome o) {
  return o == OUT_PLAYER ? 1 : (o == OUT_AI ? 2 : 0);
}

/* Fills ai->predicted[] with each predictor's guess of the player's next move (-1 = no guess). */
static void predictAll(rps_ai* ai) {
  for (int i = 0; i < NUM_PREDICTORS; i++) {
    ai->predicted[i] = -1;
  }
  if (ai->rounds == 0) {
    return;
  }
  rps_move last = ai->playerLast;
  ai->predicted[P_FREQ] = argmax3(ai, ai->freq);
  ai->predicted[P_AFTER_MOVE] = argmax3(ai, ai->afterMove[last]);
  if (ai->playerLast2 != MOVE_NONE) {
    ai->predicted[P_AFTER_TWO] = argmax3(ai, ai->afterTwo[3 * ai->playerLast2 + last]);
  }
  if (ai->lastResult != OUT_NO_THROW) {
    int shift = argmax3(ai, ai->afterResult[resultRow(ai->lastResult)]);
    if (shift >= 0) {
      ai->predicted[P_AFTER_RESULT] = (int8_t) ((last + shift) % 3); // 0 stay, 1 up, 2 down
    }
    if (ai->lastResult == OUT_PLAYER) {
      ai->predicted[P_WSLS] = (int8_t) last; // won: stay
    } else if (ai->lastResult == OUT_AI) {
      ai->predicted[P_WSLS] = (int8_t) beats(last); // lost: shift to the next move (R->P->S)
    }
  }
  if (ai->aiLast != MOVE_NONE) {
    ai->predicted[P_BEAT_AI] = (int8_t) beats(ai->aiLast);
  }
}

/*
 * Commits the AI's move for the next round from past rounds only.
 * Output: the AI's move. Side effects: ai->predicted, ai->used, ai->rng.
 */
rps_move aiChoose(rps_ai* ai) {
  predictAll(ai);
  ai->used = -1;
  float best = MIN_CONFIDENCE;
  for (int i = 0; i < NUM_PREDICTORS; i++) {
    if (ai->predicted[i] >= 0 && ai->score[i] > best) {
      best = ai->score[i];
      ai->used = (int8_t) i;
    }
  }
  if (ai->used < 0 || aiRandom(ai, 100) < EXPLORE_PCT) {
    ai->used = -1;
    return (rps_move) aiRandom(ai, 3);
  }
  return beats((rps_move) ai->predicted[ai->used]);
}

/*
 * Learns from a finished round (player must not be MOVE_NONE).
 * Side effects: predictor scores, all counts and the remembered last moves/result.
 */
void aiUpdate(rps_ai* ai, rps_move player, rps_move aiMove) {
  for (int i = 0; i < NUM_PREDICTORS; i++) {
    if (ai->predicted[i] >= 0) {
      // Score by what following this predictor would have earned: the AI plays
      // beats(prediction), so a right guess wins, a guess one move short draws,
      // and the remaining case loses. Chance-level guessing averages 0.
      float earned;
      if (ai->predicted[i] == player) {
        earned = SCORE_WIN;
      } else if (beats((rps_move) ai->predicted[i]) == player) {
        earned = SCORE_DRAW;
      } else {
        earned = SCORE_LOSS;
      }
      ai->score[i] = ai->score[i] * SCORE_DECAY + earned;
    }
  }
  ai->freq[player]++;
  if (ai->rounds > 0) {
    ai->afterMove[ai->playerLast][player]++;
    if (ai->playerLast2 != MOVE_NONE) {
      ai->afterTwo[3 * ai->playerLast2 + ai->playerLast][player]++;
    }
    if (ai->lastResult != OUT_NO_THROW) {
      int shift = ((int) player - (int) ai->playerLast + 3) % 3;
      ai->afterResult[resultRow(ai->lastResult)][shift]++;
    }
  }
  ai->playerLast2 = (ai->rounds > 0) ? ai->playerLast : MOVE_NONE;
  ai->playerLast = player;
  ai->aiLast = aiMove;
  ai->lastResult = judge(player, aiMove);
  ai->rounds++;
}

/* ---------- game state machine ---------- */

/* Copies the pose for move m into the state's pose[] */
static void setPose(full_state* s, rps_move m) {
  poseFor(m, s->pose);
}

/* Outputs and variable updates shared by both ways of starting a round (3-4a, 3-4b):
 * the AI commits its move now, before the countdown and before any throw. */
static void startRound(full_state* ret, unsigned long mils) {
  showDisplay(DISP_COUNT, 3, 0);
  ret->aiMove = aiChoose(&ret->ai);
  ret->commitMs = mils;
  setPose(ret, MOVE_ROCK); // fist while counting down, like a person pumping
  ret->countStep = 0;
  ret->stateMs = mils;
  ret->state = s_COUNTDOWN;
}

/*
 * Start transition. Loads the saved calibration if there is one, so the
 * player does not have to recalibrate after the glove sketch has done it.
 */
full_state initState(bool hasSavedCal, calibration saved, uint32_t seed, unsigned long mils) {
  full_state ret = {};
  aiInit(&ret.ai, seed);
  ret.lastAckMs = mils;
  ret.stateMs = mils;
  ret.aiMove = MOVE_NONE;
  ret.heldMove = MOVE_NONE;
  ret.playerMove = MOVE_NONE;
  ret.outcome = OUT_NO_THROW;
  setPose(&ret, MOVE_NONE);
  if (hasSavedCal && calValid(saved.flat, saved.fist)) { // t start-2
    startAdvertising();
    setLed(LED_BLINK_SLOW);
    showDisplay(DISP_WAIT, 0, 0);
    ret.cal = saved;
    ret.state = s_CONNECT;
  } else { // t start-1
    setLed(LED_BLINK_FAST);
    showDisplay(DISP_CAL, 0, 0);
    ret.calStep = 0;
    ret.state = s_CALIBRATE;
  }
  return ret;
}

/*
 * Takes the current state and state variables plus the inputs, and returns the
 * next state and state variables. Outputs are set before state variables.
 * Inputs: tick (10 ms sample flag), flex[] (filtered raw ADC), button (press),
 * linkUp (hand connected), ack (ACK since last pass), mils (millis()).
 * In states 3-6, every tick also streams the current pose to the hand
 * (one message per TICKS_PER_SEND ticks); see the block after the switch.
 */
full_state updateSM(full_state currState, bool tick, const uint16_t flex[NUM_FINGERS], bool button,
                    bool linkUp, bool ack, unsigned long mils) {
  full_state ret = currState; // default: stay in the same state with the same variables

  uint16_t bend[NUM_FINGERS];
  for (int i = 0; i < NUM_FINGERS; i++) {
    bend[i] = normalizeBend(flex[i], currState.cal.flat[i], currState.cal.fist[i]);
  }
  if (tick) { // every tick, in every state: track each finger's straight/bent state
    updateFingerStates(ret.fingers, bend);
  }
  bool linkOk = linkUp && (ack || mils - currState.lastAckMs < ACK_TIMEOUT_MS);
  bool linked = currState.state >= s_READY;
  unsigned long inState = mils - currState.stateMs;

  if (linked && !linkOk) { // t 3-2, 4-2, 5-2, 6-2: hand gone; the round in progress is dropped
    stopRadio();
    startAdvertising();
    setLed(LED_BLINK_SLOW);
    showDisplay(DISP_WAIT, 0, 0);
    ret.state = s_CONNECT;
    return ret;
  }

  switch (currState.state) {
    case s_CALIBRATE:
    if (button && currState.calStep == 0) { // t 1-1a: record flat hand
      setLed(LED_ON);
      showDisplay(DISP_CAL, 1, 0);
      for (int i = 0; i < NUM_FINGERS; i++) {
        ret.cal.flat[i] = flex[i];
      }
      ret.calStep = 1;
    } else if (button && currState.calStep == 1 && !calValid(currState.cal.flat, flex)) { // t 1-1b: range too small
      setLed(LED_BLINK_FAST);
      showDisplay(DISP_CAL, 0, 0);
      ret.calStep = 0;
    } else if (button && currState.calStep == 1 && calValid(currState.cal.flat, flex)) { // t 1-2: done
      calibration newCal = currState.cal;
      for (int i = 0; i < NUM_FINGERS; i++) {
        newCal.fist[i] = flex[i];
      }
      saveCalibration(newCal);
      startAdvertising();
      setLed(LED_BLINK_SLOW);
      showDisplay(DISP_WAIT, 0, 0);
      ret.cal = newCal;
      ret.calStep = 0;
      ret.state = s_CONNECT;
    }
    break; // s_CALIBRATE

    case s_CONNECT:
    if (button) { // t 2-1: recalibrate
      stopRadio();
      setLed(LED_BLINK_FAST);
      showDisplay(DISP_CAL, 0, 0);
      ret.calStep = 0;
      ret.state = s_CALIBRATE;
    } else if (linkUp) { // t 2-3: hand connected
      setLed(LED_ON);
      showDisplay(DISP_READY, currState.scorePlayer, currState.scoreAi);
      setPose(&ret, MOVE_NONE);
      ret.pointing = false;
      ret.lastAckMs = mils;
      ret.sampleCount = 0;
      ret.state = s_READY;
    }
    break; // s_CONNECT

    case s_READY: {
    bool pointing = isPointing(ret.fingers);
    if (button) { // t 3-4a: button starts a round
      startRound(&ret, mils);
    } else if (tick && pointing && currState.pointing && mils - currState.pointSinceMs >= START_POINT_MS) { // t 3-4b: pointing held starts a round
      startRound(&ret, mils);
    } else if (tick && pointing != currState.pointing) { // t 3-3: pointing started or stopped
      ret.pointing = pointing;
      ret.pointSinceMs = mils;
    }
    break; // s_READY
    }

    case s_COUNTDOWN:
    if (inState >= 3 * COUNT_STEP_MS) { // t 4-5: GO; start reading the throw (the hand keeps its fist)
      showDisplay(DISP_GO, 0, 0);
      ret.goMs = mils;
      ret.heldMove = classifyStates(ret.fingers);
      ret.heldSinceMs = mils;
      ret.stateMs = mils;
      ret.state = s_THROW;
    } else if (inState >= (currState.countStep + 1) * COUNT_STEP_MS) { // t 4-4: next number
      showDisplay(DISP_COUNT, 2 - currState.countStep, 0);
      ret.countStep = currState.countStep + 1;
    }
    break; // s_COUNTDOWN

    case s_THROW: {
    rps_move m = classifyStates(ret.fingers);
    bool formedAfterGo = currState.heldSinceMs > currState.goMs;
    if (tick && m != MOVE_NONE && m == currState.heldMove && mils - currState.heldSinceMs >= HOLD_MS
        && (formedAfterGo || inState >= SETTLE_MS)) { // t 5-6a: throw locked; only now does the hand show the AI's move
      rps_outcome o = judge(m, currState.aiMove);
      showDisplay(DISP_MOVES, m, currState.aiMove);
      setPose(&ret, currState.aiMove);
      ret.playerMove = m;
      ret.outcome = o;
      ret.lockMs = mils;
      ret.round = currState.round + 1;
      if (o == OUT_PLAYER) {
        ret.scorePlayer = currState.scorePlayer + 1;
      } else if (o == OUT_AI) {
        ret.scoreAi = currState.scoreAi + 1;
      } else {
        ret.draws = currState.draws + 1;
      }
      aiUpdate(&ret.ai, m, currState.aiMove);
      reportRound(&ret);
      ret.revealPhase = 0;
      ret.stateMs = mils;
      ret.state = s_REVEAL;
    } else if (inState >= THROW_WINDOW_MS) { // t 5-6b: no clear throw in time; round not scored
      showDisplay(DISP_MOVES, MOVE_NONE, currState.aiMove);
      setPose(&ret, currState.aiMove);
      ret.playerMove = MOVE_NONE;
      ret.outcome = OUT_NO_THROW;
      ret.lockMs = mils;
      reportRound(&ret);
      ret.revealPhase = 0;
      ret.stateMs = mils;
      ret.state = s_REVEAL;
    } else if (tick && m != currState.heldMove) { // t 5-5: shape changed; restart the hold timer
      ret.heldMove = m;
      ret.heldSinceMs = mils;
    }
    break; // s_THROW
    }

    case s_REVEAL:
    if (inState >= REVEAL_END_MS) { // t 6-3: back to ready, hand opens
      showDisplay(DISP_READY, currState.scorePlayer, currState.scoreAi);
      setPose(&ret, MOVE_NONE);
      ret.pointing = false;
      ret.state = s_READY;
    } else if (inState >= REVEAL_RESULT_MS && currState.revealPhase == 1) { // t 6-6b: show the score
      showDisplay(DISP_SCORE, currState.scorePlayer, currState.scoreAi);
      ret.revealPhase = 2;
    } else if (inState >= REVEAL_MOVES_MS && currState.revealPhase == 0) { // t 6-6a: show the result
      showDisplay(DISP_RESULT, currState.outcome, 0);
      ret.revealPhase = 1;
    }
    break; // s_REVEAL

    default:
    break;
  }

  // Streaming output for states 3-6 (part of every transition out of a linked
  // state on a tick): one pose message per TICKS_PER_SEND ticks, with the
  // pose chosen above. Keeps the hand out of its 200 ms failsafe.
  if (linked && ret.state >= s_READY && tick) {
    if (currState.sampleCount + 1 >= TICKS_PER_SEND) {
      pose_msg msg;
      msg.seq = currState.seq;
      for (int i = 0; i < NUM_FINGERS; i++) {
        msg.finger[i] = ret.pose[i];
      }
      msg.wrist = 0;
      msg.flags = FLAG_CALIBRATED;
      sendPoseMsg(msg);
      ret.seq = currState.seq + 1;
      ret.sampleCount = 0;
    } else {
      ret.sampleCount = currState.sampleCount + 1;
    }
  }
  if (ack) {
    ret.lastAckMs = mils;
  }
  return ret;
}
