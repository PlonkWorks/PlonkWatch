#!/usr/bin/env python3
"""Ask the PlonkWatch for its battery report, over the USB-C serial port.

Talks to the `power` command in main/dev_console.c. The watch answers with:
  - its latest run on battery: how long, the % and voltage at the start and
    end, and the rate (% per hour, and hours from full to empty)
  - ESP-IDF's power-management table since boot: how long the chip spent in
    each power mode ("SLEEP" = light sleep) and how long each power lock was held

Then it reads the battery diary (the `powerlog` command, power_log.h): one record
every 10 minutes, kept in flash, so it survives a flat battery and a reboot. It
prints a row per interval and a summary of each stretch on battery: what used
the time (light sleep, full speed, the screen, Bluetooth) and how fast the
battery went down.

How to measure (power epic #5):
  1. Charge it, unplug USB, and wear it normally (letting it run flat is fine).
  2. Plug it back into this PC.
  3. Run:  python tools/power_report.py

Usage:
    python tools/power_report.py [port] [--boots N] [--csv FILE]
        port      defaults to /dev/ttyACM0
        --boots   how many of the newest boots to show from the diary (default 2)
        --csv     also save every diary record to FILE

Needs pyserial (it's in the ESP-IDF Python environment; or `pip install pyserial`).
"""
import argparse
import csv
import datetime
import glob
import os
import shutil
import subprocess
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
LOG_PREFIX = "powerlog:"
BATTERY_MAH = 400   # Aaron confirmed his cell, 2026-12-07: 1 %/h = 4 mA

# Numbers the watch stores as codes (power_log.c, esp_system.h).
RECORD_REASONS = ["boot", "every 10 min", "USB plugged in", "USB unplugged", "low battery"]
RESET_REASONS = ["unknown", "power on", "external pin", "software restart", "CRASH (panic)",
                 "CRASH (interrupt watchdog)", "CRASH (task watchdog)", "CRASH (watchdog)", "deep sleep",
                 "BROWNOUT", "SDIO", "USB", "JTAG", "efuse", "power glitch", "CPU lockup"]
FLAG_USB, FLAG_CHARGING, FLAG_SCREEN_ON, FLAG_RESTING = 1, 2, 4, 8
MODES = ["sleep", "40MHz", "80MHz", "240MHz"]
WAKE_CAUSES = ["timer", "pin", "bt", "other"]

# To turn crash addresses into function names (only right if the watch still
# runs the firmware in build/).
REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ELF = os.path.join(REPO, "build", "plonkwatch.elf")
ADDR2LINE = "xtensa-esp32s3-elf-addr2line"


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


def ask_for_log(link: serial.Serial) -> tuple[list[str], list[dict]] | None:
    """Send `powerlog`; return (pin names, records oldest first), or None."""
    link.reset_input_buffer()
    link.write(b"powerlog\n")
    link.flush()
    pins: list[str] = []
    records: list[dict] = []
    deadline = time.time() + REPLY_TIMEOUT_SECONDS
    while time.time() < deadline:
        line = link.readline().decode("utf-8", errors="replace").rstrip()
        if LOG_PREFIX not in line:
            continue
        text = line[line.index(LOG_PREFIX) + len(LOG_PREFIX):].strip()
        deadline = time.time() + REPLY_TIMEOUT_SECONDS
        if text == "end":
            return pins, records
        if text.startswith("last crash:"):
            print(text)
        elif text.startswith("pins "):
            pins = text.removeprefix("pins ").split(",")
        elif text.startswith("rec "):
            records.append(parse_record(text.removeprefix("rec ")))
        else:
            print(f"diary: {text}")
    return None


def parse_record(text: str) -> dict:
    """One "key=value key=value ..." record from power_log.c into a dict."""
    # locks= and tasks= come last and their names may hold spaces ("Tmr Svc"),
    # so split those off before splitting the rest on spaces.
    head, _, rest = text.partition(" locks=")
    lock_text, _, task_text = rest.partition(" tasks=")
    fields = dict(item.split("=", 1) for item in head.split(" "))
    fields["locks"], fields["tasks"] = lock_text, task_text
    record = {key: int(fields[key]) for key in
              ("seq", "boot", "reason", "reset", "flags", "pct", "mv", "unix", "up_ms", "sleeps", "rejects")}
    record["crash"] = None
    if "crash" in fields:   # boot records after a crash: task,pc,caller,caller's caller
        task, *frames = fields["crash"].split(",")
        record["crash"] = (task, [int(f, 16) for f in frames if int(f, 16)])
    record["modes"] = [int(x) for x in fields["modes"].split(",")]
    record["wakes"] = [int(x) for x in fields["wakes"].split(",")]
    record["pins"] = [int(x) for x in fields["pins"].split(",")]
    record["locks"] = {}
    for lock in filter(None, fields.get("locks", "").split(";")):
        name, taken, held_ms = lock.rsplit(":", 2)
        record["locks"][name] = (int(taken), int(held_ms))
    record["tasks"] = {}
    for task in filter(None, fields.get("tasks", "").split(";")):
        name, run_ms = task.rsplit(":", 1)
        record["tasks"][name] = int(run_ms)
    return record


def lock_delta(start: dict, end: dict, name: str) -> tuple[int, float]:
    """(times taken, seconds held) for one power lock between two records."""
    taken0, held0 = start["locks"].get(name, (0, 0))
    taken1, held1 = end["locks"].get(name, (0, 0))
    if name not in end["locks"]:
        return 0, 0.0            # gone (the radio's "bt" lock only exists while it's on)
    if taken1 < taken0 or held1 < held0:
        return taken1, held1 / 1000   # deleted and re-created in between: count from 0
    return taken1 - taken0, (held1 - held0) / 1000


def find_addr2line() -> str | None:
    found = shutil.which(ADDR2LINE)
    if found:
        return found
    tools = sorted(glob.glob(os.path.expanduser(f"~/.espressif/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/{ADDR2LINE}")))
    return tools[-1] if tools else None


def name_addresses(addresses: list[int]) -> list[str]:
    """'function (file.c:line)' for each address, or the bare address."""
    bare = [f"0x{a:08x}" for a in addresses]
    tool = find_addr2line()
    if not tool or not os.path.exists(ELF):
        return bare
    try:
        out = subprocess.run([tool, "-pfC", "-e", ELF, *bare], capture_output=True, text=True, timeout=10).stdout
    except (OSError, subprocess.SubprocessError):
        return bare
    names = []
    for address, line in zip(bare, out.splitlines()):
        function, _, where = line.partition(" at ")
        if function.startswith("??"):
            names.append(address)
        else:
            names.append(f"{function} ({os.path.basename(where)})")
    return names if len(names) == len(bare) else bare


def when(record: dict) -> str:
    if record["unix"]:
        return datetime.datetime.fromtimestamp(record["unix"]).strftime("%H:%M")
    return f"+{record['up_ms'] // 60000}m"


def describe_interval(start: dict, end: dict) -> dict:
    """What happened between two records of the same boot."""
    seconds = max((end["up_ms"] - start["up_ms"]) / 1000, 1e-9)
    modes = [(b - a) / 1000 for a, b in zip(start["modes"], end["modes"])]
    screen_count, screen_s = lock_delta(start, end, "screen_on")
    _, boost_s = lock_delta(start, end, "screen_busy")
    bt_count, bt_s = lock_delta(start, end, "bt")
    return {
        "seconds": seconds,
        "used_pct": start["pct"] - end["pct"],
        "sleep_pct": 100 * modes[0] / seconds,
        "fast_pct": 100 * modes[3] / seconds,
        "screen_count": screen_count, "screen_s": screen_s, "boost_s": boost_s,
        "bt_count": bt_count, "bt_s": bt_s,
        "wakes": sum(end["wakes"]) - sum(start["wakes"]),
        "rejects": end["rejects"] - start["rejects"],
        "pins": [b - a for a, b in zip(start["pins"], end["pins"])],
    }


def print_log(pins: list[str], records: list[dict], boots_to_show: int) -> None:
    if not records:
        print("diary: empty (it starts at the first boot with this firmware)")
        return
    boots = sorted({r["boot"] for r in records})[-boots_to_show:]
    print(f"battery diary: {len(records)} records; showing boot(s) {', '.join(map(str, boots))}")
    print(f"  {BATTERY_MAH} mAh cell: 1 %/h = {BATTERY_MAH / 100:.0f} mA. Each row is the interval ENDING at that time.")
    for boot in boots:
        rows = [r for r in records if r["boot"] == boot]
        first = rows[0]
        print()
        print(f"boot {boot}: started by {RESET_REASONS[first['reset']] if first['reset'] < len(RESET_REASONS) else first['reset']}"
              f", first record at {when(first)} ({first['pct']}%, {first['mv']} mV)")
        if first["crash"]:
            task, frames = first["crash"]
            print(f"  the boot before died in task \"{task}\" at " + " <- ".join(name_addresses(frames)))
        if len(rows) < 2:
            continue
        print(f"  {'time':>5} {'batt':>9} {'used':>4} {'sleep':>6} {'240MHz':>6} {'screen on':>12} "
              f"{'bluetooth':>11} {'wakes/s':>7} {'pins ' + '/'.join(p[:3] for p in pins if p != '?'):>15}  state, why")
        for start, end in zip(rows, rows[1:]):
            d = describe_interval(start, end)
            state = ",".join(name for flag, name in ((FLAG_USB, "USB"), (FLAG_CHARGING, "charging"),
                                                    (FLAG_RESTING, "resting")) if end["flags"] & flag) or "battery"
            pin_text = "/".join(str(n) for n, p in zip(d["pins"], pins) if p != "?")
            print(f"  {when(end):>5} {end['pct']:>3}% {end['mv']:>4}mV {d['used_pct']:>3}% {d['sleep_pct']:>5.0f}% "
                  f"{d['fast_pct']:>5.0f}% {d['screen_s']:>6.0f}s x{d['screen_count']:<4} "
                  f"{d['bt_s']:>5.0f}s x{d['bt_count']:<3} {d['wakes'] / d['seconds']:>7.1f} {pin_text:>15}  "
                  f"{state}, {RECORD_REASONS[end['reason']]}")
        print_battery_stretches(rows)


def print_battery_stretches(rows: list[dict]) -> None:
    """Totals for each unbroken stretch on battery within one boot."""
    stretch: list[dict] = []
    for record in rows + [None]:
        on_battery = record is not None and not record["flags"] & FLAG_USB
        if on_battery:
            stretch.append(record)
            continue
        if record is not None and stretch:
            stretch.append(record)   # the plug-in record closes the stretch
        if len(stretch) >= 2:
            print_stretch(stretch[0], stretch[-1])
        stretch = []


def print_stretch(start: dict, end: dict) -> None:
    d = describe_interval(start, end)
    hours = d["seconds"] / 3600
    print(f"  ON BATTERY {when(start)}-{when(end)}: {hours:.1f} h, {start['pct']}% -> {end['pct']}%", end="")
    if d["used_pct"] > 0 and hours > 0.3:
        rate = d["used_pct"] / hours
        print(f" = {rate:.1f} %/h, about {rate * BATTERY_MAH / 100:.0f} mA average, {100 / rate:.0f} h full to empty")
    else:
        print(" (too little used to give a rate)")
    print(f"    time: {d['sleep_pct']:.0f}% light sleep, {d['fast_pct']:.0f}% at 240 MHz; "
          f"screen on {d['screen_s'] / 60:.1f} min over {d['screen_count']} wakes "
          f"(240 MHz boost {d['boost_s'] / 60:.1f} min); Bluetooth on {d['bt_s'] / 60:.1f} min over "
          f"{d['bt_count']} sessions; {d['wakes'] / d['seconds']:.1f} wake-ups/s, "
          f"{d['rejects']} sleeps refused")
    locks = sorted(((name, lock_delta(start, end, name)) for name in end["locks"]),
                   key=lambda item: -item[1][1])
    print("    locks held: " + ", ".join(f"{name} {held / 60:.1f} min x{taken}" for name, (taken, held) in locks[:8]))
    tasks = sorted(((name, (ms - start["tasks"].get(name, 0)) / 1000) for name, ms in end["tasks"].items()),
                   key=lambda item: -item[1])
    print("    busiest tasks (CPU s): " + ", ".join(f"{name} {s:.0f}" for name, s in tasks[:6]))


def save_csv(path: str, pins: list[str], records: list[dict]) -> None:
    with open(path, "w", newline="", encoding="utf-8") as out:
        writer = csv.writer(out)
        writer.writerow(["seq", "boot", "reason", "reset", "flags", "pct", "mv", "unix", "up_ms",
                         *[f"{m}_ms" for m in MODES], "sleeps", "rejects", *[f"wake_{c}" for c in WAKE_CAUSES],
                         *[f"pin_{p}" for p in pins], "locks", "tasks", "crash"])
        for r in records:
            writer.writerow([r["seq"], r["boot"], r["reason"], r["reset"], r["flags"], r["pct"], r["mv"], r["unix"],
                             r["up_ms"], *r["modes"], r["sleeps"], r["rejects"], *r["wakes"],
                             *r["pins"][:len(pins)],
                             ";".join(f"{n}:{t}:{h}" for n, (t, h) in r["locks"].items()),
                             ";".join(f"{n}:{ms}" for n, ms in r["tasks"].items()),
                             ",".join([r["crash"][0], *(f"0x{f:08x}" for f in r["crash"][1])]) if r["crash"] else ""])


def main() -> int:
    parser = argparse.ArgumentParser(description="Ask the PlonkWatch for its battery report.")
    parser.add_argument("port", nargs="?", default=DEFAULT_PORT)
    parser.add_argument("--boots", type=int, default=2, help="newest boots to show from the diary")
    parser.add_argument("--csv", help="also save every diary record to this CSV file")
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
        if not any(ask_for_report(link) for _ in range(ATTEMPTS)):
            print("No (complete) reply to 'power'. Is the PlonkWatch firmware running on this port?")
            return 1
        print()
        log = None
        for _ in range(ATTEMPTS):
            log = ask_for_log(link)
            if log is not None:
                break
        if log is None:
            print("No (complete) reply to 'powerlog' (firmware older than the battery diary?)")
            return 1
        pins, records = log
        print_log(pins, records, args.boots)
        if args.csv:
            save_csv(args.csv, pins, records)
            print(f"\nsaved {len(records)} records to {args.csv}")
        return 0
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
