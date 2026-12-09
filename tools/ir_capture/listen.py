"""Capture raw IR bursts from the spare C6 without modifying its flash."""

import argparse
from datetime import datetime, timedelta, timezone
import json
from pathlib import Path

PREFIX = "IR_CAPTURE_V1 "
BEIJING = timezone(timedelta(hours=8))


def parse_capture(line):
    if not line.startswith(PREFIX):
        return None

    sequence_text, start_text, timing_text = line[len(PREFIX):].split()
    sequence = int(sequence_text)
    start_us = int(start_text)
    durations = [int(value) for value in timing_text.split(",")]
    if (sequence < 1 or start_us < 1 or not 3 <= len(durations) <= 768
            or len(durations) % 2 != 1 or any(value <= 0 for value in durations)):
        raise ValueError("invalid capture length, sequence, or timing")

    return {
        "sequence": sequence,
        "board_start_us": start_us,
        "mark_level": 0,
        "time_unit": "us",
        "durations_us": durations,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="serial port, e.g. COM12")
    parser.add_argument("output", type=Path, help="new local JSONL session file")
    args = parser.parse_args()

    import serial

    port = serial.Serial(baudrate=115200, timeout=1)
    port.port = args.port
    port.dtr = False
    port.rts = False
    with port, args.output.open("x", encoding="utf-8") as output:
        print(f"Listening on {args.port}; waiting for IR_CAPTURE_READY", flush=True)
        while True:
            # readline() can return a partial record on UART timeout.
            raw = port.read_until(size=8192)
            if not raw or not raw.endswith(b"\n"):
                continue
            line = raw.decode("ascii", errors="replace").strip()
            if line.startswith(("IR_CAPTURE_READY ", "IR_CAPTURE_DROPPED ")):
                print(line, flush=True)
            try:
                frame = parse_capture(line)
            except ValueError as exc:
                print(f"Skipped invalid serial capture: {exc}", flush=True)
                continue
            if frame is None:
                continue
            frame["received_at"] = datetime.now(BEIJING).isoformat(timespec="seconds")
            output.write(json.dumps(frame, separators=(",", ":")) + "\n")
            output.flush()
            print(f"Saved burst {frame['sequence']}: {len(frame['durations_us'])} intervals, "
                  f"{sum(frame['durations_us'])} us", flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
