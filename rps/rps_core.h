// rps/rps_core.h
// Rock-paper-scissors game mode: everything that does not touch hardware.
// Compiled by the Arduino sketch (rps.ino) and by the laptop simulator and
// tests (rps/sim/), so the AI and state machine tested on the laptop are the
// exact code that runs on the glove.
#pragma once

// #define TESTING // uncomment to run the unit tests in rps_tests.cpp on the board instead of the game

#include <stdint.h>
#include <RobotHandShared.h> // NUM_FINGERS, FINGER_MAX, pose_msg, ACK_TIMEOUT_MS

/* ---------- moves and rules ---------- */

typedef enum {
  MOVE_ROCK = 0,
  MOVE_PAPER = 1,
  MOVE_SCISSORS = 2,
  MOVE_NONE = 3, // no clear throw
} rps_move;

typedef enum {
  OUT_DRAW = 0,
  OUT_PLAYER = 1, // the player won
  OUT_AI = 2,     // the AI won
  OUT_NO_THROW = 3,
} rps_outcome;

/* The move that beats m (paper beats rock, scissors beats paper, rock beats scissors) */
rps_move beats(rps_move m);
/* Who wins when the player throws p and the AI throws a */
rps_outcome judge(rps_move p, rps_move a);
const char* moveName(rps_move m);

/* ---------- throw recognition ---------- */

// Finger order everywhere: thumb, index, middle, ring, pinky (shared config.h).
// The thumb is ignored: it is the least reliable sensor and no throw depends on it.
// Each finger is straight, bent or unsure, with hysteresis so a finger sitting
// near a threshold does not flicker and keep restarting the hold timer:
const uint16_t BENT_MIN = 600;         // a finger becomes bent at or above this (out of FINGER_MAX)
const uint16_t BENT_RELEASE = 450;     // ...and stays bent until it drops below this
const uint16_t STRAIGHT_MAX = 350;     // a finger becomes straight at or below this
const uint16_t STRAIGHT_RELEASE = 500; // ...and stays straight until it rises above this

typedef enum {
  F_UNSURE = 0,
  F_STRAIGHT = 1,
  F_BENT = 2,
} finger_state;

/* Updates each finger's state from its bend value, with the hysteresis above */
void updateFingerStates(finger_state st[NUM_FINGERS], const uint16_t bend[NUM_FINGERS]);
/* Rock = index..pinky bent, paper = index..pinky straight, scissors = index and
 * middle straight with ring and pinky bent, otherwise NONE */
rps_move classifyStates(const finger_state st[NUM_FINGERS]);
/* The same classification from bend values alone (no history) */
rps_move classifyThrow(const uint16_t bend[NUM_FINGERS]);
/* Pointing (index straight; middle, ring, pinky bent): the hands-free "start a round" sign */
bool isPointing(const finger_state st[NUM_FINGERS]);

/* Finger values (0 = straight .. FINGER_MAX = bent) for the hand to show a move.
 * MOVE_NONE gives the open hand. */
void poseFor(rps_move m, uint16_t finger[NUM_FINGERS]);

/* ---------- adaptive AI ---------- */

// Predictors of the player's next move. Each round the AI follows whichever has
// been most accurate recently, and plays the move that beats its prediction.
typedef enum {
  P_FREQ = 0,      // the player's most frequent move
  P_AFTER_MOVE,    // what the player threw after their last move
  P_AFTER_TWO,     // what the player threw after their last two moves
  P_AFTER_RESULT,  // how the player shifts after a win, loss or draw (learned)
  P_WSLS,          // fixed rule from studies of people: win-stay, lose-shift
  P_BEAT_AI,       // the player throws what beats the AI's last move
  NUM_PREDICTORS,
} predictor_id;

const float SCORE_DECAY = 0.9f;  // memory of about 10 rounds, so it adapts within a game
const float SCORE_WIN = 1.0f;     // following the predictor would have won the round
const float SCORE_DRAW = 0.0f;    // ...drawn
const float SCORE_LOSS = -1.0f;   // ...lost (chance-level guessing averages 0)
const float MIN_CONFIDENCE = 0.3f; // below this the AI plays randomly
const float WSLS_PRIOR = 0.6f;    // head start for the rule people tend to follow
const uint8_t EXPLORE_PCT = 10;   // % of rounds played randomly so the AI stays hard to exploit

typedef struct {
  uint16_t freq[3];
  uint16_t afterMove[3][3];   // [player's last][player's next]
  uint16_t afterTwo[9][3];    // [3 * second-last + last][next]
  uint16_t afterResult[3][3]; // [player's last result: draw/won/lost][shift: 0 stay, 1 up, 2 down]
  float score[NUM_PREDICTORS];
  int8_t predicted[NUM_PREDICTORS]; // each predictor's guess this round (-1 = none)
  int8_t used;                // predictor the AI followed this round (-1 = random)
  rps_move playerLast;
  rps_move playerLast2;
  rps_move aiLast;
  rps_outcome lastResult;
  uint16_t rounds;
  uint32_t rng;
} rps_ai;

/* Clears all statistics. seed must not be 0. */
void aiInit(rps_ai* ai, uint32_t seed);
/* Chooses (commits) the AI's move for the next round. Uses only past rounds:
 * it never sees the player's current throw. Updates the predictions and RNG. */
rps_move aiChoose(rps_ai* ai);
/* Learns from a finished round: scores each predictor, then updates the counts. */
void aiUpdate(rps_ai* ai, rps_move player, rps_move aiMove);
/* Random number in [0, n) from the AI's own generator (xorshift32) */
uint32_t aiRandom(rps_ai* ai, uint32_t n);

/* ---------- game state machine ---------- */

const unsigned long RPS_TICK_MS = 10;        // sample tick; finer than the glove's 20 ms so throws lock quickly
const uint8_t TICKS_PER_SEND = 2;            // one pose message to the hand every 2nd tick (20 ms, as the glove)
const unsigned long START_POINT_MS = 800;    // READY: pointing held this long starts a round (or press the button)
const unsigned long COUNT_STEP_MS = 600;     // each of 3, 2, 1
const unsigned long HOLD_MS = 150;           // a shape must be held this long to count
const unsigned long SETTLE_MS = 650;         // a shape the player already held at GO (usually the
                                             // countdown fist) only counts this long after GO, so a
                                             // slow player still has time to change it; a shape
                                             // formed after GO counts as soon as it is held HOLD_MS
const unsigned long THROW_WINDOW_MS = 1500;  // no clear throw by then: round not scored
// The hand keeps its fist until the player's throw locks and only then shows the
// AI's move, so the player cannot react to it. The AI committed before the
// countdown, so it cannot react to the player either.
const unsigned long REVEAL_MOVES_MS = 1200; // show both moves
const unsigned long REVEAL_RESULT_MS = 2200; // then the result, then the score
const unsigned long REVEAL_END_MS = 3200;

typedef enum {
  s_CALIBRATE = 1,
  s_CONNECT = 2,
  s_READY = 3,
  s_COUNTDOWN = 4,
  s_THROW = 5,
  s_REVEAL = 6,
} fsm_state;

typedef struct {
  uint16_t flat[NUM_FINGERS];
  uint16_t fist[NUM_FINGERS];
} calibration;

typedef enum {
  DISP_CAL,      // a = calibration step (0 flat, 1 fist)
  DISP_WAIT,     // waiting for the hand
  DISP_READY,    // a, b = player and AI score
  DISP_COUNT,    // a = 3, 2 or 1
  DISP_GO,
  DISP_MOVES,    // a = player move, b = AI move
  DISP_RESULT,   // a = outcome
  DISP_SCORE,    // a, b = player and AI score
} disp_kind;

typedef struct {
  calibration cal;
  uint8_t calStep;           // CALIBRATE: 0 = waiting for flat hand, 1 = waiting for fist
  uint16_t seq;              // seq of the next pose message
  uint8_t sampleCount;       // samples since the last pose message
  unsigned long lastAckMs;
  unsigned long stateMs;     // when the current phase started
  uint8_t countStep;         // COUNTDOWN: how many of 3, 2, 1 have been shown minus 1
  uint8_t revealPhase;       // REVEAL: 0 moves, 1 result, 2 score
  rps_move aiMove;           // committed at the start of COUNTDOWN
  finger_state fingers[NUM_FINGERS]; // per-finger straight/bent/unsure, updated every tick
  bool pointing;             // READY: the player is pointing
  unsigned long pointSinceMs;
  rps_move heldMove;         // THROW: shape currently held
  unsigned long heldSinceMs;
  rps_move playerMove;       // locked throw (MOVE_NONE if none in time)
  rps_outcome outcome;
  unsigned long commitMs;    // when the AI committed (for the fairness log)
  unsigned long goMs;        // when GO was shown and the hand started moving
  unsigned long lockMs;      // when the player's throw locked
  uint16_t round;
  uint16_t scorePlayer;
  uint16_t scoreAi;
  uint16_t draws;
  uint16_t pose[NUM_FINGERS]; // what the hand is told to show
  rps_ai ai;
  fsm_state state;
} full_state;

/* Start transition. hasSavedCal: a valid calibration was loaded into saved. */
full_state initState(bool hasSavedCal, calibration saved, uint32_t seed, unsigned long mils);
/* One step of the game state machine (called once per loop pass). */
full_state updateSM(full_state currState, bool tick, const uint16_t flex[NUM_FINGERS], bool button,
                    bool linkUp, bool ack, unsigned long mils);

/* Helpers shared with the glove sketch's logic */
uint16_t normalizeBend(uint16_t reading, uint16_t flat, uint16_t fist);
bool calValid(const uint16_t flat[], const uint16_t fist[]);
const uint16_t MIN_CAL_SPAN = 500; // same as MIN_RANGE in glove/glove.h

/* ---------- outputs (real versions in rps_io.ino, mocks in rps_tests.cpp) ---------- */
void startAdvertising();
void stopRadio();
void sendPoseMsg(pose_msg msg);
void saveCalibration(calibration cal);
void setLed(led_mode mode);
void showDisplay(disp_kind kind, int a, int b);
void reportRound(const full_state* fs); // Serial log of a finished round (instrumentation)

/* Tests (rps_tests.cpp). testPrint is Serial on the board and printf on the laptop. */
bool testAll();
void testPrint(const char* s);
