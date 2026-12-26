#!/usr/bin/env python3
"""Control & time-sync helper for the Seeed XIAO 7.5" ePaper Digital Clock."""

import argparse
import os
import select
import sys
import termios
import time

DEFAULT_PORT = "/dev/ttyACM0"


def send_command(port: str, cmd: str, wait_sec: float = 2.5) -> str:
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        # Raw 115200 8N1, no flow control, no HUPCL (don't reset ESP32 on close)
        attrs[0] = 0
        attrs[1] = 0
        attrs[2] = (termios.CS8 | termios.CREAD | termios.CLOCAL) & ~termios.HUPCL
        attrs[3] = 0
        attrs[4] = termios.B115200
        attrs[5] = termios.B115200
        termios.tcsetattr(fd, termios.TCSANOW, attrs)

        # Drain any stale bytes
        time.sleep(0.1)
        while True:
            r, _, _ = select.select([fd], [], [], 0.05)
            if not r:
                break
            try:
                os.read(fd, 4096)
            except BlockingIOError:
                break

        os.write(fd, (cmd.strip() + "\n").encode("utf-8"))

        out = bytearray()
        deadline = time.monotonic() + wait_sec
        while time.monotonic() < deadline:
            r, _, _ = select.select([fd], [], [], 0.1)
            if r:
                try:
                    chunk = os.read(fd, 4096)
                    if chunk:
                        out.extend(chunk)
                        if b"\n" in out and (b"OK " in out or b"ERR " in out):
                            # Give a tiny bit more for any trailing lines
                            deadline = min(deadline, time.monotonic() + 0.15)
                except BlockingIOError:
                    pass
        return out.decode("utf-8", errors="replace").strip()
    finally:
        os.close(fd)


def main():
    p = argparse.ArgumentParser(description="Control the XIAO 7.5\" ePaper Digital Clock over USB serial.")
    p.add_argument("--port", default=DEFAULT_PORT, help=f"Serial port (default: {DEFAULT_PORT})")
    sub = p.add_subparsers(dest="action", required=True)

    sub.add_parser("sync", help="Sync clock to this computer's current exact time")
    sub.add_parser("status", help="Print clock status")
    sub.add_parser("refresh", help="Force a full clean e-ink refresh")
    sub.add_parser("ntp", help="Trigger an immediate Wi-Fi NTP sync")
    sub.add_parser("scan", help="Scan visible 2.4GHz Wi-Fi networks")
    sub.add_parser("clearwifi", help="Clear saved Wi-Fi credentials")

    p_wifi = sub.add_parser("wifi", help="Save Wi-Fi credentials for automatic NTP sync")
    p_wifi.add_argument("ssid")
    p_wifi.add_argument("password")

    p_tz = sub.add_parser("tz", help="Set POSIX timezone string (e.g. EST5EDT,M3.2.0,M11.1.0)")
    p_tz.add_argument("posix_tz")

    args = p.parse_args()

    if args.action == "sync":
        # Wait until just after a whole-second boundary for sub-second accuracy
        now = time.time()
        frac = now - int(now)
        if frac > 0.1:
            time.sleep(1.0 - frac + 0.01)
        epoch = int(time.time())
        resp = send_command(args.port, f"TIME {epoch}", wait_sec=5.0)
    elif args.action == "status":
        resp = send_command(args.port, "STATUS", wait_sec=2.0)
    elif args.action == "refresh":
        resp = send_command(args.port, "REFRESH", wait_sec=6.0)
    elif args.action == "ntp":
        resp = send_command(args.port, "NTP", wait_sec=28.0)
    elif args.action == "scan":
        resp = send_command(args.port, "SCAN", wait_sec=15.0)
    elif args.action == "clearwifi":
        resp = send_command(args.port, "CLEARWIFI", wait_sec=2.0)
    elif args.action == "wifi":
        resp = send_command(args.port, f"WIFI {args.ssid}\t{args.password}", wait_sec=28.0)
    elif args.action == "tz":
        resp = send_command(args.port, f"TZ {args.posix_tz}", wait_sec=5.0)
    else:
        sys.exit(1)

    print(resp if resp else "(no response)")


if __name__ == "__main__":
    main()
