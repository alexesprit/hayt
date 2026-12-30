#!/usr/bin/env python3
"""Reconstruct Hayt tile tuner research records without a game or third-party modules."""

import argparse
from bisect import bisect_left
from collections import Counter, defaultdict
import csv
from datetime import datetime
from html import escape
import json
import math
from pathlib import Path
import re
import statistics

ANSI = re.compile(r"\x1b\[[0-9;]*m")
TIME = re.compile(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d+Z")
FRAME = re.compile(r"metal frame summary frame=(\d+) fps=([\d.]+).*?gpu_ms=([\d.]+)")
FIELDS = re.compile(r"(\w+)=([\d.]+)")
KEY_EVENT = re.compile(r"tile tune (selected|fallback) (\d+)x(\d+) pipelines=(\w+)")
MARKS = (1, 10, 20, 30, 40, 50)
SIDES = ("driver", "32x32", "16x16", "32x16")


def timestamp(value):
    return datetime.fromisoformat(value).timestamp()


def tile_best(row):
    """Mirror tt_best for schema 2, including tie preference and the control arm."""
    key, evidence = row["key"], row["evidence"]
    baseline, mask = key[-2:]
    best = baseline
    if evidence < 8:
        return best
    for side, (_, _, _, mean, m2, gain) in enumerate(row["arms"]):
        if not mask & (1 << side) or side in (baseline, row["control"]):
            continue
        margin = 2.5 * math.sqrt(m2 / (evidence * (evidence - 1)))
        if gain > 2 and mean + margin < math.log(0.95):
            if best == baseline or mean < row["arms"][best][3] - 0.02:
                best = side
    return best


def timeline(log, start):
    entries, events, frames, research, anchors = [], [], [], [], []
    for line_no, raw in enumerate(log, 1):
        line = ANSI.sub("", raw)
        frame = FRAME.search(line)
        stamp = TIME.search(line)
        if stamp and frame:
            elapsed = timestamp(stamp[0]) - start
            frames.append((elapsed, int(frame[1]), float(frame[2]), float(frame[3])))
            anchors.append((line_no, elapsed))
        if "tile tune classes=" in line:
            entries.append({"line": line_no, **{k: float(v) if "." in v else int(v) for k, v in FIELDS.findall(line)}})
        event = KEY_EVENT.search(line)
        if event:
            fields = dict(FIELDS.findall(line))
            events.append({"line": line_no, "kind": event[1], "width": int(event[2]), "height": int(event[3]),
                           "pipeline": event[4], "side": int(fields["side"]), "rounds": int(fields["rounds"]),
                           "evidence": int(fields["evidence"]), "gain_us": float(fields["gain_us"])})
        if "hayt_metal: tile research " in line:
            research.append(json.loads(line.split("hayt_metal: tile research ", 1)[1]))
    if not anchors:
        return entries, events, frames, research
    lines = [line for line, _ in anchors]
    for record in entries + events:
        split = bisect_left(lines, record["line"])
        left = anchors[split - 1] if split else (0, 0)
        right = anchors[split] if split < len(anchors) else left
        fraction = (record["line"] - left[0]) / (right[0] - left[0]) if right != left else 0
        record |= {"elapsed_s": left[1] + (right[1] - left[1]) * fraction,
                   "earliest_s": left[1], "latest_s": right[1] if split < len(anchors) else None}
    return entries, events, frames, research


def write_csv(path, rows):
    if rows:
        columns = list(dict.fromkeys(key for row in rows for key in row))
        with path.open("w", newline="") as out:
            writer = csv.DictWriter(out, fieldnames=columns)
            writer.writeheader()
            writer.writerows(rows)


def key_name(key):
    return "/".join(str(item) if not isinstance(item, list) else ".".join(map(str, item)) for item in key)


def ranking(cache, frames):
    rows = []
    for row in cache["classes"]:
        key = row["key"]
        best = tile_best(row)
        if best == key[-2]:
            continue
        n = row["evidence"]
        _, _, _, mean, m2, gain = row["arms"][best]
        margin = 2.5 * math.sqrt(m2 / (n * (n - 1)))
        exposure = row["visits"] / 1000 / frames
        # Recover a scale from the reported paired absolute and relative effects.
        # Bounds expressed this way are sensitivity scenarios, not a frame-time CI.
        scale = gain / -math.expm1(mean)
        rows.append(dict(key=key_name(key), pipelines=key[0], width=key[1], height=key[2],
                         formats="/".join(map(str, key[3])), actions=key[4], draws_bin=key[5],
                         instances_bin=key[6], work_bin=key[7], indirect_bin=key[8],
                         baseline=SIDES[key[-2]], choice=SIDES[best], preferred=SIDES[row["preferred"]],
                         evidence=n, rounds=row["rounds"], discarded=row["discarded_rounds"],
                         regressions=row["regressions"], window_visits=row["visits"],
                         occurrences_per_reported_frame=row["visits"] / frames, gain_us=gain,
                         paired_percent=100 * math.expm1(mean), proxy_ms_per_frame=gain * exposure,
                         sensitivity_low_ms_per_frame=-math.expm1(mean + margin) * scale * exposure,
                         sensitivity_high_ms_per_frame=-math.expm1(mean - margin) * scale * exposure))
    return sorted(rows, key=lambda row: -row["proxy_ms_per_frame"])


def chart(path, title, panels, duration):
    """Small vector charts with text, exact scale labels and explicit series names."""
    width, height = 1000, 76 + 206 * len(panels)
    left, right = 97, 952
    ink, mute, grid = "#172a43", "#465a70", "#d8e2ed"
    body = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}" role="img">',
            f"<title>{escape(title)}</title>", f'<rect width="{width}" height="{height}" fill="#f8fbff"/>']

    def text(x, y, value, size=13, color=mute, extra=""):
        body.append(f'<text x="{x}" y="{y}" font-family="sans-serif" font-size="{size}" fill="{color}" {extra}>{escape(value)}</text>')

    text(36, 38, title, 22, ink, 'font-weight="bold"')
    for index, (label, note, maximum, series) in enumerate(panels):
        y = 77 + index * 206
        top, bottom = y + 29, y + 151
        text(36, y, label, 16, ink, 'font-weight="bold"')
        text(963, y, note, 12, extra='text-anchor="end"')
        for notch in range(5):
            py = bottom - (bottom - top) * notch / 4
            body.append(f'<path d="M{left},{py} H{right}" stroke="{grid}" fill="none"/>')
            value = maximum * notch / 4
            text(left - 11, py + 4, f"{value:,.0f}" if maximum >= 16 else f"{value:.2f}", extra='text-anchor="end"')
        for step in range(0, int(duration) + 1, 60):
            px = left + (right - left) * step / duration
            text(px, bottom + 18, f"{step // 60}:00", 11, extra='text-anchor="middle"')
        legend_x = left
        for name, color, kind, points in series:
            coords = [(left + (right - left) * t / duration, bottom - (bottom - top) * v / maximum)
                      for t, v in points]
            if kind == "dot" or len(coords) == 1:
                for x, yy in coords:
                    body.append(f'<circle cx="{x:.2f}" cy="{yy:.2f}" r="5" fill="{color}"/>')
            elif coords:
                xy = " ".join(f"{x:.2f},{yy:.2f}" for x, yy in coords)
                dash = 'stroke-dasharray="6 4"' if kind == "dash" else ""
                body.append(f'<polyline points="{xy}" stroke="{color}" stroke-width="2.5" fill="none" {dash}/>')
            if name:
                text(legend_x, bottom + 38, name, 12, color, 'font-weight="bold"')
                legend_x += 27 + 7 * len(name)
    text(right, height - 12, "Elapsed since launch (minutes:seconds)", 12, extra='text-anchor="end"')
    body.append("</svg>")
    path.write_text("\n".join(body) + "\n")


def research_exports(out, windows):
    interval_rows, set_rows, summary = [], [], []
    totals = defaultdict(Counter)
    previous_frames, previous_eligible = 0, 0
    cumulative_gain = 0.0
    previous_sets = [0] * len(windows[0]["evictions_by_set"])
    cumulative = ("admissions", "probation_hits", "probation_rejections", "blocked_admissions", "evictions_with_free_slots",
                  "evictions_at_capacity", "reusable_evictions", "evicted_rounds", "evidence_readmissions", "relearned_choices",
                  "accepted_rounds", "discarded_rounds", "probe_requests", "cpu_samples", "classification_cpu_ns", "lookup_cpu_ns")
    prior = {}
    for window in windows:
        if window["schema"] != 1:
            raise ValueError("expected research telemetry schema 1")
        unkeyed_visits, unkeyed_applied, unkeyed_probes, unkeyed_gain = window["omitted"]
        gain = unkeyed_gain
        delta_frames = window["real_present_requests"] - previous_frames
        for values in window["rows"]:
            row = dict(zip(window["columns"], values, strict=True))
            key = row.pop("key")
            name = key_name(key)
            identity = {"key": name, "pipelines": key[0], "width": key[1], "height": key[2]}
            interval_rows.append(identity | {"elapsed_ms": window["end_ms"], "present_requests": delta_frames} | row)
            totals[(name, key[0], key[1], key[2])].update({field: row[field] for field in
                                                          ("visits", "applied", "probes", "applied_gain_us")})
            gain += row["applied_gain_us"]
        cumulative_gain += gain
        current_sets = window["evictions_by_set"]
        for index, (previous, current) in enumerate(zip(previous_sets, current_sets, strict=True)):
            set_rows.append(dict(elapsed_ms=window["end_ms"], set_index=index, evictions=current - previous,
                                 cumulative_evictions=current))
        previous_sets = current_sets
        delta = {"interval_" + name: window[name] - prior.get(name, 0) for name in cumulative if name in window}
        samples = delta.get("interval_cpu_samples", 0)
        if samples:
            delta["classification_ns_per_sample"] = delta["interval_classification_cpu_ns"] / samples
            delta["lookup_ns_per_sample"] = delta["interval_lookup_cpu_ns"] / samples
        occupancy = {f"sets_with_{used}_occupied_ways": count for used, count in enumerate(window.get("set_occupancy_histogram", []))}
        summary.append({k: v for k, v in window.items() if k not in {"rows", "columns", "evictions_by_set", "omitted", "set_occupancy_histogram", "scheduler"}}
                       | {"interval_requests": delta_frames, "interval_eligible": window["eligible"] - previous_eligible,
                          "interval_applied_gain_us": gain, "interval_ms_per_request": gain / 1000 / delta_frames if delta_frames else None,
                          "cumulative_applied_gain_us": cumulative_gain, "unkeyed_visits": unkeyed_visits,
                          "unkeyed_applied": unkeyed_applied, "unkeyed_probes": unkeyed_probes,
                          "unkeyed_gain_us": unkeyed_gain} | delta | occupancy)
        prior = window
        previous_frames, previous_eligible = window["real_present_requests"], window["eligible"]
    write_csv(out / "telemetry-windows.csv", summary)
    write_csv(out / "telemetry-classes.csv", interval_rows)
    write_csv(out / "telemetry-sets.csv", set_rows)
    scheduler_exports(out, windows)
    ranks = [dict(key=key, pipelines=pipelines, width=width, height=height, **counts,
                  estimated_ms_per_present=counts["applied_gain_us"] / 1000 / previous_frames if previous_frames else None)
             for (key, pipelines, width, height), counts in totals.items() if counts["applied"]]
    write_csv(out / "telemetry-ranked.csv", sorted(ranks, key=lambda row: -row["applied_gain_us"]))

    def points(field, scale=1):
        return [(row["end_ms"] / 1000, row[field] / scale) for row in summary]

    elapsed = max(summary[-1]["end_ms"] / 1000, 1)
    chart(out / "telemetry-convergence.svg", "Tile learning during the recorded session", [
        ("Distinct eligible classes", "Approximate cardinality", max(4, max(row["distinct_estimate"] for row in summary)),
         [("Distinct keys", "#086f91", "line", points("distinct_estimate"))]),
        ("Reusable choices", "Exact resident inventory", max(4, max(row["reusable"] for row in summary)),
         [("Reusable choices", "#087556", "line", points("reusable"))]),
        ("Estimated cumulative encoder seconds", "Includes the unapportioned estimate", max(0.04, cumulative_gain / 1e6),
         [("Applied-choice estimate", "#6d36a6", "line", points("cumulative_applied_gain_us", 1e6))]),
    ], elapsed)
    chart(out / "telemetry-cache-pressure.svg", "Tile cache pressure during the recorded session", [
        ("Resident classes", "Snapshots", max(row.get("capacity", 256) for row in summary),
         [("Resident", "#086f91", "line", points("resident"))]),
        ("Cumulative cache replacements", "Separated by total occupancy at replacement",
         max(4, max(row[field] for row in summary for field in ("evictions_at_capacity", "evictions_with_free_slots"))),
         [("At capacity", "#6d36a6", "line", points("evictions_at_capacity")),
          ("With free slots", "#a34d21", "line", points("evictions_with_free_slots"))]),
    ], elapsed)


def scheduler_exports(out, windows):
    counters, histograms, undermeasured = [], [], []
    lanes, exposure, leases = [], [], []
    latest = None
    for window in windows:
        scheduler = window.get("scheduler")
        if not scheduler:
            continue
        identity = dict(elapsed_ms=window["end_ms"], policy=scheduler["policy"])
        counters.append(identity | {field: scheduler[field] for field in
                        ("live_alternates", "reload_qualified", "undermeasured_classes")})
        for period in ("session", "window"):
            for name, value in scheduler[period].items():
                if isinstance(value, list):
                    for bin_index, count in enumerate(value):
                        histograms.append(identity | dict(period=period, histogram=name, bin=bin_index, count=count))
                else:
                    counters[-1][f"{period}_{name}"] = value
            attribution = scheduler.get("attribution", {}).get(period)
            if attribution:
                if period == "session":
                    latest = identity | {"attribution": attribution,
                                         "inter_sample_interval": scheduler[period]["inter_sample_interval"],
                                         "duration_bin_edges_ms": scheduler["duration_bin_edges_ms"]}
                for lane, stats in attribution["lanes"].items():
                    lanes.append(identity | dict(period=period, lane=lane) |
                                 {key: value for key, value in stats.items() if key != "denials"} | stats["denials"])
                for reason, stats in attribution["denial_exposure"].items():
                    known = stats["known_baseline_cost"]
                    candidates = dict(zip(("driver", "32x32", "16x16", "32x16"),
                                          stats["candidate_exposures"], strict=True))
                    exposure.append(identity | dict(period=period, reason=reason) | candidates |
                                    {k: v for k, v in stats.items() if k != "candidate_exposures"} |
                                    {"mean_known_baseline_us": stats["baseline_cost_sum_us"] / known if known else None})
                for occupancy, count in enumerate(attribution["lease_occupancy"]):
                    leases.append(identity | dict(period=period, occupancy_before_admission=occupancy,
                                                 admission_attempts=count, peak_occupancy=attribution["lease_peak"]))
        for group in ("live_reload_disagreements", "lost_qualification", "window_lost_qualification"):
            counters[-1].update({f"{group}_{reason}": count for reason, count in scheduler[group].items()})
        for values in scheduler["undermeasured"]:
            row = dict(zip(scheduler["undermeasured_columns"], values, strict=True))
            row["key"] = key_name(row["key"])
            undermeasured.append(identity | row)
    write_csv(out / "telemetry-scheduler.csv", counters)
    write_csv(out / "telemetry-scheduler-histograms.csv", histograms)
    write_csv(out / "telemetry-undermeasured.csv", undermeasured)
    if latest:
        write_csv(out / "telemetry-lanes.csv", lanes)
        write_csv(out / "telemetry-denial-exposure.csv", exposure)
        write_csv(out / "telemetry-round-leases.csv", leases)
        by_lane = latest["attribution"]["lanes"]
        latest["totals"] = {field: sum(lane[field] for lane in by_lane.values()) for field in
                            ("opportunities", "reservations", "issues", "admission_issues", "continuation_issues",
                             "accepted_rounds", "expired_rounds", "cap_hit_submissions", "cap_hit_without_probe",
                             "optimized_passes", "applied_gain_us", "selected_choice_applications",
                             "selected_choice_gain_us")}
        (out / "telemetry-scheduler-summary.json").write_text(json.dumps(latest, indent=2) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("provenance", type=Path)
    parser.add_argument("cache", type=Path, help="saved schema 2 cache for historical reconstruction, or '-' with telemetry")
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    meta = json.loads(args.provenance.read_text())
    start = timestamp(meta["started_at"])
    duration = timestamp(meta["completed_at"]) - start
    with args.log.open(errors="replace") as source:
        entries, events, frames, windows = timeline(source, start)
    if windows:
        research_exports(args.out, windows)
        return
    if not frames or not entries:
        parser.error("expected real-frame summaries and tuner counters, or research snapshots")
    cache = json.loads(args.cache.read_text())
    if cache["schema"] != 2:
        parser.error("expected tuning cache schema 2")
    ranks = ranking(cache, frames[-1][1])
    write_csv(args.out / "classes-ranked.csv", ranks)
    write_csv(args.out / "observed-frames.csv",
              [dict(elapsed_s=t, frame=f, fps=fps, gpu_ms=ms) for t, f, fps, ms in frames])
    write_csv(args.out / "historical-windows.csv", entries)
    write_csv(args.out / "historical-events.csv", events)
    dimensions = defaultdict(lambda: dict(classes=0, visits=0, proxy_ms_per_frame=0.0))
    for row in ranks:
        d = dimensions[(row["width"], row["height"])]
        d["classes"] += 1
        d["visits"] += row["window_visits"]
        d["proxy_ms_per_frame"] += row["proxy_ms_per_frame"]
    totals = [dict(width=w, height=h, **d) for (w, h), d in dimensions.items()]
    write_csv(args.out / "dimensions-ranked.csv", sorted(totals, key=lambda r: -r["proxy_ms_per_frame"]))
    milestones = []
    for mark in MARKS:
        selections = [e for e in events if e["kind"] == "selected"]
        entry = next((e for e in entries if e["changes"] >= mark), None)
        prior = [e for e in entries if entry and e["line"] < entry["line"]]
        milestones.append(dict(change=mark, first_report_s=entry["elapsed_s"] if entry else None,
                               previous_report_s=prior[-1]["elapsed_s"] if prior else 0,
                               printed_selection_s=selections[mark - 1]["elapsed_s"] if len(selections) >= mark else None,
                               printed_earliest_s=selections[mark - 1]["earliest_s"] if len(selections) >= mark else None,
                               printed_latest_s=selections[mark - 1]["latest_s"] if len(selections) >= mark else None))
    proxy = sum(row["proxy_ms_per_frame"] for row in ranks)
    low = sum(row["sensitivity_low_ms_per_frame"] for row in ranks)
    high = sum(row["sensitivity_high_ms_per_frame"] for row in ranks)
    final = entries[-1]
    touched = [c for c in cache["classes"] if c["visits"]]
    final_shapes = {(c["key"][0], c["key"][1], c["key"][2]) for c in touched}
    logged_shapes = {(e["pipeline"], e["width"], e["height"]) for e in events}
    summary = dict(duration_s=duration, last_guest_frame=frames[-1][1], terminal=final, milestones=milestones,
                   reusable=len(ranks), active_alternatives=sum(c["preferred"] != c["key"][-2] for c in cache["classes"]),
                   distinct_lower_through_exit=len(touched) + len(logged_shapes - final_shapes),
                   distinct_upper_at_last_report=final["misses"] + len(cache["classes"]),
                   proxy_ms_per_frame=proxy, sensitivity_ms_per_frame=[low, high],
                   retained_rounds=sum(c["rounds"] for c in cache["classes"]),
                   retained_discarded=sum(c["discarded_rounds"] for c in cache["classes"]),
                   retained_cheap=sum(c["cheap_rounds"] for c in cache["classes"]),
                   dimensions=totals)
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    times = [e["elapsed_s"] for e in entries]
    totals_s = [(t, frame * proxy / 1000) for t, frame, _, _ in frames]
    chart(args.out / "convergence.svg", "Apple 10 tile learning in the 12:27 session", [
        ("Cache admissions", "Admissions include relearning", 100000,
         [("Cumulative admissions", "#086f91", "line", list(zip(times, [e["discovered"] for e in entries])))]),
        ("Learning progress", "Historical reusable counts unavailable", 60,
         [("Cumulative selection changes", "#6d36a6", "line", list(zip(times, [e["changes"] for e in entries]))),
          ("Reusable decisions at exit", "#087556", "dot", [(duration, len(ranks))])]),
        ("Estimated cumulative encoder seconds", "Final policy, uniform exposure per reported frame", 1.4,
         [("Retained-exposure scenario", "#086f91", "line", totals_s),
          ("Sensitivity around paired gains", "#797d3d", "dash", [(t, f * high / 1000) for t, f, _, _ in frames]),
          ("", "#797d3d", "dash", [(t, f * low / 1000) for t, f, _, _ in frames])]),
    ], duration)
    rates, misses = [], []
    for left, right in zip(entries, entries[1:]):
        delta = right["elapsed_s"] - left["elapsed_s"]
        if delta <= 0:
            continue
        rates.append((right["elapsed_s"], (right["evicted"] - left["evicted"]) / delta))
        miss = right["misses"] - left["misses"]
        total = miss + right["hits"] - left["hits"]
        if total:
            misses.append((right["elapsed_s"], 100 * miss / total))
    chart(args.out / "cache-pressure.svg", "Apple 10 tile cache pressure", [
        ("Resident and settled classes", "Four ways per set", 256,
         [("Resident", "#086f91", "line", list(zip(times, [e["classes"] for e in entries]))),
          ("Settled, including baseline", "#087556", "line", list(zip(times, [e["settled"] for e in entries])))]),
        ("Cache replacements per second", "By bracketed report interval", max(300, math.ceil(max((y for _, y in rates), default=0) / 50) * 50),
         [("Replacements / second", "#6d36a6", "line", rates)]),
        ("Eligible lookup miss rate (%)", "By bracketed report interval", 16,
         [("Misses / eligible lookups", "#a34d21", "line", misses)]),
    ], duration)


if __name__ == "__main__":
    main()
