# Robot Hand + Rock-Paper-Scissors: CSCI 1600

This project aims to build a glove with attached flex sensors that can control a 3D-printed robotic hand over Bluetooth.

This repository is the group project plus Mark Schnoebelen's individual capstone extension: a **rock-paper-scissors mode** in which the hand plays against the wearer (`rps/`, described [below](#capstone-extension-rock-paper-scissors)). The group project on its own is at [msnow0/robotic-hand](https://github.com/msnow0/robotic-hand).

CSCI 1600 final project by Bahar Charyyeva, Ian Aguilar-Hwang, James Chafouleas and Mark Schnoebelen. Overview slide: [Robotic_Hand_Slide.pdf](Robotic_Hand_Slide.pdf).

## How it works
```
Glove (flex sensors + Arduino) -> Bluetooth -> Hand (Arduino + servos)
```

**Glove board**
- Reads the flex sensors every 20 ms from a hardware-timer interrupt.
- Converts each reading to a finger position.
- Sends the positions to the hand over Bluetooth every 20 ms.
- Calibrates after every power-on or reset (button with the hand flat, then with a fist); the same button wakes it from sleep.

**Hand board**
- Receives the positions, checks validity, and moves servos accordingly.
- If no valid message arrives for 200 ms, it holds the hand in its current position and waits to reconnect.

**Both boards**
- Run watchdog timer that resets the board if code freezes

**Sleep:** after 5 minutes of no movement, the glove turns off its radio (button wakes it); 5 minutes after messages stop, the hand eases open and turns off its servos.

## Capstone extension: rock-paper-scissors
The wearer plays rock-paper-scissors against an adaptive bot, and the hand throws the bot's move. The glove's built-in LED matrix shows the countdown, both moves and the score. Full details, rules and instructions are in [`rps/README.md`](rps/README.md).

- **Separate sketch for the glove board** (`rps/rps.ino`), uploaded in place of `glove/glove.ino`. It speaks the same Bluetooth protocol, so the hand runs `hand/hand.ino` unchanged and receives the bot's move as ordinary pose messages. It also works over the wired backup link. No extra hardware is needed.
- **Throw recognition:** per-player calibration (saved in EEPROM), hysteresis so a finger can't flicker at a threshold, and a throw locks only after being held 150 ms.
- **Fairness both ways:** the bot commits to its move when the countdown starts, from past rounds only, and the hand holds a fist until the player's throw locks.
- **Adaptive bot:** six history-based predictors scored on recent performance, with a random fallback, in 152 bytes of state.
- **Game state machine:** CALIBRATE → CONNECT → READY → COUNTDOWN → THROW → REVEAL, in the same style as the glove and hand state machines.
- **Built to be tested without hardware:** all game logic is in `rps/rps_core.cpp` with no hardware calls, so the same file runs in laptop unit tests and simulations.

**Results:** all 19,924 unit-test checks pass. Over 1,000 twenty-round matches per opponent, the bot wins about 34% against random play (chance) and 63–71% against win-stay/lose-shift, cycling and counter-strategy players. A closed-loop stress test (noisy sensors, human throw timing, link dropouts; 2,000 rounds for each of eight player styles) reads at least 99.1% of throws correctly with no invariant violations. Played many rounds on the real glove and hand, and demonstrated in person.

## Hardware
| Part | Quantity | Role |
|---|---|---|
| Arduino UNO R4 WiFi | 2 | Glove board and hand board |
| Flex sensor (2.2") | 5 | Measure finger bend |
| 47 kOhm resistor | 5 | Voltage divider for each flex sensor (sensor to 5V, resistor to GND) |
| Pushbutton | 1 | Calibrate / wake |
| MG996R servo | 6 | 5 fingers (1 backup or for wrist) |
| 6 V power supply | 1 | powers the servos |
| InMoov hand (3D printed) | 1 | robot hand itself |
| Glove | 1 | Holds flex sensors |

## Wiring
| Board | Connection | Pin |
|---|---|---|
| Glove | Flex sensors (ordered thumb to pinky if for right hand) | A0, A1, A2, A3, A4 |
| Glove | Calibrate / wake button (other leg to GND) | D2 |
| Hand | Finger servos (thumb to pinky) | D3, D5, D6, D9, D10 |
| Hand | Servo power | External supply; ground tied to Arduino GND |

Pins and servo angles are set in `shared/src/config.h`.

## Repo overview
```
robotic-hand/
├── shared/      Code used by both boards like settings and Bluetooth message format (Arduino library "RobotHandShared")
├── glove/       Program for the glove board: state machine, timer + watchdog, Bluetooth, unit tests
├── hand/        Program for the hand board: state machine, servos, watchdog, Bluetooth, unit tests
├── tests/       Unit tests for each component and for the message format
├── rps/         Capstone extension: rock-paper-scissors sketch for the glove board, its unit tests and simulators
└── Robotic_Hand_Slide.pdf   One-page overview of the project
```

## Setup
1. Install Arduino IDE, and also install **ArduinoBLE** and **Servo** from the Library Manager.
2. Check each board's radio firmware is 0.2.0 or later; update it with Arduino's firmware updater if not.
3. Link the `shared` folder into the Arduino IDE's libraries folder as `RobotHandShared`, so both `glove` and `hand` can include it. The libraries folder is your Sketchbook location (Arduino IDE -> Settings) plus `/libraries`; the default is `~/Documents/Arduino/libraries`. Linking this (as opposed to copying) means changes to `shared` in the repo apply immediately and will hopefully prevent issues later.
   - **macOS/Linux**, from the repo's root folder:
     ```
     ln -s "$(pwd)/shared" ~/Documents/Arduino/libraries/RobotHandShared
     ```
   - **Windows**,
     ```
     mklink /D "C:\Users\<you>\Documents\Arduino\libraries\RobotHandShared" "C:\path\to\robotic-hand\shared"
     ```
   After that, restart the Arduino IDE.
4. Open `glove/glove.ino` and upload it to the glove board, then do the same with `hand/hand.ino` on the hand board.
5. After every power-on or reset of the glove: hold your hand flat and press the button, then make a fist and press it again. The glove's Serial Monitor (115200) says whether each press was recorded and whether the calibration was accepted.
6. Power order: plug the servo supply in last and unplug it first, so the servos only get power once the hand program is running.
7. Both boards print each state change and, once a second, their link status (packets sent or received, ACKs, servo angles).

## Backup: wired link (if Bluetooth fails)
Only a fallback for a demo room where Bluetooth doesn't work; Bluetooth is the design and the default. The boards can talk over a 3-wire serial cable instead; everything else (messages, CRC, ACKs, failsafe, calibration) stays the same.
1. Wire glove **D1 → hand D0** and hand **D1 → glove D0** (jumper wires, up to about 1 m), plus glove **GND → hand GND** unless both boards are plugged into the same computer.
2. In `shared/src/config.h`, uncomment `#define WIRED_LINK`.
3. Re-upload `glove/glove.ino` and `hand/hand.ino`. The hand prints `Connected to glove (wired)` once the glove is calibrated.
4. To go back to Bluetooth, comment the line out again and re-upload both.

## Testing
**State machine unit tests:** uncomment `#define TESTING` at the top of `glove/glove.h` (or `hand/hand.h`), upload, and read PASS/FAIL in the Serial Monitor at 115200. Every transition and non-transition has a test.

**Component unit tests (`tests/components/`)**
- `servo_test`: moves each servo on command and is the tool for finding each finger's open and closed angle for `config.h`. Nothing moves at power-on; each servo is assumed to rest fully lax until its first command. Commands: `1`-`5` select a finger, `+`/`-` (5°) and `>`/`<` (1°) loosen/curl it, `=N` sends it to angle N, `l` all fingers lax, `f` all fingers curled, `*N` / `]` / `[` move all together, `x` releases the selected servo, `p` prints angles, `#` prints the pose as finger values. Upload with the servo supply unplugged.
- `flex_sensor_test`: ADC readings for each sensor, flat vs. bent; the report marks any finger that changes by less than 500 (the glove would reject its calibration).
- `button_test`: checks the calibrate / wake button on D2 and its interrupt.
- `bluetooth_glove` / `bluetooth_hand`: checking Bluetooth connection, latency, etc

**Message format tests (`tests/protocol_tests`):** upload to either board and check that every property test passes.

**Rock-paper-scissors tests (`rps/`):** the unit tests, the bot simulator and the closed-loop stress test all run on a laptop with `g++`; see [`rps/README.md`](rps/README.md#test-on-a-laptop-no-arduino-needed).

## Status
- [x] Shared code and tests
- [x] Bluetooth link between the boards
- [x] Servo unit tests and per-finger angle tuning
- [x] Flex sensor unit tests
- [x] All five fingers with calibration
- [x] Failsafe test (link drop and recovery)
- [x] Watchdog reset test
- [x] Idle mode (covered by the unit tests)
- [x] Rock-paper-scissors mode (capstone extension), played on the real glove and hand

## Credits and license
The robot hand is the [InMoov](https://inmoov.fr/) hand by Gaël Langevin (CC BY-NC); this repository contains only our code, which is under the MIT License (see `LICENSE`). The rock-paper-scissors extension is by Mark Schnoebelen; its predictor ensemble follows the approach of Iocaine Powder (Dan Egnor, winner of the 1999 International RoShamBo Programming Competition), and its win-stay/lose-shift predictor draws on Wang, Xu and Zhou, "Social cycling and conditional responses in the Rock-Paper-Scissors game" (Scientific Reports, 2014). Parts of the code and documentation were written with help from Claude, Anthropic's AI assistant.
