#!/usr/bin/env python3
"""Set the PlonkWatch clock to this PC's current UTC time, over the USB-C serial port.

For development only, until the phone link can set the clock. Talks to the
`settime` command in main/dev_console.c.

Usage:
    python tools/set_watch_time.py [port]        # port defaults to /dev/ttyACM0

Needs pyserial (it's in the ESP-IDF Python environment; or `pip install pyserial`).
Make sure the PC's own clock is right first (e.g. `timedatectl` shows NTP synced).
"""
import sys
import time

import serial  # pyserial

DEFAULT_PORT = "/dev/ttyACM0"
REPLY_TIMEOUT_SECONDS = 3.0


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


def main() -> int:
    port = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_PORT

    # Open the port WITHOUT resetting the watch. On the ESP32-S3's USB serial
    # port, "RTS on while DTR is off" is esptool's reset signal. Linux turns both
    # on when the port opens; asking pyserial to turn them off flips them one at
    # a time and passes through exactly that reset state. So leave both at their
    # defaults (on). Tested 2026-11-13: the old way reset the watch on every open,
    # this way never did.
    link = serial.Serial()
    link.port = port
    link.baudrate = 115200  # ignored by USB serial, but pyserial wants a value
    link.timeout = 0.2
    link.open()

    try:
        link.reset_input_buffer()  # drop old log lines
        utc_seconds = wait_for_next_whole_second()
        link.write(f"settime {utc_seconds}\n".encode("ascii"))
        link.flush()
        sent_as = time.strftime("%Y-%m-%d %H:%M:%S", time.gmtime(utc_seconds))
        print(f"Sent: settime {utc_seconds}  ({sent_as} UTC)")

        # The watch answers with a line starting "settime:", among its normal logs.
        deadline = time.time() + REPLY_TIMEOUT_SECONDS
        while time.time() < deadline:
            line = link.readline().decode("utf-8", errors="replace").strip()
            if line.startswith("settime:"):
                print(f"Watch replied: {line}")
                return 0 if line.startswith("settime: OK") else 1
        print("No reply from the watch. Is the PlonkWatch firmware running on this port?")
        return 1
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
