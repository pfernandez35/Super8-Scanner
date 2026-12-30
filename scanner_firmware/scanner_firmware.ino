/*
 * Super 8 Scanner — stepper motor control with a rotary encoder
 * Arduino Uno + TB6600 + 5-pin incremental encoder (GND, +, SW, DT/B, CLK/A)
 *
 * TB6600 wiring (common cathode):
 *   PUL+ -> D9   PUL- -> GND
 *   DIR+ -> D7   DIR- -> GND
 *   ENA+ -> D5   ENA- -> GND   (optional)
 *
 * Encoder wiring:
 *   GND     -> GND
 *   +       -> 5V
 *   CLK (A) -> D3
 *   DT  (B) -> D4
 *   SW      -> D2  (push button, active LOW)
 *
 * Dependency: AccelStepper library (Library Manager > "AccelStepper")
 *
 * Behaviour:
 *   - each encoder detent adds the current step size to the target position
 *   - pressing the encoder button toggles between FINE and COARSE step size
 *   - the motor reaches the target with acceleration / deceleration
 *   - position is printed on the serial monitor (115200 baud)
 *   - single-key serial commands: 'z' resets position to zero, 'e' enables/disables
 *     the driver, 't' runs a test move
 *   - line-based protocol for the PC application (one command per line, '\n'):
 *
 *       PC -> Arduino               Arduino -> PC
 *       CMD:PING                    RSP:PONG
 *       CMD:STEP:<n>                RSP:OK, then RSP:DONE:<pos>
 *       CMD:FRAME                   RSP:OK, then RSP:DONE:<pos>   (advance 1 frame)
 *       CMD:FRAME:<k>               RSP:OK, then RSP:DONE:<pos>   (k frames, k < 0 rewinds)
 *       CMD:HOME                    RSP:OK, then RSP:DONE:<pos>   (go back to position 0)
 *       CMD:ZERO                    RSP:OK                        (current position = 0)
 *       CMD:STOP                    RSP:OK, then RSP:DONE:<pos> if a command move was running
 *       CMD:ENABLE / CMD:DISABLE    RSP:OK
 *       CMD:SET_SPEED:<steps/s>     RSP:OK
 *       CMD:SET_ACCEL:<steps/s^2>   RSP:OK
 *       CMD:SET_FRAME_STEPS:<n>     RSP:OK
 *       CMD:STATUS                  RSP:STATUS:<IDLE|MOVING|RUNNING|DISABLED>:<pos>:<frame steps>
 *       CMD:RUN                     RSP:OK, then RSP:FRAME:<k>:<pos> at every frame (continuous mode)
 *       CMD:RUN:WAIT                same, waiting for CMD:NEXT before each frame (see below)
 *       CMD:NEXT                    RSP:OK  (frame shot: the motor may go past the next frame)
 *       CMD:SET_HOLD:<steps>        RSP:OK  (where the motor waits, steps after a frame boundary)
 *
 *     Continuous mode (intermittent film transport: the film jumps one frame at each frame
 *     boundary and stays still in between). CMD:RUN turns the motor at constant speed and
 *     never stops: RSP:FRAME:<k>:<pos> is sent each time a boundary is crossed (k = 1, 2, ...;
 *     frame 0 is the one in the gate when RUN starts). CMD:STOP ends the run: the motor
 *     decelerates (frames crossed meanwhile are still reported), then RSP:DONE.
 *     CMD:RUN:WAIT adds flow control: the motor may only cross boundary k+1 once the PC has
 *     sent CMD:NEXT for frame k. Otherwise it brakes and waits <hold> steps after boundary k,
 *     where the film is still, so no frame is ever skipped.
 *
 *     Errors are reported as RSP:ERROR:<reason>. RSP:READY is sent once at boot.
 *     Any line not starting with "RSP:" is human-readable output and can be ignored.
 */

#include <AccelStepper.h>

// ---------- Pins ----------
const uint8_t PIN_PUL    = 9;
const uint8_t PIN_DIR    = 7;
const uint8_t PIN_ENA    = 5;
const uint8_t PIN_ENC_A  = 3;
const uint8_t PIN_ENC_B  = 4;
const uint8_t PIN_ENC_SW = 2;

// ---------- Settings ----------
const long  STEPS_PER_DETENT_FINE   = 50;    // motor steps per detent in FINE mode (tune)
const long  STEPS_PER_DETENT_COARSE = 200;   // motor steps per detent in COARSE mode (tune)
const float MAX_SPEED    = 500.0;   // steps/s
const float ACCELERATION = 800.0;   // steps/s^2
const long  DEFAULT_FRAME_STEPS     = 200;   // motor steps to advance one film frame (tune)
const int   TRANSITIONS_PER_DETENT  = 4;     // 4 for most KY-040 type encoders,
                                             // set to 2 if one detent moves twice
const unsigned long DEBOUNCE_MS     = 30;
const uint8_t LINE_BUFFER_SIZE      = 40;

AccelStepper motor(AccelStepper::DRIVER, PIN_PUL, PIN_DIR);

// ---------- Quadrature decoding (state table, bounce-tolerant) ----------
// index = (previous state << 2) | new state ; value = -1, 0 or +1
const int8_t QUAD_TABLE[16] = {
   0, -1, +1,  0,
  +1,  0,  0, -1,
  -1,  0,  0, +1,
   0, +1, -1,  0
};

uint8_t encoderState = 0;
int8_t  accumulator  = 0;
bool    driverEnabled = true;
bool    coarseMode    = false;
long    lastPrintedPosition = 0;
long    frameSteps    = DEFAULT_FRAME_STEPS;
bool    commandMove   = false;   // true while a move requested by the PC is running

// Continuous mode
bool    running       = false;   // CMD:RUN active
bool    runStopping   = false;   // decelerating after CMD:STOP, frames still reported
bool    waitForPc     = false;   // CMD:RUN:WAIT flow control
long    runStart      = 0;       // position of frame 0
long    framesSent    = 0;       // last frame boundary announced (RSP:FRAME)
long    framesAcked   = -1;      // last frame the PC has shot (CMD:NEXT)
long    holdSteps     = -1;      // wait point after a boundary; -1 = half a frame
bool    cruising      = false;   // running at full speed towards a far target
float   acceleration  = ACCELERATION;

// Button debounce state
bool          lastButtonReading = HIGH;
bool          buttonState       = HIGH;
unsigned long lastButtonChange  = 0;

// Serial line buffer for the PC protocol
char    lineBuffer[LINE_BUFFER_SIZE];
uint8_t lineLength   = 0;
bool    lineOverflow = false;

long currentStepSize() {
  return coarseMode ? STEPS_PER_DETENT_COARSE : STEPS_PER_DETENT_FINE;
}

void setup() {
  Serial.begin(115200);

  pinMode(PIN_ENC_A, INPUT_PULLUP);
  pinMode(PIN_ENC_B, INPUT_PULLUP);
  pinMode(PIN_ENC_SW, INPUT_PULLUP);
  pinMode(PIN_ENA, OUTPUT);
  digitalWrite(PIN_ENA, LOW);           // LOW = driver enabled on TB6600

  motor.setMaxSpeed(MAX_SPEED);
  motor.setAcceleration(ACCELERATION);
  motor.setMinPulseWidth(5);            // TB6600 needs pulses of at least ~2.5 us

  encoderState = (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B);

  Serial.println(F("Ready. Turn the encoder, press it to toggle FINE/COARSE."));
  Serial.println(F("Serial: 'z' = zero, 'e' = enable/disable, 't' = test move."));
  Serial.print(F("Step size: "));
  Serial.println(currentStepSize());
  Serial.println(F("RSP:READY"));
}

void readEncoder() {
  uint8_t newState = (digitalRead(PIN_ENC_A) << 1) | digitalRead(PIN_ENC_B);
  if (newState == encoderState) return;

  accumulator += QUAD_TABLE[(encoderState << 2) | newState];
  encoderState = newState;

  if (accumulator >= TRANSITIONS_PER_DETENT) {
    motor.moveTo(motor.targetPosition() + currentStepSize());
    accumulator = 0;
  } else if (accumulator <= -TRANSITIONS_PER_DETENT) {
    motor.moveTo(motor.targetPosition() - currentStepSize());
    accumulator = 0;
  }
}

void readButton() {
  bool reading = digitalRead(PIN_ENC_SW);

  if (reading != lastButtonReading) {
    lastButtonChange = millis();
    lastButtonReading = reading;
  }

  if ((millis() - lastButtonChange) > DEBOUNCE_MS && reading != buttonState) {
    buttonState = reading;
    if (buttonState == LOW) {           // pressed
      coarseMode = !coarseMode;
      Serial.print(coarseMode ? F("COARSE mode, step size: ") : F("FINE mode, step size: "));
      Serial.println(currentStepSize());
    }
  }
}

void setDriverEnabled(bool enabled) {
  driverEnabled = enabled;
  digitalWrite(PIN_ENA, driverEnabled ? LOW : HIGH);
  if (!driverEnabled) {
    running = false;
    runStopping = false;
    motor.setCurrentPosition(motor.currentPosition()); // cancel current move
    if (commandMove) {
      commandMove = false;
      Serial.println(F("RSP:ERROR:DISABLED"));
    }
  }
}

// ---------- PC protocol ----------

bool isMoving() {
  return motor.distanceToGo() != 0;
}

// ---------- Continuous mode ----------

long currentHoldSteps() {
  if (holdSteps >= 0 && holdSteps < frameSteps) return holdSteps;
  return frameSteps / 2;
}

// The motor may go up to the wait point of the first frame not yet shot
long runLimit() {
  return runStart + (framesAcked + 1) * frameSteps + currentHoldSteps();
}

// Keeps the motor at full speed while it can stop before the limit, and brakes onto the
// limit only when needed (a near target would make AccelStepper slow down at every frame).
// moveTo() is only called on a change: it is too slow to call on every loop.
void serviceRun() {
  if (!waitForPc) {             // non-stop: constant speed towards a far target
    if (!cruising || motor.distanceToGo() < 100000L) {
      cruising = true;
      motor.moveTo(motor.currentPosition() + 1000000L);
    }
    return;
  }
  long limit = runLimit();
  float v = motor.speed();
  long stopDistance = (long)(v * v / (2.0 * acceleration)) + 2;
  bool canCruise = motor.currentPosition() + stopDistance < limit;
  if (canCruise && !cruising) {
    cruising = true;
    motor.moveTo(motor.currentPosition() + 1000000L);
  } else if (!canCruise && (cruising || motor.targetPosition() != limit)) {
    cruising = false;
    motor.moveTo(limit);
  }
}

void startRun(bool wait) {
  if (!driverEnabled) { Serial.println(F("RSP:ERROR:DISABLED")); return; }
  if (commandMove || isMoving()) { Serial.println(F("RSP:ERROR:BUSY")); return; }
  Serial.println(F("RSP:OK"));
  running     = true;
  waitForPc   = wait;
  commandMove = true;          // RSP:DONE when the run ends
  runStart    = motor.currentPosition();
  framesSent  = 0;
  framesAcked = -1;
  cruising    = false;
  motor.moveTo(runLimit());
}

void stopRun() {
  running = false;
  runStopping = true;
  cruising = false;
  motor.stop();                // decelerates; RSP:DONE follows when stopped
}

// Announces every frame boundary crossed since the last call
void reportFrames() {
  while (motor.currentPosition() >= runStart + (framesSent + 1) * frameSteps) {
    ++framesSent;
    Serial.print(F("RSP:FRAME:"));
    Serial.print(framesSent);
    Serial.print(':');
    Serial.println(motor.currentPosition());
  }
}

// Starts a relative move requested by the PC, after checking the motor is free.
void startCommandMove(long steps) {
  if (!driverEnabled) { Serial.println(F("RSP:ERROR:DISABLED")); return; }
  if (commandMove || isMoving()) { Serial.println(F("RSP:ERROR:BUSY")); return; }
  Serial.println(F("RSP:OK"));
  if (steps == 0) {
    Serial.print(F("RSP:DONE:"));
    Serial.println(motor.currentPosition());
    return;
  }
  motor.move(steps);
  commandMove = true;
}

// Returns the text after `prefix` if `line` starts with it, NULL otherwise.
const char* argumentAfter(const char* line, const char* prefix) {
  size_t n = strlen(prefix);
  return strncmp(line, prefix, n) == 0 ? line + n : NULL;
}

void processLine(const char* line) {
  const char* arg;

  if (strcmp(line, "CMD:PING") == 0) {
    Serial.println(F("RSP:PONG"));

  } else if ((arg = argumentAfter(line, "CMD:STEP:")) != NULL) {
    startCommandMove(atol(arg));

  } else if (strcmp(line, "CMD:FRAME") == 0) {
    startCommandMove(frameSteps);

  } else if ((arg = argumentAfter(line, "CMD:FRAME:")) != NULL) {
    startCommandMove(frameSteps * atol(arg));

  } else if (strcmp(line, "CMD:HOME") == 0) {
    startCommandMove(-motor.currentPosition());

  } else if (strcmp(line, "CMD:RUN") == 0) {
    startRun(false);

  } else if (strcmp(line, "CMD:RUN:WAIT") == 0) {
    startRun(true);

  } else if (strcmp(line, "CMD:NEXT") == 0) {
    if (!running) { Serial.println(F("RSP:ERROR:NOT_RUNNING")); return; }
    if (framesAcked < framesSent) ++framesAcked;
    Serial.println(F("RSP:OK"));

  } else if ((arg = argumentAfter(line, "CMD:SET_HOLD:")) != NULL) {
    holdSteps = atol(arg);
    Serial.println(F("RSP:OK"));

  } else if (strcmp(line, "CMD:ZERO") == 0) {
    if (isMoving()) { Serial.println(F("RSP:ERROR:BUSY")); return; }
    motor.setCurrentPosition(0);
    Serial.println(F("RSP:OK"));

  } else if (strcmp(line, "CMD:STOP") == 0) {
    if (running) stopRun();
    else motor.stop();                  // decelerates; RSP:DONE follows when stopped
    Serial.println(F("RSP:OK"));

  } else if (strcmp(line, "CMD:ENABLE") == 0) {
    setDriverEnabled(true);
    Serial.println(F("RSP:OK"));

  } else if (strcmp(line, "CMD:DISABLE") == 0) {
    setDriverEnabled(false);
    Serial.println(F("RSP:OK"));

  } else if ((arg = argumentAfter(line, "CMD:SET_SPEED:")) != NULL) {
    float speed = atof(arg);
    if (speed <= 0) { Serial.println(F("RSP:ERROR:INVALID_SPEED")); return; }
    motor.setMaxSpeed(speed);
    Serial.println(F("RSP:OK"));

  } else if ((arg = argumentAfter(line, "CMD:SET_ACCEL:")) != NULL) {
    float accel = atof(arg);
    if (accel <= 0) { Serial.println(F("RSP:ERROR:INVALID_ACCEL")); return; }
    motor.setAcceleration(accel);
    acceleration = accel;
    Serial.println(F("RSP:OK"));

  } else if ((arg = argumentAfter(line, "CMD:SET_FRAME_STEPS:")) != NULL) {
    long steps = atol(arg);
    if (steps <= 0) { Serial.println(F("RSP:ERROR:INVALID_STEPS")); return; }
    if (running) { Serial.println(F("RSP:ERROR:BUSY")); return; }
    frameSteps = steps;
    Serial.println(F("RSP:OK"));

  } else if (strcmp(line, "CMD:STATUS") == 0) {
    Serial.print(F("RSP:STATUS:"));
    if (!driverEnabled)  Serial.print(F("DISABLED"));
    else if (running)    Serial.print(F("RUNNING"));
    else if (isMoving()) Serial.print(F("MOVING"));
    else                 Serial.print(F("IDLE"));
    Serial.print(':');
    Serial.print(motor.currentPosition());
    Serial.print(':');
    Serial.println(frameSteps);

  } else {
    Serial.print(F("RSP:ERROR:UNKNOWN_CMD:"));
    Serial.println(line);
  }
}

void readSerial() {
  while (Serial.available()) {
    char c = Serial.read();

    // Single-key commands from the serial monitor (only at the start of a line)
    if (lineLength == 0 && !lineOverflow && !running) {
      if (c == 'z') {
        motor.setCurrentPosition(0);
        Serial.println(F("Position reset to zero"));
        continue;
      } else if (c == 'e') {
        setDriverEnabled(!driverEnabled);
        Serial.println(driverEnabled ? F("Driver ENABLED") : F("Driver DISABLED (motor free)"));
        continue;
      } else if (c == 't') {
        motor.move(currentStepSize() * 10);   // 10 detents' worth, no encoder involved
        Serial.println(F("Test move"));
        continue;
      }
    }

    if (c == '\n' || c == '\r') {
      if (lineOverflow) {
        Serial.println(F("RSP:ERROR:LINE_TOO_LONG"));
      } else if (lineLength > 0) {
        lineBuffer[lineLength] = '\0';
        processLine(lineBuffer);
      }
      lineLength = 0;
      lineOverflow = false;
    } else if (lineLength < LINE_BUFFER_SIZE - 1) {
      lineBuffer[lineLength++] = c;
    } else {
      lineOverflow = true;
    }
  }
}

void loop() {
  if (!running) readEncoder();          // the encoder would fight the continuous run
  if (driverEnabled) motor.run();
  if (running) serviceRun();
  if (running || runStopping) reportFrames();
  readButton();
  readSerial();

  // While running, reaching the wait point is not the end of the move
  if (commandMove && !running && !isMoving()) {
    commandMove = false;
    runStopping = false;
    Serial.print(F("RSP:DONE:"));
    Serial.println(motor.currentPosition());
  }

  // print only when the motor has arrived, to keep the loop fast
  if (!running && motor.distanceToGo() == 0 && motor.currentPosition() != lastPrintedPosition) {
    lastPrintedPosition = motor.currentPosition();
    Serial.print(F("Position: "));
    Serial.println(lastPrintedPosition);
  }
}
