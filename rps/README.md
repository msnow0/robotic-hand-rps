# Rock-paper-scissors mode

Play rock-paper-scissors against an adaptive AI. The glove reads your throw, and the robotic hand throws the AI's move. The glove's LED matrix shows the countdown, both moves and the score.

This is a separate sketch for the **glove** board. The hand runs `hand/hand.ino` unchanged: this sketch advertises the same Bluetooth service and sends the AI's move as ordinary pose messages.

## Run it
1. Upload `rps/rps.ino` to the glove's Arduino. It uses the same `RobotHandShared` library as the glove.
2. Power the hand as usual.
3. The first time, press the button with a flat hand, then again with a fist. The calibration is saved in EEPROM and reused after a reset. To calibrate again, hold the button while the board starts (or press reset while holding it) and release it when Serial says so. Serial prints each finger's flat-to-fist change and flags any below 500.
4. When the hand connects, the matrix shows the score. Start a round by **pressing the button** or **pointing at the robot** (index straight, other fingers curled) for about a second. Throw at **GO** and hold the shape for a moment.
5. Open the Serial Monitor (115200) to see a line per round, including the fairness timestamps.

Upload `glove/glove.ino` again to go back to normal mirroring.

It also runs over the wired backup link: uncomment `WIRED_LINK` in `shared/src/config.h` and re-upload this sketch and `hand/hand.ino`. During a throw, Serial prints each finger's bend and whether it counts as straight (S), bent (B) or unsure (?).

## How a round works
| Step | Glove | Hand |
|---|---|---|
| Button, or point for 0.8 s | AI **commits its move**, matrix shows 3 | makes a fist |
| 3, 2, 1 (600 ms each) | countdown | fist |
| GO | starts reading your throw | keeps the fist |
| Your throw is held 150 ms | locks it, judges, scores, AI learns | **now** shows the AI's move |
| Reveal (3.2 s) | both moves, then W/L/D, then score | holds, then opens |

**Fairness both ways:**
- The AI picks its move before the countdown starts, from past rounds only, and never reads the glove.
- The hand keeps its fist until your throw locks, so you cannot react to its move.
- The unit tests check all three: the AI's move is the same whatever the glove reads, it never changes after the commit, and the hand shows nothing but a fist until the lock.

**Timing rules:** a shape you formed after GO counts once it has been held 150 ms. A shape you were already holding at GO counts only 650 ms after GO. That is usually the fist from pumping during the countdown, and the wait gives a slow thrower time to change it. With no clear throw within 1.5 s, the round is not scored.

**Throws:** the thumb is ignored. Rock = 4 fingers bent, paper = 4 straight, scissors = index and middle straight with ring and pinky bent.
- A finger becomes bent at 60% and straight at 35%.
- In between it keeps its last state (hysteresis), as long as it doesn't pass 45% (bent) or 50% (straight). A relaxed fist stays rock, but a half-made shape never counts.

## The AI
Six small predictors guess your next move:
- your most frequent move
- what you threw after your last move
- what you threw after your last two moves
- how you shift after a win, loss or draw
- win-stay/lose-shift, which studies of people find common (it gets a head start)
- what beats the AI's last move

Each predictor is scored by what following it would have won recently (decay 0.9). The AI plays to beat the best one's guess. When no predictor has been winning, it plays randomly (a predictor that starts losing quickly drops below the confidence bar), and it also plays randomly in 10% of rounds, so a player cannot push it far below chance.

## Results
- **Unit tests:** all 19,924 checks pass (every transition, rules, throw recognition, the AI and the fairness properties).
- **AI vs simulated players** (1,000 matches each; AI win / draw / loss %):

| Player | 20 rounds | 200 rounds |
|---|---|---|
| Random | 34 / 33 / 33 | 33 / 33 / 34 |
| Rock-heavy beginner | 38 / 31 / 31 | 42 / 29 / 29 |
| Win-stay/lose-shift | 63 / 19 / 18 | 68 / 16 / 16 |
| Cycles rock, paper, scissors | 64 / 20 / 16 | 78 / 12 / 10 |
| Throws what beats the AI's last move | 71 / 17 / 13 | 77 / 12 / 11 |
| Rock-heavy, then switches to cycling | 40 / 31 / 28 | 55 / 24 / 21 |

- **Closed-loop stress test:** 2,000 rounds for each of eight player styles with noisy sensors, human throw timing and link dropouts. At least 99.1% of throws are read correctly in every style, with no invariant violations, and pose messages are never more than 20 ms apart (the hand's failsafe is 200 ms).
- **On the hardware:** played many rounds on the real glove and hand, and demonstrated in person. The glove occasionally reads a real throw as no throw; this traces to loose glove wiring and sensor edges lifting, and soldering and taping the sensors down should fix it.

## Test on a laptop (no Arduino needed)
From the `rps` folder (needs `g++`, which comes with Xcode command line tools on a Mac):
```
# unit tests: every state machine transition, rules, recognition, AI, fairness
g++ -std=c++17 -I sim/stub -I ../shared/src -DTESTING sim/test_main.cpp rps_tests.cpp rps_core.cpp -o /tmp/rps_test && /tmp/rps_test

# AI vs simulated players
g++ -std=c++17 -O2 -I sim/stub -I ../shared/src sim/rps_sim.cpp rps_core.cpp -o /tmp/rps_sim && /tmp/rps_sim

# closed loop: the game against simulated hands (noisy sensors, human throw timing, link dropouts)
g++ -std=c++17 -O2 -I sim/stub -I ../shared/src sim/rps_stress.cpp rps_core.cpp -o /tmp/rps_stress && /tmp/rps_stress
```
The same `rps_tests.cpp` also runs on the board: uncomment `#define TESTING` in `rps_core.h` and open the Serial Monitor.

## Files
- `rps_core.h/.cpp`: rules, throw recognition, AI and the game state machine. No hardware calls.
- `rps_tests.cpp`: unit tests with mock outputs.
- `rps.h`, `rps.ino`: pins, setup, and a loop that gathers inputs and calls `updateSM` once per pass.
- `rps_io.ino`: Bluetooth (or the wired backup link), flex sensors, calibration storage, LED, LED matrix, round log, watchdog.
- `sim/`: laptop entry point for the tests (`test_main.cpp`), the AI simulator (`rps_sim.cpp`), the closed-loop stress test (`rps_stress.cpp`) and a stand-in `Arduino.h`.

The matrix shows scores up to 9; Serial shows the real numbers.

If the LED matrix interferes with Bluetooth, set `USE_MATRIX` to 0 in `rps.h`. Everything still prints to Serial.

## Credits
The predictor ensemble follows the approach of Iocaine Powder (Dan Egnor), winner of the 1999 International RoShamBo Programming Competition; this is a much smaller implementation written for this project. The win-stay/lose-shift predictor draws on Wang, Xu and Zhou, "Social cycling and conditional responses in the Rock-Paper-Scissors game" (Scientific Reports, 2014). Parts of the code were written with help from Claude, Anthropic's AI assistant.
