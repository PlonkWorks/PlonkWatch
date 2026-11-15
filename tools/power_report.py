#!/usr/bin/env python3
"""Ask the PlonkWatch for its battery report, over the USB-C serial port.

Talks to the `power` command in main/dev_console.c. The watch answers with:
  - its latest run on battery: how long, the % and voltage at the start and
    end, and the rate (% per hour, and hours from full to empty)
  - ESP-IDF's power-management table since boot: how long the chip spent in
    each power mode ("SLEEP" = light sleep) and how long each power lock was held

How to measure (power epic #5):
  1. Charge it, unplug USB, and wear it normally for a few hours.
  2. Plug it back into this PC.
  3. Run:  python tools/power_report.py

Usage:
    python tools/power_report.py [port]      port defaults to /dev/ttyACM0

Needs pyserial (it's in the ESP-IDF Python environment; or `pip install pyserial`).
"""
import argparse
import sys
import time

import serial  # pyserial

DEFAULT_PORT = "/dev/ttyACM0"
REPLY_TIMEOUT_SECONDS = 3.0
# Right after the watch is plugged in, the first command can get no reply
# (seen 2026-11-14), so ask once more before giving up.
ATTEMPTS = 2
REPLY_PREFIX = "power:"
REPLY_END = "power: end"


def ask_for_report(link: serial.Serial) -> bool:
    """Send `power` and print the reply. True if the whole report arrived."""
    link.reset_input_buffer()  # drop old log lines
    link.write(b"power\n")
    link.flush()

    # The report is the "power:" lines, plus ESP-IDF's table (lines without
    # the prefix) between them, so print everything from the first "power:"
    # line to "power: end". Normal log lines (they start "I (", "W (", ...)
    # can interleave; skip those.
    #
    # A report line can also land in the MIDDLE of a log line, because both
    # are written a character at a time from different tasks. Seen 2026-11-14:
    #   W (1499274) raise: INT1 still high power: last run on battery: ...
    # So look for "power:" anywhere in the line and keep only what follows.
    printing = False
    deadline = time.time() + REPLY_TIMEOUT_SECONDS
    while time.time() < deadline:
        line = link.readline().decode("utf-8", errors="replace").rstrip()
        if REPLY_PREFIX in line:
            line = line[line.index(REPLY_PREFIX):]   # drop any log text before it
            printing = True
        if not printing or line[:3] in ("I (", "W (", "E (", "D ("):
            continue
        print(line.removeprefix(REPLY_PREFIX).strip() if line.startswith(REPLY_PREFIX) else line)
        if line == REPLY_END:
            return True
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description="Ask the PlonkWatch for its battery report.")
    parser.add_argument("port", nargs="?", default=DEFAULT_PORT)
    args = parser.parse_args()

    # Open the port WITHOUT resetting the watch: leave DTR/RTS at their defaults.
    # (Turning them off one at a time passes through esptool's reset signal; see
    # tools/set_watch_time.py.)
    link = serial.Serial()
    link.port = args.port
    link.baudrate = 115200  # ignored by USB serial, but pyserial wants a value
    link.timeout = 0.2
    link.open()

    try:
        for _ in range(ATTEMPTS):
            if ask_for_report(link):
                return 0
        print("No (complete) reply to 'power'. Is the PlonkWatch firmware running on this port?")
        return 1
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
