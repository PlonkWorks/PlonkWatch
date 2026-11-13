#!/usr/bin/env python3
"""Set the PlonkWatch clock and timezone from this PC, over the USB-C serial port.

For development only, until the phone link can do it. Talks to the `settime`
and `settz` commands in main/dev_console.c.

What it sends:
  1. settime <unix seconds>   the PC's current time (UTC), at the start of a second
  2. settz <POSIX TZ>         the PC's timezone, e.g. "PST8PDT,M3.2.0,M11.1.0"
                              (read from /etc/localtime, so it includes the
                              daylight-saving rules). The watch saves it.

Usage:
    python tools/set_watch_time.py [port] [--tz POSIX_TZ | --no-tz]
        port      defaults to /dev/ttyACM0
        --tz      send this timezone instead of the PC's
        --no-tz   only set the time

Needs pyserial (it's in the ESP-IDF Python environment; or `pip install pyserial`).
Make sure the PC's own clock is right first (e.g. `timedatectl` shows NTP synced).
"""
import argparse
import sys
import time

import serial  # pyserial

DEFAULT_PORT = "/dev/ttyACM0"
REPLY_TIMEOUT_SECONDS = 3.0
LOCALTIME_FILE = "/etc/localtime"


def wait_for_next_whole_second() -> int:
    """Sleep until a new second starts, then return it as Unix seconds.

    The watch clock counts whole seconds, so sending right at the start of a
    second keeps the error to the serial delay (a few milliseconds) instead of
    up to a full second.
    """
    now = time.time()
    next_second = int(now) + 1
    time.sleep(next_second - now)
    return next_second


def pc_posix_timezone() -> str | None:
    """The PC's timezone as a POSIX TZ string, or None if it can't be found.

    Version 2+ timezone files (/etc/localtime) end with the zone written as a
    POSIX TZ string on its own line, e.g. "PST8PDT,M3.2.0,M11.1.0". That's
    exactly the format the watch understands.
    """
    try:
        data = open(LOCALTIME_FILE, "rb").read()
    except OSError:
        return None
    if not data.startswith(b"TZif") or data[4:5] < b"2":
        return None
    footer = data.rstrip(b"\n").rsplit(b"\n", 1)[-1].decode("ascii", errors="replace").strip()
    return footer or None


def send_and_wait(link: serial.Serial, command: str, reply_prefix: str) -> bool:
    """Send one command line; return True if the watch replies "<prefix> OK"."""
    link.write(f"{command}\n".encode("ascii"))
    link.flush()
    # The watch answers with a line starting with the prefix, among its normal logs.
    deadline = time.time() + REPLY_TIMEOUT_SECONDS
    while time.time() < deadline:
        line = link.readline().decode("utf-8", errors="replace").strip()
        if line.startswith(reply_prefix):
            print(f"Watch replied: {line}")
            return line.startswith(f"{reply_prefix} OK")
    print(f"No reply to '{command}'. Is the PlonkWatch firmware running on this port?")
    return False


def main() -> int:
    parser = argparse.ArgumentParser(description="Set the PlonkWatch clock and timezone from this PC.")
    parser.add_argument("port", nargs="?", default=DEFAULT_PORT)
    parser.add_argument("--tz", help="POSIX TZ string to send instead of the PC's timezone")
    parser.add_argument("--no-tz", action="store_true", help="only set the time")
    args = parser.parse_args()

    timezone = None if args.no_tz else (args.tz or pc_posix_timezone())
    if not args.no_tz and timezone is None:
        print(f"Couldn't read a timezone from {LOCALTIME_FILE}; use --tz or --no-tz.")
        return 1

    # Open the port WITHOUT resetting the watch. On the ESP32-S3's USB serial
    # port, "RTS on while DTR is off" is esptool's reset signal. Linux turns both
    # on when the port opens; asking pyserial to turn them off flips them one at
    # a time and passes through exactly that reset state. So leave both at their
    # defaults (on). Tested 2026-11-13: the old way reset the watch on every open,
    # this way never did.
    link = serial.Serial()
    link.port = args.port
    link.baudrate = 115200  # ignored by USB serial, but pyserial wants a value
    link.timeout = 0.2
    link.open()

    try:
        link.reset_input_buffer()  # drop old log lines
        utc_seconds = wait_for_next_whole_second()
        sent_as = time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(utc_seconds))
        print(f"Sending: settime {utc_seconds}  ({sent_as} UTC)")
        if not send_and_wait(link, f"settime {utc_seconds}", "settime:"):
            return 1

        if timezone is not None:
            print(f"Sending: settz {timezone}")
            if not send_and_wait(link, f"settz {timezone}", "settz:"):
                return 1
        return 0
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
