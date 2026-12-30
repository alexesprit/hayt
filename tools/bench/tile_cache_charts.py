#!/usr/bin/env python3
"""Render the native Apple 10 tile cache replay CSV as standalone SVG charts."""

import argparse
import csv
from html import escape
from pathlib import Path


SCENARIOS = dict(survivors="Survivors", transient="One-off tail", bursts="Burst tail",
                 large="900 recurring", scenes="Scene changes", conflict="Set conflicts", rare="Rare expensive")
COLORS = ("#64748b", "#ab5832", "#427cc0", "#087757", "#7153a1")


def bars(path, title, subtitle, groups, scenarios, rows):
    width, left = 1100, 155
    height, pitch = 105 + 94 * len(scenarios), 94
    plot_width = 905
    body = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" role="img">',
            f'<title>{escape(title)}</title><rect width="100%" height="100%" fill="#f8fbff"/>']

    def text(x, y, value, size=13, fill="#20374c"):
        body.append(f'<text x="{x}" y="{y}" font-family="sans-serif" font-size="{size}" fill="{fill}">{escape(value)}</text>')

    text(26, 35, title, 23)
    text(26, 58, subtitle)
    for percent in (0, 25, 50, 75, 100):
        x = left + percent / 100 * plot_width
        text(x - 7, 97, f"{percent}%")
        body.append(f'<path d="M{x},104V{height - 6}" stroke="#d8e2ed"/>')
    legend_x = left
    for color, (label, *_) in zip(COLORS, groups):
        body.append(f'<rect x="{legend_x}" y="70" width="10" height="10" fill="{color}"/>')
        text(legend_x + 15, 79, label, 12)
        legend_x += max(130, 28 + len(label) * 7)
    for index, scenario in enumerate(scenarios):
        top = 107 + index * pitch
        text(25, top + 35, SCENARIOS[scenario])
        for offset, (color, (_, slots, ways, admission, retention)) in enumerate(zip(COLORS, groups)):
            value = float(rows[(scenario, slots, ways, admission, retention)]["value_pct"])
            y, length = top + 16 * offset, value / 100 * plot_width
            body.append(f'<rect x="{left}" y="{y}" width="{length:.2f}" height="12" fill="{color}"/>')
            label_inside = length > plot_width - 49
            text(left + length + (-42 if label_inside else 5), y + 10, f"{value:.1f}%", 11,
                 "#ffffff" if label_inside else "#20374c")
    path.write_text("\n".join(body + ["</svg>"]) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("replay", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    replay = args.replay.read_text().split("\ncapacity,class_bytes", 1)[0]
    keys = ("scenario", "capacity", "ways", "admission", "retention")
    rows = {tuple(row[key] if key == "scenario" else int(row[key]) for key in keys): row
            for row in csv.DictReader(replay.splitlines())}
    bars(args.out / "policy-value.svg", "Captured tile savings by cache policy",
         "Share of the replay's potential GPU encoder savings, including modeled learning time",
         [("Original", 256, 4, 0, 0), ("Admission only", 256, 4, 1, 0), ("Retention only", 256, 4, 0, 1),
          ("1024 slots, 8 ways", 1024, 8, 1, 1), ("2048 slots, 8 ways", 2048, 8, 1, 1)],
         SCENARIOS, rows)
    bars(args.out / "capacity-and-placement.svg", "Capacity and placement under recurring load",
         "Share of modeled savings captured with second-touch admission and value retention",
         [("256 slots, 4 ways", 256, 4, 1, 1), ("1024 slots, 4 ways", 1024, 4, 1, 1),
          ("1024 slots, 8 ways", 1024, 8, 1, 1), ("2048 slots, 8 ways", 2048, 8, 1, 1),
          ("4096 slots, 8 ways", 4096, 8, 1, 1)], ("large", "scenes", "conflict"), rows)


if __name__ == "__main__":
    main()
