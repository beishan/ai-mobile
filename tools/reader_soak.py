"""Watch ESP reader serial telemetry without sending commands or logging book data."""
import argparse
import json
import re
import time
from collections import Counter

TURN = re.compile(r"page turn: count=(\d+) last=(\d+)ms")
MEMORY = re.compile(r"internal free/min=\d+/(\d+) B, PSRAM free/min=\d+/(\d+) B")
FAULT = re.compile(r"Guru Meditation|panic'ed|task watchdog got triggered|Brownout detector|abort\(\)", re.I)


class Monitor:
    def __init__(self):
        self.latencies = Counter()
        self.minimum = [None, None]
        self.last_count = None
        self.failures = set()
        self.last_event = None

    def consume(self, line, now):
        if FAULT.search(line):
            self.failures.add("device fault")
        if "input loop ready" in line and self.last_event is not None:
            self.failures.add("reboot")
        turn = TURN.search(line)
        if turn:
            count, elapsed = map(int, turn.groups())
            if self.last_count is not None and count != self.last_count + 1:
                self.failures.add("missing telemetry or counter reset")
            self.last_count = count
            self.latencies[elapsed] += 1
            self.last_event = now
        memory = MEMORY.search(line)
        if memory:
            for i, value in enumerate(map(int, memory.groups())):
                if self.minimum[i] is None or value < self.minimum[i]:
                    self.minimum[i] = value

    def report(self, now, target):
        errors = set(self.failures)
        n = sum(self.latencies.values())
        if n < target:
            errors.add("insufficient turns")
        if self.last_event is None or now - self.last_event > 300:
            errors.add("no turn within final five minutes")
        if None in self.minimum:
            errors.add("missing heap telemetry")
        cumulative = 0
        p95 = None
        for ms, count in sorted(self.latencies.items()):
            cumulative += count
            if cumulative * 100 >= n * 95:
                p95 = ms
                break
        return dict(turns=n, p95_ms=p95, worst_ms=max(self.latencies, default=None),
                    internal_min_bytes=self.minimum[0], psram_min_bytes=self.minimum[1],
                    errors=sorted(errors))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    parser.add_argument("--hours", type=float, default=24)
    parser.add_argument("--turns", type=int, default=10000)
    args = parser.parse_args()
    if args.hours <= 0 or args.turns <= 0:
        parser.error("positive duration and turn count required")
    import serial

    monitor = Monitor()
    with serial.Serial(port=None, baudrate=115200, timeout=1) as port:
        port.dtr = port.rts = False
        port.port = args.port
        port.open()
        start = time.monotonic()
        while time.monotonic() - start < args.hours * 3600:
            monitor.consume(port.readline().decode(errors="ignore"), time.monotonic())
    result = monitor.report(time.monotonic(), args.turns)
    print(json.dumps(result, indent=2))
    return bool(result["errors"])


if __name__ == "__main__":
    raise SystemExit(main())
