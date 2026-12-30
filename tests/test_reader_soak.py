"""Replay device telemetry without a serial port."""
from tools.reader_soak import Monitor


def test_monitor():
    monitor = Monitor()
    assert monitor.report(1, 1)["errors"]
    monitor.consume("memory page turn: internal free/min=150/130 B, PSRAM free/min=500/400 B", 0)
    for count in range(1, 10001):
        monitor.consume(f"page turn: count={count} last={count % 100}ms avg=50ms max=99ms", count)
    result = monitor.report(10001, 10000)
    assert not result["errors"] and result["internal_min_bytes"] == 130
    assert result["p95_ms"] == 94 and result["worst_ms"] == 99
    assert monitor.report(10400, 10000)["errors"]
    monitor.consume("input loop ready", 10002)
    monitor.consume("Guru Meditation Error", 10003)
    monitor.consume("page turn: count=1 last=25ms", 10004)
    assert len(monitor.report(10005, 10000)["errors"]) == 3


if __name__ == "__main__":
    test_monitor()
    print("Serial telemetry replay, percentiles, stale data, fault and reset detection passed")
