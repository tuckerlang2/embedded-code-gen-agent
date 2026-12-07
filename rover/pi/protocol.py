"""
protocol.py
Encodes drive frames and parses telemetry frames for the Pi<->ESP32 link.
Implements ../PROTOCOL.md exactly -- if you change a value there, change
it here and in esp32_firmware.ino, by hand. Nothing auto-syncs these.

v2 (2026-11-28): drive frame byte 3 changed from a raw servo angle to a
3-valued actuator command (idle/extend/retract, both actuators always
together); telemetry frame grew from 5 to 7 bytes to carry two soil
readings plus both actuators' home-switch and motion state. See
PROTOCOL.md's version history -- this is a breaking change, not additive.
"""
import struct

SYNC_DRIVE = 0xAA
DRIVE_FRAME_LEN = 5  # sync + 3 payload bytes + checksum (length unchanged from v1)

SYNC_TELEMETRY = 0xBB
TELEMETRY_PAYLOAD_LEN = 5  # soil1_hi, soil1_lo, soil2_hi, soil2_lo, status_flags
TELEMETRY_FRAME_LEN = 1 + TELEMETRY_PAYLOAD_LEN + 1  # sync + payload + checksum = 7

# Drive frame byte 3 values.
ACTUATOR_CMD_IDLE = 0
ACTUATOR_CMD_EXTEND = 1
ACTUATOR_CMD_RETRACT = 2

# Telemetry status_flags bit layout -- see PROTOCOL.md.
_FLAG_WATCHDOG_TRIPPED = 0x01
_FLAG_HOME1 = 0x02
_FLAG_HOME2 = 0x04
_MOTION1_SHIFT = 3
_MOTION2_SHIFT = 5
_MOTION_MASK = 0x03

_MOTION_NAMES = {0: "idle", 1: "extending", 2: "retracting", 3: "dwell"}


def encode_drive_frame(left_speed: int, right_speed: int, actuator_cmd: int = ACTUATOR_CMD_IDLE) -> bytes:
    """
    Builds a 5-byte drive frame. left_speed/right_speed are clamped to
    -100..100. actuator_cmd must be ACTUATOR_CMD_IDLE/EXTEND/RETRACT --
    both soil-probe actuators always move together, there is no way to
    command them independently at the wire level.
    """
    left = max(-100, min(100, int(left_speed)))
    right = max(-100, min(100, int(right_speed)))
    if actuator_cmd not in (ACTUATOR_CMD_IDLE, ACTUATOR_CMD_EXTEND, ACTUATOR_CMD_RETRACT):
        raise ValueError(f"actuator_cmd must be IDLE(0)/EXTEND(1)/RETRACT(2), got {actuator_cmd!r}")

    # '<bbB' = little-endian int8, int8, uint8 -- matches the ESP32's
    # int8_t, int8_t, uint8_t reading of frame[1..3].
    payload = struct.pack("<bbB", left, right, actuator_cmd)
    checksum = sum(payload) & 0xFF
    return bytes([SYNC_DRIVE]) + payload + bytes([checksum])


def stop_frame() -> bytes:
    """Convenience: a drive frame commanding zero speed, actuators idle."""
    return encode_drive_frame(0, 0, ACTUATOR_CMD_IDLE)


class TelemetryFrameParser:
    """
    Byte-at-a-time state machine for ESP32->Pi telemetry frames, mirroring
    the ESP32 firmware's own drive-frame parser (see PROTOCOL.md's
    "Resync behavior" note -- same reasoning applies here in reverse).
    Feed it bytes one at a time via `feed()`; it returns a parsed dict
    when a complete, checksum-valid frame is assembled, else None.
    """

    WAIT_SYNC = "wait_sync"
    READ_PAYLOAD = "read_payload"

    def __init__(self):
        self._state = self.WAIT_SYNC
        self._buf = bytearray(TELEMETRY_FRAME_LEN)
        self._idx = 0

    def feed(self, byte: int):
        if self._state == self.WAIT_SYNC:
            if byte == SYNC_TELEMETRY:
                self._buf[0] = byte
                self._idx = 1
                self._state = self.READ_PAYLOAD
            return None

        # READ_PAYLOAD
        self._buf[self._idx] = byte
        self._idx += 1
        if self._idx < TELEMETRY_FRAME_LEN:
            return None

        self._state = self.WAIT_SYNC
        self._idx = 0
        expected_checksum = sum(self._buf[1:6]) & 0xFF
        if self._buf[6] != expected_checksum:
            return None  # discard silently, same reasoning as firmware side

        soil1_raw = (self._buf[1] << 8) | self._buf[2]
        soil2_raw = (self._buf[3] << 8) | self._buf[4]
        status_flags = self._buf[5]

        motion1 = (status_flags >> _MOTION1_SHIFT) & _MOTION_MASK
        motion2 = (status_flags >> _MOTION2_SHIFT) & _MOTION_MASK

        return {
            "soil1_raw": soil1_raw,            # 0-4095
            "soil2_raw": soil2_raw,             # 0-4095
            "watchdog_tripped": bool(status_flags & _FLAG_WATCHDOG_TRIPPED),
            "home1": bool(status_flags & _FLAG_HOME1),
            "home2": bool(status_flags & _FLAG_HOME2),
            "motion1": _MOTION_NAMES.get(motion1, "?"),
            "motion2": _MOTION_NAMES.get(motion2, "?"),
        }

    def feed_bytes(self, data: bytes):
        """Feeds multiple bytes at once; returns a list of parsed frames (may be empty)."""
        results = []
        for b in data:
            result = self.feed(b)
            if result is not None:
                results.append(result)
        return results
