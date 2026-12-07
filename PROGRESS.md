# Progress log

Append a new entry every session. Don't delete old entries — this is the
history of decisions, not just current state. If you (or a Claude session)
need to know "why did we do it this way," it should be answerable here.

---

## 2026-07-05 — Session 1: project kickoff
- Defined the goal: agent that generates Arduino/RPi code from a structured
  spec, grounded in real hardware reference data, with a compile-check loop
  and mandatory human review before flashing.
- Decided on architecture: spec -> hardware_lookup -> codegen -> compile_check
  (loop on error) -> human review -> flash. Human review step is a hard
  safety boundary, not optional.
- Scaffolded repo structure, CLAUDE.md, and stub source files.
- Next session: implement hardware_lookup.py, seed 2-3 real board reference
  docs, wire up codegen.py to an actual LLM API call.

## 2026-07-05 — Session 2: first successful end-to-end run
(Backfilled on 2026-10-04 — this work was committed at the time but the
log entry was never written, so CLAUDE.md's "Current state" went stale.
Reconstructed from the actual code + an external record of the session.)
- Implemented hardware_lookup.py, seeded arduino_uno.md reference doc,
  wired codegen.py to the Anthropic API.
- Fixed three bugs found during first real test: .env wasn't being loaded
  (missing dotenv call with absolute path), Claude's response included
  markdown code fences that broke compilation (added _strip_code_fence),
  and a Unicode character (Ω) in generated comments broke the file write
  on Windows (added encoding="utf-8" to write_text).
- Confirmed first successful end-to-end run: PIR motion sensor + LED
  blink example, generated on attempt 1, compiled clean via arduino-cli.
- Incident: GitHub Copilot's inline suggestions silently rewrote agent.py
  twice during setup. Lesson: keep Copilot inline suggestions disabled
  inside src/ while actively building with Claude in chat.
- Next step: expand hardware_reference/ beyond Arduino Uno, test a second
  spec to validate the hardware-grounding approach generalizes.

## 2026-10-04 — Session 3: pre-flight fixes before starting rover project
- Found config/boards.yaml had raspberry_pi_4 registered with a
  reference_doc path that didn't exist on disk — hardware_lookup.py would
  have raised FileNotFoundError on first use. Not related to the rover
  work; fixed as a standing bug. Wrote hardware_reference/raspberry_pi_4.md.
- Found codegen.py was calling model "claude-sonnet-4-6", not a real model
  ID. Fixed to "claude-sonnet-5".
- Added board registry entries + reference docs for the two boards the
  rover project needs: esp32_devkitc_v4 and raspberry_pi_zero_2w. ESP32
  entry notes that the esp32 arduino-cli core isn't installed by default
  and has to be added separately (not an AVR board).
- Reconciled CLAUDE.md's "Current state" section, which still said
  "skeleton, no working code" despite Session 2's work being in the repo.
- Flagged, not resolved: spec_schema.py models one spec -> one board -> one
  file. The rover is two boards that need to agree on a shared serial
  protocol — the schema has no concept of a multi-board spec or shared
  protocol constants. Revisit if/when we want the generator (rather than
  hand-written + reviewed code) to produce both sides.

## 2026-10-04 — Session 4: rover control software, first pass
- Decided: rover/ is hand-written and reviewed, not agent-generated, for
  the reason flagged in Session 3. Revisit only if there's real appetite
  to extend spec_schema.py for multi-board specs with shared protocol
  constants.
- Designed and documented the Pi<->ESP32 serial protocol
  (rover/PROTOCOL.md): 5-byte binary frames, 50Hz drive frames from Pi
  (doubling as heartbeat), 5Hz telemetry frames from ESP32, additive
  checksum, 400ms ESP32-side watchdog that forces the Sabertooth to
  neutral independent of the Pi.
- Wrote rover/esp32_firmware/esp32_firmware.ino: parses drive frames,
  relays to Sabertooth via simplified serial (UART2), reads the soil
  probe on ADC1 (GPIO34), drives the probe servo (GPIO13, ESP32Servo
  lib), enforces the watchdog, sends telemetry. NOT YET COMPILED — this
  dev environment has no arduino-cli/ESP32 toolchain and installing one
  here failed (network allowlist blocked the installer). Must be
  compiled and reviewed locally before flashing; see rover/README.md.
- Wrote rover/pi/protocol.py (frame encode/decode) and
  rover/pi/drive_controller.py (gamepad -> serial loop, arcade-drive
  mixing, Pi-side link watchdog that sends stop on gamepad disconnect).
- Actually tested what's testable in this environment: wrote
  rover/pi/test_protocol.py (6 tests, all passing — checksum validation,
  signed-byte round-trip, corruption rejection, resync behavior) and
  smoke-tested drive_controller.py's pure logic (deadzone, arcade
  mixing, no-gamepad startup path) directly. The live serial+gamepad
  loop itself has NOT run against real hardware.
- One test bug found and fixed during this: an early resync test
  asserted a stronger guarantee than PROTOCOL.md actually makes (that a
  real frame would always survive a stray sync byte landing in the
  immediately preceding garbage) — fixed the test to match the
  documented, correct guarantee (recovery within one more frame cycle),
  not the firmware/parser.
- Next step: get this onto real hardware. Bench-test the watchdog
  (unplug Pi link mid-drive, confirm motors stop within ~400ms with
  wheels off the ground) before anything drives on grass. Then: Pi
  camera capture, phone UI, GPS/route planning (still deliberately
  deferred).
- Worked out but explicitly deferred: pin budget for 3x ultrasonic
  distance sensors, 3x status LEDs, 2x soil-probe limit switches —
  logged in rover/README.md's "Deferred scope" section, not built.
  Flagged a real voltage-mismatch risk (classic HC-SR04 ECHO is 5V,
  ESP32 is 3.3V-only) and an open question (passive logging vs. active
  obstacle avoidance) to resolve before wiring, not after.

## 2026-10-04 — Session 5: first hardware bring-up
- ESP32 firmware compiled and flashed successfully on real hardware
  (Arduino IDE, ESP32 Dev Module board, esp32:esp32 core + ESP32Servo
  library). Fixed an upload-time error along the way: Arduino IDE was
  defaulting to a board definition that uses DFU/native-USB upload
  ("No DFU capable USB device available") because the esp32:esp32 core
  wasn't installed yet, so it fell back to a different ESP32 board
  package. Installing the esp32:esp32 core and explicitly selecting
  "ESP32 Dev Module" fixed it.
- This satisfies the project's compile-check-before-review requirement
  for this file. Runtime behavior is still unverified — nothing has
  been bench-tested yet (no physical testing until solder/terminal
  breakout boards arrive).
- Next step: once hardware's in hand, bench-test the watchdog first
  (wheels off the ground) before anything else.

## 2026-10-10 — Session 6: first confirmed motor movement, two real bugs found and fixed
- Fixed `TURN_AXIS` in `drive_controller.py`: was `2` (the left trigger, not
  the right stick), left over from Session 4's assumed-not-measured Xbox
  mapping. Confirmed correct value (axis 3) against the actual controller
  in use (an "ACE GAMER T47" clone, Xbox-mode) with a new throwaway
  `rover/pi/debug_gamepad.py` script. This alone likely explained why
  turning produced no motor response even when throttle worked.
- Found and fixed a real USB hub power issue on the Pi: the controller's
  USB dongle was throwing `usb_submit_urb failed` / `dwc_otg_hcd` timeout
  errors in `dmesg`, consistent with a bus-powered hub unable to supply
  keyboard+mouse+controller+ESP32 simultaneously on a Pi Zero 2 W's
  limited USB power budget. Not yet fully resolved -- a powered hub would
  fix this properly; see Open decisions below.
- Hit and fixed an unrelated ESP32 cable issue separately (bad/charge-only
  USB-C cable was preventing `/dev/ttyUSB0` from enumerating at all).
- Hit real git repo corruption on the Pi's clone (`.git/objects` had an
  undecodable loose object, `error: inflate: data stream error`) coinciding
  exactly with `drive_controller.py` getting truncated to 0 bytes on disk.
  Disk had plenty of free space (19% used), so not a disk-full cause --
  likely an SD card hiccup or unclean shutdown. Fixed by deleting and
  re-cloning the repo fresh on the Pi (did not attempt to repair the
  corrupt git object). Flagging the Pi's SD card as worth watching if this
  recurs -- could indicate card wear.
- Root-caused "Sabertooth status LED green, zero motor movement" symptom:
  it was NOT a Sabertooth/wiring problem. The ESP32 itself was stuck in a
  boot loop (`rst:0x10 RTCWDT_RTC_RESET`, hanging at the identical flash
  read address every cycle -- confirmed via raw serial capture showing the
  ESP32's own ROM bootloader banner repeating instead of ever reaching
  `loop()`), almost certainly from a corrupted/bad firmware image on
  flash (plausibly from the same underlying instability that corrupted the
  Pi's git repo around the same time -- not confirmed as the same root
  event, but suspicious timing). Fixed by a full "Erase All Flash Before
  Sketch Upload" + reflash in Arduino IDE. Along the way, Windows had lost
  the CP210x USB-UART driver binding on the PC used to reflash (Device
  Manager Code 28) -- reinstalling the Silicon Labs CP210x VCP driver
  fixed that; this was unrelated to the ESP32 itself, confirmed because
  the Pi's Linux kernel driver for the same chip never had an issue.
- Confirmed via telemetry: ESP32 now boots clean, sends valid telemetry
  frames, and correctly reports `watchdog_tripped` based on whether valid
  drive frames are arriving.
- Result: motors confirmed driving from the gamepad for the first time.
- Open decisions / not yet done: get a powered USB hub for the Pi side
  (current bus-powered hub is marginal -- see controller USB errors
  above). Bench-test the watchdog (wheels off ground, unplug Pi<->ESP32
  link, confirm motors stop within ~400ms) -- still not done, now that
  driving actually works this becomes the next real safety-relevant step
  before any unsupervised operation. Removed the temporary debug print
  added mid-session to `drive_controller.py` once the Pi-send-side was
  confirmed working.

## 2026-10-11 — Session 7: auto-start on boot
- Added `rover/pi/rover-drive.service` (systemd unit) so
  `drive_controller.py` survives a power cycle without manually
  restarting it -- the gap that prompted this was the rover going
  silent after a power-off/on because nothing was re-launching the
  script. `Restart=on-failure` / `RestartSec=5` handles the ESP32 not
  having enumerated as `/dev/ttyUSB0` yet at boot, instead of a fixed
  delay.
- Discussed (not built): a phone-based status/control app for future
  battery indicator, remote shutdown button, trip-time logging, etc.
  Flagged two real hardware gaps up front rather than discovering them
  later: (1) battery % needs a fuel-gauge IC or ADC voltage divider --
  nothing today reports battery state; (2) remote power-ON from fully
  off is not just software -- the Pi's GPIO isn't live when off, so it
  needs a UPS/power-management HAT (e.g. PiJuice) or a separate latching
  relay circuit, not an app button alone. Remote shutdown (software-only,
  via a scoped sudoers rule) and trip logging are straightforward
  whenever this gets built.
- Decided: driving stays on the gamepad, not a phone touchscreen UI --
  wired/local USB input over WiFi for the safety-relevant control path.

## 2026-10-22 — Session 8: camera stream for phone FPV viewing
- User's direction: skip the watchdog bench test for now -- this build
  target is an investor demo, not unsupervised field driving. Explicit,
  not an oversight; logged here so it isn't mistaken for one later.
  Revisit before any driving beyond a controlled demo.
- Wrote `rover/pi/camera_stream.py`: live MJPEG stream from the Pi
  Camera Module 3 (IMX708, autofocus, chosen over v2/HQ/Wide variants
  for autofocus at variable soil/plant distance without v2's fixed focus
  or HQ's bulkier fixed-mount form factor) via `picamera2`, viewable in
  a phone browser (`http://<pi-ip>:8080/`). Deliberately decoupled from
  `drive_controller.py`/`protocol.py`/the ESP32 link -- this is a
  view-only addition for FPV-style driving (phone for video, gamepad for
  control), and losing the stream does not touch the drive-safety path.
  Use case: 3D-printed bracket mounting the phone to the Xbox controller.
- Added `rover/pi/rover-camera.service` for boot auto-start, same
  Restart=on-failure pattern as rover-drive.service, but running the
  system python3 (not the venv) since `picamera2` is an apt package tied
  to libcamera, not pip-installable -- not added to requirements.txt for
  that reason.
- NOT YET RUN on real hardware -- no arduino-cli-style toolchain here for
  picamera2/libcamera either; needs the camera module physically
  connected to the Pi's CSI port and `sudo apt install python3-picamera2`
  before first real test. Default resolution (640x480) and bitrate
  (4 Mbps) are a starting guess for keeping latency low over the Pi Zero
  2 W's WiFi for FPV use -- not measured against real driving conditions
  yet.
- Next step: test the stream on actual hardware, confirm latency is
  usable for driving-by-video, then revisit the watchdog test before
  this goes beyond a demo setting.

## 2026-10-23/24 — Session 9: first real hardware test, camera dropout chased, flip added
- First real power-cycle-after-sitting test: after a day powered off,
  the rover didn't drive. Root cause: `rover-drive.service` had been
  pushed to the repo but never actually installed on the Pi (`systemctl
  status` returned "could not be found") -- Session 7 created the file
  but installation was never confirmed done. Installed and enabled it
  now; confirmed the Xbox controller showing "Player 2" on its LED is a
  Windows Xinput-slot artifact, not relevant to Linux/pygame joystick
  enumeration -- ruled out as a cause, not the actual issue.
- Same gap existed for `rover-camera.service` -- also never installed.
  Installing it surfaced a real hardware fault: `rpicam-hello
  --list-cameras` returned "No cameras available," i.e. the CSI
  connection had failed entirely (not previously tested after the
  config fix from Session 8 -- that session confirmed detection once,
  right after the fix, but this was the first test after a power-cycle
  and physical handling in between).
- Diagnosed: not a resource conflict (`ps aux` showed nothing else
  holding the camera), not CMA memory exhaustion (256MB reserved,
  confirmed via `dmesg | grep cma`, far more than 640x480 needs), not
  Pi power/undervoltage (`vcgencmd get_throttled` stayed `0x0` across
  multiple checks, including one timed right after a fresh pipeline
  failure). Power-cycling the Pi (never hot-plugging the CSI cable --
  confirmed this can damage the sensor/interface) and reseating the
  ribbon cable at both ends restored detection.
- After reseating, hit a second, different symptom: the service stayed
  "active (running)" per systemd (so no crash/restart), but libcamera
  logged "Camera frontend has timed out! Please check that your camera
  sensor connector is attached securely. Alternatively, try another
  cable and/or sensor" partway through streaming (~45s in), after which
  the capture pipeline silently stopped producing frames while the
  HTTP server kept running -- i.e. the stream looked "up" to systemd but
  was actually dead. This is a real gap in `camera_stream.py`: no
  watchdog/restart logic for a stalled-but-not-crashed capture pipeline.
  Not fixed this session -- flagging as a known gap, not resolved.
- User reported the stream working after being told to mount the camera
  upside-down to route the CSI cable in its physical position. Added a
  `--flip` CLI option to `camera_stream.py` (libcamera `Transform`,
  180-degree rotation) so the video displays right-side up despite the
  inverted mount; `rover-camera.service` now passes `--flip` by default.
  Root cause of the earlier timeout was NOT conclusively isolated
  (cable damage vs. strain from the upside-down mounting position vs.
  something else, since power was ruled out) -- stream is working now,
  but this is a watch item, not a confirmed fix. If it recurs, the
  cable (possibly stressed by the upside-down mount) is the next thing
  to swap, not something to re-diagnose from scratch.
- Confirmed again: watchdog bench test still not done, per the
  project's own explicit decision to skip it for the current investor-
  demo build (see Session 8).

## 2026-11-19 — Session 10: 4WD conversion, second Sabertooth 2x12
- User is converting the rover from 2WD to 4WD skid-steer and has the
  second Sabertooth 2x12 motor driver in hand.
- Researched whether a native 4-channel driver exists in this power
  class before committing to two separate units: checked the
  Sabertooth product line (2x10 -> 2x12 -> 2x25 [discontinued] ->
  2x32, all dual-channel) and Basicmicro RoboClaw (also dual-channel
  only). No 4-channel equivalent found -- two dual-channel units, one
  per axle, is the standard approach, not a workaround. Also flagged
  (unresolved, informational only -- user already bought a matching
  2x12): the newer Sabertooth 2x32 uses USB/DEScribe software
  configuration rather than DIP switches, and whether it supports
  "Simplified Serial" the same way as the 2x12 could not be confirmed
  -- buying a second 2x12 sidesteps this risk entirely.
- Architecture: FRONT Sabertooth (existing, Serial2/GPIO17) keeps
  driving front-left/front-right; REAR Sabertooth (new) added on
  Serial1, remapped to GPIO19 TX / GPIO27 RX (both were already listed
  as free "margin" pins in `rover/README.md`'s deferred-scope pin
  table, now consumed). Both Sabertooths receive IDENTICAL left/right
  speed bytes every frame -- `PROTOCOL.md`'s frame format needed NO
  change, since it already only carries two logical speed values.
- Updated this session: `esp32_firmware.ino` (dual-Sabertooth init in
  `setup()`, both `sendSabertoothDrive()`/`sendSabertoothStop()` now
  write to both UARTs), `PROTOCOL.md` (added a short 4WD note pointing
  at the firmware and wiring diagram, no frame-format change),
  `rover/README.md` (status section, pin budget, "before this drives
  real motors" checklist), and new `rover/wiring_diagram.md` (Mermaid
  block diagram of the dual-Sabertooth wiring).
- **NOT done this session, flagged explicitly in the updated docs, not
  silently assumed:** (1) the updated firmware has not been compiled
  or flashed on real hardware; (2) whether the hardware E-stop relay's
  cut covers both Sabertooths' power feed or only the original one --
  a new, real safety question introduced by this conversion, not a
  pre-existing item; (3) the REAR unit's DIP-switch mode/baud has not
  been physically verified against the firmware's 9600-baud simplified-
  serial assumption (same open item the FRONT unit already had,
  unresolved); (4) the watchdog bench test, already explicitly deferred
  per the investor-demo decision (Session 8), is a bigger physical
  event on 4 motors than 2 -- worth the user reconsidering, not
  re-decided here.
- Next step: physically wire the REAR Sabertooth per
  `wiring_diagram.md`, verify both units' DIP switches, confirm E-stop
  coverage, then compile/flash/test before any driving.

## 2026-11-19 — Session 11: E-stop and DIP-switch items confirmed by user
- User confirmed two of the three open items from Session 10:
  1. The hardware E-stop relay's cut covers BOTH Sabertooths' power
     feed (not just the original/FRONT unit's).
  2. The REAR Sabertooth's DIP switches are set identically to the
     FRONT unit's.
- Precision on what (2) does and doesn't resolve: it confirms the two
  units won't disagree with each other, collapsing "two independent
  unverified baud assumptions" into one shared one. It does NOT
  independently confirm that shared setting is actually 9600 baud /
  simplified serial -- neither unit's physical switches have ever been
  read off and checked against `SABERTOOTH_BAUD` in the firmware. That
  remains the one open pre-flight item, now single instead of doubled.
- Updated `rover/README.md`, `rover/wiring_diagram.md`, and a firmware
  comment in `esp32_firmware.ino` to reflect both confirmations
  precisely (not overclaiming the baud assumption is resolved).
- Remaining open items before first power-up: the shared baud/DIP
  check above; compiling and flashing the updated 4WD firmware (not
  yet done); common ground + independent power feed for the REAR unit
  (not yet confirmed on the physical build); the watchdog bench test
  (still explicitly deferred per the Session 8 investor-demo decision).
- Next step: physically wire per `wiring_diagram.md`, do the one
  shared DIP/baud check, then compile/flash/test.

## 2026-11-28 — Session 12: 4WD confirmed driving, bench actuator validated, dual-probe integration (v2), v3 roadmap decided
- **4WD (Session 10-11 design) confirmed on real hardware.** Physically
  wired, compiled, flashed, driven. Found and fixed a real wiring
  defect: front-right motor was reversed -- corrected at the motor
  leads. `rover-drive.service` and `rover-camera.service` both confirmed
  auto-starting cleanly on boot (journal logs show clean startup, no
  manual intervention needed).
- **Standalone bench project (tack-and-pinion linear actuator, SG90 +
  home-switch homing + selector switch) fully debugged and validated
  on real hardware this session** (separate, not-git-tracked bench
  project -- see earlier context for the full debugging trail: baud
  mismatch, pin-mode/pull-resistor mixups, selector truth-table
  corrections, and a real ESP32Servo library bug where `read()` returns
  `-1` both as its unattached default AND specifically after
  `write(0)`, which was silently wedging the retract logic). Final fix:
  track commanded angle in application code, never call `servo.read()`.
  User confirmed working.
- **Autonomy architecture discussion (paper only, no hardware bought
  yet):** chose 360° 2D LiDAR over a TF-Luna array (nav2/SLAM
  compatibility, `LaserScan` message; explicitly dropped topography/
  elevation mapping as out of scope -- wrong data dimensionality for a
  horizontal 2D scan). Compute: user initially proposed splitting
  compute across the 2 existing Pi Zero 2 W boards (one for drivetrain/
  IO, one for LiDAR/SLAM) rather than buying a Pi 5. Flagged that this
  is a real mitigation for compute *contention* with the safety
  watchdog, but does NOT fix the underlying risk -- SLAM is single-
  board-bound (can't parallelize one SLAM instance across two hosts),
  each board is still only a weak quad A53@1GHz/512MB, and splitting
  adds new WiFi latency/bandwidth cost (scan data has to cross the
  Pi-to-Pi link) that a single-board design wouldn't have. **User
  decided not to half-measure this and is stepping up to a Pi 5 for
  v3** instead of the 2-board split. Also discussed, resolved by
  existing architecture (no new bus protocol needed): a "communication
  bus" question for scaling multiple ESP32s/Pis -- current topology is
  a star (Pi as central coordinator, ESP32s as command-following
  peripherals, no ESP32-to-ESP32 coordination needed), so USB hub
  fanout (Pi-to-many-ESP32s) and ROS2/DDS over WiFi (Pi-to-Pi) already
  cover it; CAN bus/I2C/RS-485 would only matter if ESP32s ever needed
  direct peer coordination, which they don't currently.
- **Rover versioning decided:** current build is v2 (4WD + dual
  soil-probe actuators + data logging, home-WiFi range only). v3,
  intended as the beta launch, will add: Pi 5 (compute upgrade,
  decided above), 360° 2D LiDAR, scale from 2 to up to 4 linear
  actuators, a rover-hosted WiFi access point for operating outside
  home WiFi range, and longer-range command/telemetry hardware
  (antennas/controllers not yet chosen) to support autonomous or FPV
  operation away from home WiFi.
- **v2 build: integrated the validated bench actuator design into the
  real rover firmware** (NOT a separate accessories ESP32 -- both
  actuators live on the existing drivetrain ESP32, alongside the
  pre-existing single un-homed probe servo/ADC pins, which this
  replaces). Confirmed with the user: shared control via the same Xbox
  controller already used to drive (not a physical selector switch),
  combined-only (one button pair moves both actuators together, to
  preserve other buttons for camera snapshot/record/home-stub, per the
  mapping confirmed earlier this session), and both actuators now need
  home-switch homing (the original single-probe code had none).
  - New pin assignments, grounded against
    `hardware_reference/esp32_devkitc_v4.md`'s safe-GPIO/ADC1 lists:
    actuator 1 (retrofit) keeps its existing servo (GPIO13) and soil
    ADC (GPIO34) pins, adds a NEW home switch on GPIO4; actuator 2
    (new) gets servo=GPIO14, soil ADC=GPIO35, home switch=GPIO32.
  - `esp32_firmware.ino`: ported the bench-validated state machine
    (interruptible, 250ms dwell-on-reversal, non-blocking `millis()`
    pacing, `currentAngle` tracked in code rather than trusting
    `servo.read()`) as a reusable `Actuator` struct, two instances, both
    homed concurrently on boot before accepting Pi commands. Watchdog
    extended to also force both actuators idle on Pi-link timeout, not
    just the drivetrain -- same reasoning as the existing Sabertooth
    stop, newly applied to the actuators since they can now hold a
    commanded motion indefinitely.
  - **`PROTOCOL.md` v2, a breaking change, not additive:** drive-frame
    byte 3 changed from a raw 0-180 servo angle to a 3-valued
    `actuator_cmd` (idle/extend-both/retract-both) -- a direct-angle
    protocol is fundamentally incompatible with home-switch-based
    homing, which needs a command, not a position. Telemetry frame grew
    from 5 to 7 bytes to carry both probes' soil readings plus a
    status-flags byte encoding watchdog state, both home-switch states,
    and both actuators' motion states.
  - `pi/protocol.py` and `pi/test_protocol.py` updated to match; all 7
    unit tests pass (`python3 test_protocol.py`).
  - `pi/drive_controller.py`: LB (held) = extend both, RB (held) =
    retract both, replacing the old one-shot raw-angle buttons;
    actuators forced idle on controller disconnect, same as drive
    speed. Button indices (LB=4, RB=5) are an UNCONFIRMED common-SDL
    guess, not yet verified with `debug_gamepad.py` -- flagged
    explicitly, not silently assumed, given `TURN_AXIS` was already
    wrong once this same way (Session 6).
  - `pi/soil_logger.py` (new): appends every telemetry reading,
    timestamped (UTC ISO + monotonic seconds), to a local CSV, flushed
    after every write (the rover can lose power at any time in the
    field) -- satisfies "record the data so I can pull later" without
    building a live dashboard, per this project's scope discipline.
    Smoke-tested manually (writes a valid header + rows).
- **Real gaps, explicitly NOT resolved this session (flagged in
  README.md, not buried):** `ACTUATOR1/2_EXTEND_ANGLE` and
  `_RETRACT_STEP_SIGN` are still placeholder values for BOTH units,
  never jog-tested even once (same gap the bench project always had,
  now doubled); the LB/RB button indices are an unverified guess; the
  new firmware has not been compiled or flashed on real hardware yet;
  the home-switch wiring convention is carried over from the bench
  project, not independently re-confirmed for however the rover's
  switches end up wired; camera snapshot/record-toggle buttons and the
  "return home" stub (confirmed in design earlier this session) were
  intentionally NOT built in this pass -- scoped out to focus
  specifically on the actuator integration that was asked for.
- Next step: jog-test both actuators for real `EXTEND_ANGLE`/
  `RETRACT_STEP_SIGN` values, confirm LB/RB indices with
  `debug_gamepad.py`, compile+flash the v2 firmware, bench-test the
  actuator watchdog (pull the Pi link mid-extend/retract, confirm it
  stops on its own), then build the still-queued camera snapshot/
  record/home-stub buttons. After v2 is closed out: begin v3 (Pi 5
  procurement, LiDAR procurement, WAP setup, long-range comms
  research).

## 2026-11-29 — Session 13: soil sensor hardware confirmed, GPIO-gated power added
- User confirmed the actual soil-probe hardware (previously assumed
  generic/capacitive in the firmware's own comments): an Icstation
  2-pack resistive probe + LM393-style comparator breakout (AO analog,
  DO digital-threshold, only AO used). Looked up the datasheet and
  listing rather than relying on memory: spec'd 3.3-5V (one listing to
  12V), <20mA draw, AO scales directly off VCC (not independently
  regulated/clamped) -- confirmed each sensor must be powered from
  3.3V, not 5V, or AO can exceed the ESP32 ADC's 3.3V max and risk the
  pin.
- Flagged a second, separate real issue: resistive probes corrode via
  electrolysis under continuous power, unlike capacitive probes (which
  the firmware's comments had wrongly assumed). User asked for
  GPIO-gated power as the mitigation.
- **Implemented in `esp32_firmware.ino`:** added
  `ACTUATOR1/2_SOIL_POWER_PIN` (GPIO25/26, free per
  `hardware_reference/esp32_devkitc_v4.md`'s safe-GPIO list) to switch
  each sensor's `+` instead of tying it to 3.3V directly. Added a new
  non-blocking `updateSoilSampling()` state machine per actuator:
  energizes the sensor, waits `SOIL_SETTLE_MS` (20ms, an unconfirmed
  conservative guess -- no settle time found in either datasheet),
  takes one `analogRead()`, caches it in `Actuator.lastSoilRaw`,
  de-energizes, repeats every `SOIL_SAMPLE_INTERVAL_MS` (200ms).
  Deliberately non-blocking (no `delay()`), matching the rest of this
  firmware's design -- a blocking settle delay would have stalled
  actuator stepping and watchdog checking on every sample cycle.
  `sendTelemetryIfDue()` now reads the cached value instead of calling
  `analogRead()` directly, decoupling the sensor's own gate/settle
  timing from the telemetry cadence.
- Flagged, not silently resolved: driving ~20mA directly from a GPIO is
  within the ESP32's absolute per-pin max (40mA) but above the
  commonly-cited continuous-drive recommendation (~12mA); duty-cycled
  at ~10% here, judged reasonable but not verified-safe. Documented a
  MOSFET high-side switch as the fallback if brownout/ADC noise shows
  up in practice.
- Updated `README.md` with the confirmed sensor hardware facts, the
  wiring requirement (`+` to the gate pin, not a rail), and an added
  pre-flight checklist item. No protocol change needed -- this is
  internal to the ESP32 side; the Pi never sees raw sensor power state,
  only the same soil ADC values as before.
- Next step: unchanged from Session 12 (jog-test both actuators,
  confirm LB/RB button indices, compile+flash, bench-test actuator
  watchdog) -- plus now also confirm each sensor's wiring matches the
  gated-power pinout before first power-up.

## 2026-12-07 — Session 14: pushed dual-actuator build, raised extend angle to max travel
- Pushed the full 2026-11-28/29 dual-actuator + GPIO-gated-soil-power
  work to GitHub (`7f691b8`) -- it had been sitting uncommitted locally
  since Session 13, which would have blocked the Pi from pulling it.
- User confirmed: only actuator 1 is physically installed right now;
  decided NOT to add any firmware special-casing for actuator 2's
  absence (it's electrically harmless as analyzed -- floating PWM
  output, home pin reads permanently not-home via internal pulldown,
  floating ADC noise on its soil channel -- just a ~3s longer boot and
  meaningless actuator-2 telemetry/log rows until it's wired).
- User reported `EXTEND_ANGLE`=90 (placeholder) wasn't reaching far
  enough into the ground and estimated needing "2.5x" more throw.
  Looked up the SG90 datasheet rather than doing the arithmetic blind:
  confirmed it's a standard positional servo physically limited to
  180 degrees total travel (1-2ms pulse width = 0-180), not a
  continuous-rotation unit -- so a literal 90*2.5=225 target is not
  achievable regardless of firmware. Asked whether the real fix was a
  mis-set extend target, a different home position, or a mechanical
  (gearing/bracket) change. **User's answer: test the physical limit
  directly** -- set `extendAngle` to 180 (max SG90 travel) for both
  actuators and observe, while separately reworking the sensor
  bracket/mount to get the rest of the needed reach mechanically.
  (Retract is unaffected -- it's already home-switch-bounded, not a
  fixed angle target, so no change was needed there.)
- Updated `esp32_firmware.ino`: `extendAngle` 90 -> 180 for both
  actuators (actuator 2 updated too for consistency/when it's
  eventually installed, even though only actuator 1 is wired).
  Flagged explicitly as a deliberate limit-test, not a confirmed-safe
  value — running the servo to exactly 180 every cycle leaves no
  margin against its own internal end-stop; watch for stalling/
  buzzing at full extend and back off (170-175) if so.
  `retractStepSign` is unchanged and still unconfirmed.
- Next step: flash this (compile steps in README unchanged), observe
  actuator 1's first real extend/retract cycle closely (margin at full
  extend, and whether the still-unconfirmed `retractStepSign` drives
  toward home or away from it), then revisit the sensor bracket design
  separately for additional mechanical reach.

## 2026-12-07 — Session 15: backed extend angle off from max to 172 before first real test
- Before ever running the 180-degree (true max SG90 travel) extend
  value on real hardware, user preemptively backed it off to **172**
  for margin against the servo's own internal end-stop, matching the
  170-175 range already flagged as the fallback in Session 14's notes.
  Updated `esp32_firmware.ino` (both actuators, for consistency) and
  `README.md` accordingly. Still not a confirmed-safe final value —
  first real extend/retract cycle on actuator 1 hasn't happened yet.
