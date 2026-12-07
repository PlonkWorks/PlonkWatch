#!/usr/bin/env python3
"""Ask the PlonkWatch for its clock-drift and power-chip diagnostics, over USB-C.

Talks to two commands in main/dev_console.c:
  timediag  how fast the RTC drifts against the phone, how fast the ESP32's
            sleep clock drifts against the RTC, and the raw log of phone syncs
            (one per ~5-minute check-in, the newest 24 h)
  pmic      a decoded, read-only dump of the AXP2101 registers: why it last
            powered on and off, pending interrupts (and whether they hold the
            IRQ line low), charger, TS pin, key timing, rails

How to measure clock drift:
  1. Flash, then wear the watch with the phone nearby for a day (the longer
     the better; under 6 h the RTC estimate is rough). Don't reboot it: the
     log lives in RAM.
  2. Plug it into this PC and run:  python tools/diag_report.py --csv drift.csv

Usage:
    python tools/diag_report.py [port] [--csv FILE] [--only timediag|pmic]

Needs pyserial (it's in the ESP-IDF Python environment; or `pip install pyserial`).
"""
import argparse
import sys
import time

import serial  # pyserial

DEFAULT_PORT = "/dev/ttyACM0"
# Seconds of silence before giving up on a reply (the drift log is ~290 lines).
QUIET_TIMEOUT_SECONDS = 3.0
# Right after the watch is plugged in, the first command can get no reply
# (seen 2026-11-14 with tools/power_report.py), so ask once more.
ATTEMPTS = 2


def ask(link: serial.Serial, command: str) -> list[str] | None:
    """Send `command` and return its reply lines (prefix removed), or None."""
    prefix = command + ":"
    link.reset_input_buffer()  # drop old log lines
    link.write(command.encode() + b"\n")
    link.flush()

    reply = []
    deadline = time.time() + QUIET_TIMEOUT_SECONDS
    while time.time() < deadline:
        line = link.readline().decode("utf-8", errors="replace").rstrip()
        if not line:
            continue
        # A reply line can land in the middle of a log line (two tasks print a
        # character at a time), so look for the prefix anywhere in the line and
        # keep only what follows it. Lines without it are ordinary log output.
        if prefix not in line:
            continue
        text = line[line.index(prefix) + len(prefix):].strip()
        deadline = time.time() + QUIET_TIMEOUT_SECONDS
        if text == "end":
            return reply
        reply.append(text)
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description="Ask the PlonkWatch for clock and power-chip diagnostics.")
    parser.add_argument("port", nargs="?", default=DEFAULT_PORT)
    parser.add_argument("--csv", help="also save the raw phone-sync log to this CSV file")
    parser.add_argument("--only", choices=["timediag", "pmic"], help="ask for just one report")
    args = parser.parse_args()

    # Open the port WITHOUT resetting the watch: leave DTR/RTS at their defaults
    # (see tools/set_watch_time.py).
    link = serial.Serial()
    link.port = args.port
    link.baudrate = 115200  # ignored by USB serial, but pyserial wants a value
    link.timeout = 0.2
    link.open()

    commands = [args.only] if args.only else ["timediag", "pmic"]
    try:
        for command in commands:
            reply = None
            for _ in range(ATTEMPTS):
                reply = ask(link, command)
                if reply is not None:
                    break
            if reply is None:
                print(f"No (complete) reply to '{command}'. Is the PlonkWatch firmware running on this port?")
                return 1

            # The drift log's CSV rows are long and many: summarise them on screen.
            csv_rows = []
            in_csv = False
            for text in reply:
                if text.startswith("csv "):
                    in_csv = True
                    csv_rows.append(text.removeprefix("csv "))
                elif in_csv:
                    csv_rows.append(text)
                else:
                    print(f"{command}: {text}")
            if csv_rows:
                print(f"{command}: {len(csv_rows) - 1} raw sync rows" +
                      (f", saved to {args.csv}" if args.csv else " (use --csv FILE to save them)"))
                if args.csv:
                    with open(args.csv, "w", encoding="utf-8") as out:
                        out.write("\n".join(csv_rows) + "\n")
            print()
        return 0
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
