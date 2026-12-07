/*
 * esp32_firmware.ino
 *
 * Real-time I/O co-processor firmware for the yard-monitoring rover.
 * Runs on an ESP32 DevKitC V4. Responsibilities:
 *   - Receive drive + actuator commands from the Pi over USB serial
 *     (UART0) and relay drive commands to TWO Sabertooth 2x12 motor
 *     controllers over two independent TTL serial lines (Sabertooth
 *     "simplified serial" mode) -- 4WD skid-steer, added 2026-11-19.
 *     One Sabertooth per axle: FRONT (M1=front-left, M2=front-right)
 *     and REAR (M1=rear-left, M2=rear-right). Both receive the
 *     IDENTICAL left/right speed values every frame.
 *   - Drive TWO linear soil-probe actuators (SG90 servo + home-switch
 *     homing, combined-only control -- both always move together,
 *     commanded by the Pi from a single Xbox-controller button pair
 *     [LB=extend, RB=retract], not a physical selector switch). This
 *     replaces the single un-homed probe servo that was here before
 *     2026-11-28 -- see PROGRESS.md for that history. The motion state
 *     machine (interruptible, dwell-on-reversal, home-switch homing) is
 *     ported unchanged from the standalone bench project that validated
 *     it on real hardware (see PROGRESS.md), just parameterized for 2
 *     instances and driven by a Pi command byte instead of a physical
 *     3-position selector switch.
 *   - Read a resistive soil-moisture probe per actuator (2 total, each
 *     an Icstation/LM393-style comparator board) on the native ADC.
 *     Confirmed 2026-11-29: these are resistive probes, not capacitive
 *     -- powered continuously, bare-metal resistive probes corrode via
 *     electrolysis. Each sensor's VCC is GPIO-gated (ACTUATOR{1,2}_
 *     SOIL_POWER_PIN): powered only for SOIL_SETTLE_MS before each
 *     reading, off the rest of the time. Also confirmed: this sensor
 *     class is spec'd 3.3-5V (some listings to 12V) with AO scaling
 *     directly off VCC per its datasheet -- wire its `+` to the gate
 *     pin below (which only ever drives 3.3V), never straight to the
 *     Pi/ESP32's 5V rail, or AO can exceed the ESP32 ADC's 3.3V max.
 *   - Enforce a watchdog: if the Pi stops sending valid commands, force
 *     the drivetrain AND both actuators to a safe idle state,
 *     independent of anything the Pi does.
 *
 * Pin choices and all electrical facts below are grounded in
 * hardware_reference/esp32_devkitc_v4.md in the repo root (two levels up)
 * — do not change a pin assignment here without checking that doc first.
 *
 * Protocol (frame format, baud rates, timeout values) is defined in
 * ../PROTOCOL.md. This file and that doc must be kept in sync by hand.
 *
 * External library dependency: ESP32Servo (install via Arduino Library
 * Manager — search "ESP32Servo" by Kevin Harrington / madhephaestus).
 * Plain Servo.h is not ESP32-compatible; ESP32Servo provides a
 * compatible API backed by the ESP32's LEDC PWM peripheral.
 *
 * IMPORTANT, UNRESOLVED before trusting this on real hardware:
 * ACTUATOR_RETRACT_STEP_SIGN is still an UNCONFIRMED placeholder for
 * BOTH actuators (carried forward from the bench project, never
 * independently jog-tested on the rover-mounted unit) -- a wrong sign
 * drives an actuator into its hard stop instead of toward home.
 * extendAngle was raised to 180 (max SG90 travel) on 2026-12-07 as a
 * deliberate "test the physical limit" choice, not a confirmed-safe
 * final value -- see the actuators[] initializer below for why, and
 * watch for stalling/buzzing at full extend (margin, not direction,
 * is the open question there).
 */

#include <ESP32Servo.h>

// ---------------------------------------------------------------------
// Pin assignments (see hardware_reference/esp32_devkitc_v4.md)
// ---------------------------------------------------------------------
// UART0 (GPIO1 TX / GPIO3 RX) is the default `Serial` object, wired to
// the onboard USB-serial bridge -> this is the link to the Pi. Don't
// reassign these pins to anything else.
#define PI_SERIAL_BAUD 115200

// UART2, the FRONT Sabertooth link (the original, single-Sabertooth
// unit from before the 4WD conversion). TX only -- Sabertooth
// simplified serial is receive-only, so Serial2's RX pin (GPIO16) is
// wired but unused.
#define SABERTOOTH_FRONT_TX_PIN 17
#define SABERTOOTH_FRONT_RX_PIN 16  // unused, Sabertooth doesn't talk back

// UART1, the REAR Sabertooth link (added for the 4WD conversion).
// Serial1's default pins conflict with onboard flash, so it's remapped
// here to GPIO19 (TX) / GPIO27 (RX, unused) -- both were already
// reserved as free "margin" pins in this file's own pin budget before
// that change consumed them. Confirmed safe per
// hardware_reference/esp32_devkitc_v4.md: neither is a flash pin (6-11)
// or a strapping pin.
#define SABERTOOTH_REAR_TX_PIN 19
#define SABERTOOTH_REAR_RX_PIN 27  // unused, Sabertooth doesn't talk back

// ASSUMPTION, confirm against the Sabertooths' actual DIP switch
// setting before first use: simplified serial baud rates are selectable
// via onboard DIP switches (common options: 2400/9600/19200/38400).
// 9600 is the Sabertooth factory default for simplified serial mode.
// User-confirmed (2026-11-19): the REAR unit's DIP switches are set
// identically to the FRONT unit's -- the two won't disagree with each
// other. That does NOT by itself confirm the shared setting matches
// this 9600/simplified-serial assumption; neither unit's switches have
// been read off and checked against it. One check now covers both.
#define SABERTOOTH_BAUD 9600

// --- Actuator 1 (retrofit of the original single-probe pins) ---
// Servo and soil ADC pins unchanged from the pre-2026-11-28 firmware.
// Home-switch pin is NEW -- that firmware had no homing at all.
#define ACTUATOR1_SERVO_PIN 13       // PWM-safe per hardware_reference, unchanged
#define ACTUATOR1_SOIL_ADC_PIN 34    // ADC1, input-only, unchanged
#define ACTUATOR1_HOME_PIN 4         // NEW -- PWM-safe-listed general GPIO, full
                                     // internal pull-resistor support (needed for
                                     // INPUT_PULLDOWN, unlike 34-39 range)
#define ACTUATOR1_SOIL_POWER_PIN 25  // NEW, 2026-11-29 -- gates sensor 1's VCC
                                     // (corrosion mitigation, see file header).
                                     // Free per hardware_reference's safe-GPIO
                                     // list, ordinary digital output, no conflicts.

// --- Actuator 2 (new, added 2026-11-28 for the dual-probe build) ---
#define ACTUATOR2_SERVO_PIN 14       // PWM-safe per hardware_reference, free
#define ACTUATOR2_SOIL_ADC_PIN 35    // ADC1, input-only, free
#define ACTUATOR2_HOME_PIN 32        // ADC1-listed but also a normal GPIO with
                                     // full pull-resistor support, free
#define ACTUATOR2_SOIL_POWER_PIN 26  // NEW, 2026-11-29 -- gates sensor 2's VCC.
                                     // Free per hardware_reference's safe-GPIO list.

// Wiring note (2026-11-29): each soil sensor's `+` goes to its
// SOIL_POWER_PIN above, NOT directly to a 3.3V/5V rail -- the ESP32
// drives that pin HIGH only to take a reading (see SOIL_SETTLE_MS /
// updateSoilSampling() below), then LOW the rest of the time. `-`
// stays on common GND as normal; AO still goes to the existing
// ACTUATORx_SOIL_ADC_PIN unchanged.
//
// Each sensor draws <20mA per its datasheet -- within the ESP32 GPIO's
// absolute max source current (40mA/pin) but above the figure often
// cited as the conservative *continuous* drive recommendation (~12mA).
// Duty-cycled at SOIL_SETTLE_MS/SOIL_SAMPLE_INTERVAL_MS below (a ~10%
// duty cycle as configured), this is a reasonable judgment call, not a
// verified-safe spec. If you see ADC noise or brownout symptoms,
// switch to a small logic-level MOSFET as a high-side switch instead
// of driving the sensor directly from the GPIO.

// ---------------------------------------------------------------------
// Protocol constants -- MUST match ../PROTOCOL.md exactly.
// ---------------------------------------------------------------------
#define DRIVE_FRAME_SYNC 0xAA
#define DRIVE_FRAME_LEN 5          // sync + 3 payload bytes + checksum (unchanged)

#define TELEMETRY_FRAME_SYNC 0xBB
#define TELEMETRY_PAYLOAD_LEN 5    // soil1_hi, soil1_lo, soil2_hi, soil2_lo, status_flags
#define TELEMETRY_FRAME_LEN (1 + TELEMETRY_PAYLOAD_LEN + 1)  // sync + payload + checksum = 7

#define WATCHDOG_TIMEOUT_MS 400
#define TELEMETRY_INTERVAL_MS 200

// Drive frame byte[3] semantics changed 2026-11-28: it used to be a raw
// 0-180 servo angle (255 = no change). It is now a 3-valued actuator
// command -- the un-homed direct-angle-write probe control it replaced
// could not safely coexist with home-switch-based homing, so this is a
// deliberate breaking protocol change, not an additive one. See
// PROTOCOL.md's version history.
#define ACTUATOR_CMD_IDLE 0
#define ACTUATOR_CMD_EXTEND 1
#define ACTUATOR_CMD_RETRACT 2

// ---------------------------------------------------------------------
// Sabertooth simplified serial constants.
// Motor 1: 1-127 (1=full reverse, 64=stop, 127=full forward)
// Motor 2: 128-255 (128=full reverse, 192=stop, 255=full forward)
// Byte value 0 is reserved (autobaud character) -- never send it.
// ---------------------------------------------------------------------
#define SABERTOOTH_M1_STOP 64
#define SABERTOOTH_M2_STOP 192

// ---------------------------------------------------------------------
// Actuator motion tuning. UNCONFIRMED per actuator -- see the file
// header warning. Both actuators default to the same bench-tested
// pacing/dwell values; only the per-unit geometry (extend angle,
// retract direction) is expected to possibly differ once jogged.
// ---------------------------------------------------------------------
#define ACTUATOR_STEP_DELAY_MS 15
#define ACTUATOR_STEP_DEGREES 2          // doubled speed via step size, not delay
#define ACTUATOR_DWELL_MS 250            // dwell when reversing direction mid-motion
#define ACTUATOR_MAX_RETRACT_STEPS 200   // safety cutoff if switch never triggers

// ---------------------------------------------------------------------
// Soil-sensor power gating (corrosion mitigation, added 2026-11-29).
// UNCONFIRMED/tunable: SOIL_SETTLE_MS is a conservative guess for how
// long this sensor class needs after power-up before AO is trustworthy
// -- neither datasheet found for this module states a settle time.
// Widen it if readings look stale/noisy right after power-up; this is
// a judgment call, not a spec'd value.
// ---------------------------------------------------------------------
#define SOIL_SAMPLE_INTERVAL_MS 200   // how often each sensor is powered + read
#define SOIL_SETTLE_MS 20             // UNCONFIRMED -- time powered before trusting AO

enum MotionState { M_IDLE, M_EXTENDING, M_RETRACTING, M_DWELL };

struct Actuator {
  const char *name;
  int servoPin;
  int homePin;
  int soilAdcPin;
  int soilPowerPin;  // NEW 2026-11-29 -- gates the soil sensor's VCC
  Servo servo;

  // UNCONFIRMED per-unit placeholders -- jog-test and set real values
  // before trusting this on the rover. See file header.
  int extendAngle;
  int retractStepSign;

  // Tracked ourselves -- do NOT trust Servo::read(). ESP32Servo's
  // read() returns -1 both as its default/unattached sentinel AND
  // specifically after write(0) (confirmed via isolated bench test,
  // 2026-11-27), which will get a retract loop permanently stuck if it
  // relies on read() as "current position." SG90s have no real
  // position feedback anyway, so this was always just bookkeeping.
  int currentAngle;

  MotionState motionState;
  unsigned long lastStepMillis;
  unsigned long dwellStartMillis;
  int retractStepCount;
  bool extendHoldLogged;

  // Soil-sensor power-gating state (non-blocking, see
  // updateSoilSampling()). lastSoilRaw is the cache telemetry reads
  // from -- it does NOT call analogRead() directly, since that would
  // need the sensor already energized and settled.
  uint16_t lastSoilRaw;
  bool soilSampling;
  unsigned long soilSampleStartMillis;
  unsigned long lastSoilSampleMillis;
};

// 2026-12-07: EXTEND_ANGLE raised from the original 90 placeholder to
// 180 (max servo travel) -- the 90 target wasn't reaching far enough
// into the ground, and the user explicitly chose to test the servo's
// full physical range rather than guess an intermediate value. This is
// a deliberate "try the limit and observe" test, not a confirmed-safe
// final value: commanding exactly 180 every extend means running right
// up against the SG90's own internal end-stop on every cycle, with no
// margin -- watch for the servo stalling/buzzing at the end of travel
// (motor straining against its own gear train, not the mechanism) and
// back off a few degrees (e.g. 170-175) if so. The user is separately
// reconsidering the sensor bracket/mount to get more physical reach
// rather than relying on firmware alone.
Actuator actuators[2] = {
  { "ACT1", ACTUATOR1_SERVO_PIN, ACTUATOR1_HOME_PIN, ACTUATOR1_SOIL_ADC_PIN,
    ACTUATOR1_SOIL_POWER_PIN, Servo(), /*extendAngle=*/180, /*retractStepSign=*/-1,
    /*currentAngle=*/90, M_IDLE, 0, 0, 0, false,
    /*lastSoilRaw=*/0, /*soilSampling=*/false, /*soilSampleStartMillis=*/0,
    /*lastSoilSampleMillis=*/0 },
  { "ACT2", ACTUATOR2_SERVO_PIN, ACTUATOR2_HOME_PIN, ACTUATOR2_SOIL_ADC_PIN,
    ACTUATOR2_SOIL_POWER_PIN, Servo(), /*extendAngle=*/180, /*retractStepSign=*/-1,
    /*currentAngle=*/90, M_IDLE, 0, 0, 0, false,
    /*lastSoilRaw=*/0, /*soilSampling=*/false, /*soilSampleStartMillis=*/0,
    /*lastSoilSampleMillis=*/0 },
};

// Both actuators always receive the SAME desired motion -- combined-
// only control, confirmed design (no individual per-actuator control,
// to preserve gamepad buttons for future expansion). Set from the
// drive frame's actuator_cmd byte, and forced to M_IDLE by the
// watchdog regardless of what the Pi last commanded.
MotionState desiredActuatorMotion = M_IDLE;

// Frame-parser state (byte-at-a-time state machine, see PROTOCOL.md's
// "Resync behavior" note for why this doesn't just blindly trust SYNC).
enum ParseState { WAIT_SYNC, READ_PAYLOAD };
ParseState parseState = WAIT_SYNC;
uint8_t frameBuf[DRIVE_FRAME_LEN];
uint8_t frameIdx = 0;

unsigned long lastValidFrameMillis = 0;
unsigned long lastTelemetryMillis = 0;
bool watchdogTripped = false;

// ---------------------------------------------------------------------
// Home/limit switches. HIGH = triggered = home/retracted.
// Requires each switch's NO contact wired to 3.3V, with the ESP32 pin
// set INPUT_PULLDOWN (internal pulldown, set in setup()) -- same
// convention validated on the bench. CONFIRM this matches the actual
// rover wiring before relying on it; it is carried over from the bench
// project's wiring, not independently re-verified for the rover build.
// ---------------------------------------------------------------------
bool isHome(Actuator &a) {
  return digitalRead(a.homePin) == HIGH;
}

// ---------------------------------------------------------------------
// Motion state machine -- reacts to desiredActuatorMotion every loop
// iteration, no debounce, so a stop/reversal is as immediate as
// possible. Ported from the validated bench project, unchanged in
// logic -- only the input source changed (Pi command byte instead of a
// physical 3-position selector switch read every loop).
// ---------------------------------------------------------------------
void updateActuatorMotion(Actuator &a, MotionState desired) {
  switch (a.motionState) {
    case M_IDLE:
      if (desired == M_EXTENDING) {
        a.motionState = M_EXTENDING;
        a.extendHoldLogged = false;
      } else if (desired == M_RETRACTING) {
        a.motionState = M_RETRACTING;
        a.retractStepCount = 0;
      }
      break;

    case M_EXTENDING:
      if (desired == M_IDLE) {
        a.motionState = M_IDLE;
      } else if (desired == M_RETRACTING) {
        a.motionState = M_DWELL;
        a.dwellStartMillis = millis();
      }
      break;

    case M_RETRACTING:
      if (desired == M_IDLE) {
        a.motionState = M_IDLE;
      } else if (desired == M_EXTENDING) {
        a.motionState = M_DWELL;
        a.dwellStartMillis = millis();
      }
      break;

    case M_DWELL:
      if (millis() - a.dwellStartMillis >= ACTUATOR_DWELL_MS) {
        if (desired == M_EXTENDING) {
          a.motionState = M_EXTENDING;
          a.extendHoldLogged = false;
        } else if (desired == M_RETRACTING) {
          a.motionState = M_RETRACTING;
          a.retractStepCount = 0;
        } else {
          a.motionState = M_IDLE;
        }
      }
      break;
  }
}

// ---------------------------------------------------------------------
// Actually steps one actuator's servo, paced by ACTUATOR_STEP_DELAY_MS.
// Non-blocking -- called every loop(), only acts when the pacing
// interval has elapsed. Uses a.currentAngle (tracked ourselves), never
// a.servo.read(). Ported unchanged from the bench project.
// ---------------------------------------------------------------------
void stepActuator(Actuator &a) {
  if (millis() - a.lastStepMillis < ACTUATOR_STEP_DELAY_MS) return;
  a.lastStepMillis = millis();

  if (a.motionState == M_EXTENDING) {
    if (a.currentAngle == a.extendAngle) {
      a.extendHoldLogged = true;  // target reached, holding
      return;
    }
    int step = (a.extendAngle > a.currentAngle) ? ACTUATOR_STEP_DEGREES : -ACTUATOR_STEP_DEGREES;
    int next = a.currentAngle + step;
    if ((step > 0 && next > a.extendAngle) || (step < 0 && next < a.extendAngle)) {
      next = a.extendAngle;
    }
    a.currentAngle = next;
    a.servo.write(a.currentAngle);

  } else if (a.motionState == M_RETRACTING) {
    if (isHome(a)) {
      a.motionState = M_IDLE;
      return;
    }
    if (a.retractStepCount >= ACTUATOR_MAX_RETRACT_STEPS) {
      // Safety cutoff if the switch never triggers -- stop rather than
      // drive indefinitely into a jam. Does NOT retry on its own; the
      // Pi/operator must notice (via telemetry's home-state bits) and
      // intervene.
      a.motionState = M_IDLE;
      return;
    }
    a.currentAngle = constrain(a.currentAngle + a.retractStepSign * ACTUATOR_STEP_DEGREES, 0, 180);
    a.servo.write(a.currentAngle);
    a.retractStepCount++;
  }
}

// ---------------------------------------------------------------------
// Non-blocking soil-sensor power gating (corrosion mitigation).
// Energizes the sensor, waits SOIL_SETTLE_MS, takes one reading into
// a.lastSoilRaw, then de-energizes -- repeating every
// SOIL_SAMPLE_INTERVAL_MS. Deliberately non-blocking (no delay()),
// matching the rest of this firmware's loop() design: a blocking
// settle delay here would stall actuator stepping and watchdog
// checking by up to 2x SOIL_SETTLE_MS every cycle.
// ---------------------------------------------------------------------
void updateSoilSampling(Actuator &a) {
  unsigned long now = millis();
  if (!a.soilSampling) {
    if (now - a.lastSoilSampleMillis >= SOIL_SAMPLE_INTERVAL_MS) {
      digitalWrite(a.soilPowerPin, HIGH);
      a.soilSampling = true;
      a.soilSampleStartMillis = now;
    }
  } else {
    if (now - a.soilSampleStartMillis >= SOIL_SETTLE_MS) {
      a.lastSoilRaw = analogRead(a.soilAdcPin);
      digitalWrite(a.soilPowerPin, LOW);
      a.soilSampling = false;
      a.lastSoilSampleMillis = now;
    }
  }
}

// ---------------------------------------------------------------------
// Startup homing -- runs both actuators concurrently (not sequentially)
// so boot time doesn't double. Blocks setup() until both report home or
// both hit the safety step cutoff -- same "retract to home before
// accepting input" requirement as the bench project, now applied to
// both units before the Pi's commands are trusted.
// ---------------------------------------------------------------------
void homeAllActuatorsOnBoot() {
  for (int i = 0; i < 2; i++) {
    if (!isHome(actuators[i])) {
      actuators[i].motionState = M_RETRACTING;
      actuators[i].retractStepCount = 0;
    } else {
      actuators[i].motionState = M_IDLE;
    }
  }

  bool anyRetracting = true;
  while (anyRetracting) {
    anyRetracting = false;
    for (int i = 0; i < 2; i++) {
      if (actuators[i].motionState == M_RETRACTING) {
        stepActuator(actuators[i]);
        if (actuators[i].motionState == M_RETRACTING) anyRetracting = true;
      }
    }
  }
}

void setup() {
  Serial.begin(PI_SERIAL_BAUD);
  Serial2.begin(SABERTOOTH_BAUD, SERIAL_8N1, SABERTOOTH_FRONT_RX_PIN, SABERTOOTH_FRONT_TX_PIN);
  Serial1.begin(SABERTOOTH_BAUD, SERIAL_8N1, SABERTOOTH_REAR_RX_PIN, SABERTOOTH_REAR_TX_PIN);

  analogReadResolution(12);  // 0-4095, explicit rather than relying on core default
  analogSetPinAttenuation(ACTUATOR1_SOIL_ADC_PIN, ADC_11db);  // full ~0-3.3V input range
  analogSetPinAttenuation(ACTUATOR2_SOIL_ADC_PIN, ADC_11db);

  for (int i = 0; i < 2; i++) {
    pinMode(actuators[i].homePin, INPUT_PULLDOWN);  // NO contact wired to 3.3V, not GND
    actuators[i].servo.setPeriodHertz(50);          // standard analog servo frame rate
    actuators[i].servo.attach(actuators[i].servoPin);
    actuators[i].servo.write(actuators[i].currentAngle);  // sync physical servo to tracked start value

    pinMode(actuators[i].soilPowerPin, OUTPUT);
    digitalWrite(actuators[i].soilPowerPin, LOW);  // sensor unpowered until its first sample cycle
  }

  // Force a known-safe drivetrain state immediately on boot, before any
  // frame has arrived -- same code path the watchdog uses later.
  sendSabertoothStop();
  lastValidFrameMillis = millis();  // don't immediately read as "timed out" at t=0

  // Retract both actuators to home before accepting any Pi command --
  // same requirement the bench project validated for one actuator,
  // applied to both.
  homeAllActuatorsOnBoot();
}

void loop() {
  readIncomingFrames();
  enforceWatchdog();

  MotionState effectiveDesired = watchdogTripped ? M_IDLE : desiredActuatorMotion;
  for (int i = 0; i < 2; i++) {
    updateActuatorMotion(actuators[i], effectiveDesired);
    stepActuator(actuators[i]);
    updateSoilSampling(actuators[i]);
  }

  sendTelemetryIfDue();
}

// ---------------------------------------------------------------------
// Drive-frame reception from the Pi
// ---------------------------------------------------------------------
void readIncomingFrames() {
  while (Serial.available() > 0) {
    uint8_t b = (uint8_t)Serial.read();

    if (parseState == WAIT_SYNC) {
      if (b == DRIVE_FRAME_SYNC) {
        frameBuf[0] = b;
        frameIdx = 1;
        parseState = READ_PAYLOAD;
      }
      // else: not a sync byte, keep scanning
    } else {  // READ_PAYLOAD
      frameBuf[frameIdx++] = b;
      if (frameIdx >= DRIVE_FRAME_LEN) {
        uint8_t expectedChecksum = (uint8_t)(frameBuf[1] + frameBuf[2] + frameBuf[3]);
        if (frameBuf[4] == expectedChecksum) {
          handleValidDriveFrame(frameBuf);
        }
        // Checksum mismatch: silently discard. We do not log every
        // garbled frame over Serial -- that channel is the protocol
        // link itself, and interleaving debug text would corrupt
        // framing for whoever's parsing it next (the Pi). This is a
        // deliberate silence, not an oversight.
        frameIdx = 0;
        parseState = WAIT_SYNC;
      }
    }
  }
}

void handleValidDriveFrame(uint8_t *frame) {
  int8_t leftSpeed = (int8_t)frame[1];    // -100..100
  int8_t rightSpeed = (int8_t)frame[2];   // -100..100
  uint8_t actuatorCmd = frame[3];         // ACTUATOR_CMD_IDLE/EXTEND/RETRACT

  leftSpeed = constrain(leftSpeed, -100, 100);
  rightSpeed = constrain(rightSpeed, -100, 100);

  sendSabertoothDrive(leftSpeed, rightSpeed);

  if (actuatorCmd == ACTUATOR_CMD_EXTEND) {
    desiredActuatorMotion = M_EXTENDING;
  } else if (actuatorCmd == ACTUATOR_CMD_RETRACT) {
    desiredActuatorMotion = M_RETRACTING;
  } else {
    desiredActuatorMotion = M_IDLE;  // unrecognized byte values also fall back to idle
  }

  lastValidFrameMillis = millis();
  watchdogTripped = false;
}

// ---------------------------------------------------------------------
// Watchdog -- the actual safety mechanism. See PROTOCOL.md.
// Extended 2026-11-28 to also force the actuators idle (not just the
// drivetrain) -- leaving an actuator mid-extend/retract with no Pi
// alive to stop it is the same class of risk this watchdog exists to
// cover for the Sabertooths.
// ---------------------------------------------------------------------
void enforceWatchdog() {
  if (millis() - lastValidFrameMillis > WATCHDOG_TIMEOUT_MS) {
    sendSabertoothStop();
    watchdogTripped = true;
    // Deliberately do NOT reset lastValidFrameMillis here -- doing so
    // would make this a one-shot stop instead of a held stop. We want
    // sendSabertoothStop() to keep firing every loop iteration until a
    // genuinely new valid frame arrives and updates the timestamp itself.
    // The actuator override (effectiveDesired in loop()) is likewise
    // re-applied every iteration for as long as watchdogTripped stays
    // true, not just once.
  }
}

// ---------------------------------------------------------------------
// Sabertooth simplified-serial output
//
// Both Sabertooths get the SAME m1/m2 bytes every call -- that's the
// entire mechanism for keeping 4WD skid-steer (incl. zero-turn) working
// with no protocol or drive-logic change: front-left and rear-left are
// just two motors wired to run together, likewise front-right/rear-right.
// ---------------------------------------------------------------------
void sendSabertoothDrive(int8_t leftPercent, int8_t rightPercent) {
  uint8_t m1 = (uint8_t)map(leftPercent, -100, 100, 1, 127);
  uint8_t m2 = (uint8_t)map(rightPercent, -100, 100, 128, 255);

  // map() truncates; force exact, clean stop bytes when the commanded
  // speed is exactly zero rather than accepting whatever off-by-one
  // map() produces near the midpoint. Precision elsewhere doesn't
  // matter at yard-mowing speeds; the stop command being exact does.
  if (leftPercent == 0) m1 = SABERTOOTH_M1_STOP;
  if (rightPercent == 0) m2 = SABERTOOTH_M2_STOP;

  m1 = constrain(m1, 1, 127);
  m2 = constrain(m2, 128, 255);

  Serial2.write(m1);  // FRONT Sabertooth: M1=front-left, M2=front-right
  Serial2.write(m2);
  Serial1.write(m1);  // REAR Sabertooth: M1=rear-left, M2=rear-right
  Serial1.write(m2);
}

void sendSabertoothStop() {
  Serial2.write((uint8_t)SABERTOOTH_M1_STOP);
  Serial2.write((uint8_t)SABERTOOTH_M2_STOP);
  Serial1.write((uint8_t)SABERTOOTH_M1_STOP);
  Serial1.write((uint8_t)SABERTOOTH_M2_STOP);
}

// ---------------------------------------------------------------------
// Telemetry to the Pi -- extended 2026-11-28 to carry both soil
// readings and both actuators' home/motion status, not just one soil
// reading. See PROTOCOL.md for the new 7-byte frame layout.
// ---------------------------------------------------------------------
void sendTelemetryIfDue() {
  unsigned long now = millis();
  if (now - lastTelemetryMillis < TELEMETRY_INTERVAL_MS) return;
  lastTelemetryMillis = now;

  // Cached, non-blocking-sampled values (see updateSoilSampling()) --
  // NOT a fresh analogRead() here, since the sensors are only powered
  // briefly around their own SOIL_SAMPLE_INTERVAL_MS cadence, not
  // continuously.
  uint16_t soil1Raw = actuators[0].lastSoilRaw;  // 0-4095
  uint16_t soil2Raw = actuators[1].lastSoilRaw;  // 0-4095

  uint8_t soil1High = (uint8_t)((soil1Raw >> 8) & 0xFF);
  uint8_t soil1Low = (uint8_t)(soil1Raw & 0xFF);
  uint8_t soil2High = (uint8_t)((soil2Raw >> 8) & 0xFF);
  uint8_t soil2Low = (uint8_t)(soil2Raw & 0xFF);

  // status_flags bit layout (see PROTOCOL.md):
  //   bit0: watchdog tripped
  //   bit1: actuator 1 home switch state (1 = home/retracted)
  //   bit2: actuator 2 home switch state
  //   bits3-4: actuator 1 motion state (0=idle,1=extending,2=retracting,3=dwell)
  //   bits5-6: actuator 2 motion state (same encoding)
  //   bit7: reserved, send 0
  uint8_t statusFlags = 0;
  if (watchdogTripped) statusFlags |= 0x01;
  if (isHome(actuators[0])) statusFlags |= 0x02;
  if (isHome(actuators[1])) statusFlags |= 0x04;
  statusFlags |= ((uint8_t)actuators[0].motionState & 0x03) << 3;
  statusFlags |= ((uint8_t)actuators[1].motionState & 0x03) << 5;

  uint8_t checksum = (uint8_t)(soil1High + soil1Low + soil2High + soil2Low + statusFlags);

  Serial.write((uint8_t)TELEMETRY_FRAME_SYNC);
  Serial.write(soil1High);
  Serial.write(soil1Low);
  Serial.write(soil2High);
  Serial.write(soil2Low);
  Serial.write(statusFlags);
  Serial.write(checksum);
}
