"""Finite serial capture; always release the port, optionally reset the device."""
import argparse
import time
from pathlib import Path
import serial
from esptool.reset import HardReset

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--port", default="COM16")
parser.add_argument("--until", required=True)
parser.add_argument("--seconds", type=float, default=30)
parser.add_argument("--log", type=Path, required=True)
parser.add_argument("--reset", action="store_true")
args = parser.parse_args()
args.log.parent.mkdir(parents=True, exist_ok=True)
device = serial.Serial(port=None, baudrate=115200, timeout=.2)
device.dtr = False
device.rts = False
device.port = args.port
matched = False
try:
    device.open()
    if args.reset:
        HardReset(device, uses_usb=True).reset()
    deadline = time.monotonic() + args.seconds
    recent = b""
    with args.log.open("wb") as log:
        while time.monotonic() < deadline:
            data = device.read(4096)
            if not data:
                continue
            log.write(data)
            log.flush()
            print(data.decode("utf-8", errors="replace"), end="", flush=True)
            recent = (recent + data)[-32768:]
            if args.until.encode() in recent:
                matched = True
                break
finally:
    device.close()
if not matched:
    raise SystemExit(f"Timed out waiting for {args.until!r}; port released")
