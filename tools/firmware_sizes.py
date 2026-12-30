"""Read PlatformIO build summaries and report RAM and flash in bytes."""
import argparse
import re
from pathlib import Path


def sizes(path):
    rows = {}
    env = None
    for line in path.read_text(errors="replace").splitlines():
        line = re.sub(r"\x1b\[[0-9;]*m", "", line)
        if line.startswith("Processing "):
            env = line.split()[1]
        found = re.search(r"^(RAM|Flash):.*?\(used (\d+) bytes", line)
        if env and found:
            rows.setdefault(env, {})[found[1]] = int(found[2])
    return rows


def report(current, previous):
    print("### Firmware size in bytes\n")
    print("| Panel | RAM | RAM change | Flash | Flash change |")
    print("| --- | ---: | ---: | ---: | ---: |")
    for name in ("esp32-n16r8", "esp32-n16r8-hink-e037a03-a1"):
        columns = [name]
        for label in ("RAM", "Flash"):
            value = current[name][label]
            old = previous.get(name, {}).get(label)
            columns.extend([f"{value:,}", f"{value-old:+,}" if old is not None else "—"])
        print("| " + " | ".join(columns) + " |")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("baseline", type=Path, nargs="?")
    args = parser.parse_args()
    report(sizes(args.build), sizes(args.baseline) if args.baseline else {})
