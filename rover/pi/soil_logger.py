"""
soil_logger.py
Appends timestamped soil-probe readings (both actuators) to a local CSV
file on the Pi, so data collected in the field can be pulled later
(SCP/USB-copy the file off the Pi -- there is no live dashboard here,
deliberately, per this project's scope discipline: a pullable log file
is what was asked for, not a new service to build and maintain).

One row per telemetry frame received from the ESP32 (5 Hz, per
PROTOCOL.md) -- not just on change, so gaps in the log are visible as
gaps in wall-clock time, not ambiguous with "value didn't change."

Flushed after every write. This runs on a rover that can lose power at
any time in the field (battery, E-stop, a hard stop); buffered writes
that live only in an OS page cache until some later flush are exactly
the kind of thing that silently loses the last few minutes of data
right when something interesting (and worth reviewing later) happened.
"""
import csv
import os
import time
from datetime import datetime, timezone

CSV_FIELDNAMES = [
    "timestamp_utc",
    "monotonic_s",
    "soil1_raw",
    "soil2_raw",
    "home1",
    "home2",
    "motion1",
    "motion2",
    "watchdog_tripped",
]


class SoilLogger:
    def __init__(self, path: str):
        self.path = path
        file_is_new = not os.path.exists(path) or os.path.getsize(path) == 0
        # newline="" per Python's csv module docs -- let the csv writer
        # own line-ending handling rather than the platform text layer.
        self._fh = open(path, "a", newline="")
        self._writer = csv.DictWriter(self._fh, fieldnames=CSV_FIELDNAMES)
        if file_is_new:
            self._writer.writeheader()
            self._fh.flush()

    def log(self, reading: dict):
        row = {
            "timestamp_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
            "monotonic_s": f"{time.monotonic():.3f}",
            "soil1_raw": reading["soil1_raw"],
            "soil2_raw": reading["soil2_raw"],
            "home1": reading["home1"],
            "home2": reading["home2"],
            "motion1": reading["motion1"],
            "motion2": reading["motion2"],
            "watchdog_tripped": reading["watchdog_tripped"],
        }
        self._writer.writerow(row)
        self._fh.flush()

    def close(self):
        self._fh.close()

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()
