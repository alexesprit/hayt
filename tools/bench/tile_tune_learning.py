#!/usr/bin/env python3
"""Audit persisted Apple 10 tuning evidence and periodic log counters, read-only."""

import argparse
from collections import Counter, defaultdict
import json
import math
from pathlib import Path

from tile_tune_report import key_name, tile_best, timeline, timestamp, write_csv

MIN_EVIDENCE = 8
THRESHOLD = math.log(0.95)


def arms(row):
    baseline, mask = row['key'][-2:]
    return [a for a in range(4) if mask & (1 << a) and a not in (baseline, row['control'])]


def interval(row, arm):
    n = row['evidence']
    _, _, _, mean, m2, gain = row['arms'][arm]
    margin = 2.5 * math.sqrt(m2 / (n * (n - 1)))
    return mean - margin, mean + margin, gain, mean


def outcome(row):
    baseline = row['key'][-2]
    choice = tile_best(row)
    if choice != baseline:
        return 'alternative'
    if row['evidence'] < MIN_EVIDENCE:
        return 'insufficient_evidence'
    if all(interval(row, a)[0] >= THRESHOLD for a in arms(row)):
        return 'confident_baseline'
    return 'inconclusive'


def raw_valid(row):
    return sum(arm[0] for arm in row['arms'])


def coverage(rows, before):
    results = []
    for lo, hi in ((0, 0), (1, 11), (12, 31), (32, 99), (100, 511), (512, 999), (1000, None), (0, None)):
        group = [r for r in rows if r['visits'] >= lo and (hi is None or r['visits'] <= hi)]
        result = Counter({'classes': len(group), 'visits': sum(r['visits'] for r in group)})
        for row in group:
            result[outcome(row)] += 1
            result['has_valid_sample'] += raw_valid(row) > 0
            result['has_any_interval'] += any(a[0] or a[1] for a in row['arms'])
            result['never_accepted'] += row['rounds'] == 0
            result['accepted_1_to_7'] += 0 < row['rounds'] < MIN_EVIDENCE
            result['accepted_8_plus'] += row['rounds'] >= MIN_EVIDENCE
            result['evidence_reset_below_threshold'] += row['rounds'] >= MIN_EVIDENCE and row['evidence'] < MIN_EVIDENCE
            result['at_least_one_cheap_round'] += row['cheap_rounds'] > 0
            result['cheap_only_completed_rounds'] += row['cheap_rounds'] > 0 and not row['rounds']
            result['live_preference_fails_export'] += row['preferred'] != row['key'][-2] and outcome(row) != 'alternative'
            prior = before.get(key_name(row['key']))
            if prior:
                result['in_prior_snapshot'] += 1
                result['no_counter_change_since_prior'] += (
                    row['arms'] == prior['arms'] and row['rounds'] == prior['rounds']
                    and row['discarded_rounds'] == prior['discarded_rounds'] and row['cheap_rounds'] == prior['cheap_rounds'])
        results.append(dict(min_visits=lo, max_visits=hi, **result))
    return results


def losses(before, after):
    lost = []
    for key, old in before.items():
        old_arm = tile_best(old)
        if old_arm == old['key'][-2]:
            continue
        row = after.get(key)
        if row and outcome(row) == 'alternative':
            continue
        result = dict(key=key, width=old['key'][1], height=old['key'][2], old_arm=old_arm,
                      old_evidence=old['evidence'], old_rounds=old['rounds'], old_visits=old['visits'],
                      old_gain_us=old['arms'][old_arm][5], old_control=old['control'], old_observed=old['baseline_observed'])
        if not row:
            result['status'] = 'absent_from_saved_cache'
        else:
            result.update(status=outcome(row), live_arm=row['preferred'], new_control=row['control'],
                          new_observed=row['baseline_observed'], new_evidence=row['evidence'], new_rounds=row['rounds'],
                          new_visits=row['visits'], new_gain_us=row['arms'][old_arm][5],
                          new_paired_mean=row['arms'][old_arm][3], new_regressions=row['regressions'],
                          old_regressions=old['regressions'])
            if row['evidence'] >= MIN_EVIDENCE:
                low, high, gain, mean = interval(row, old_arm)
                result.update(new_ratio_lower=math.exp(low)-1, new_ratio_upper=math.exp(high)-1,
                              floor_failed=gain <= 2, effect_failed=mean >= THRESHOLD,
                              confidence_failed=high >= THRESHOLD, became_control=row['control'] == old_arm)
        lost.append(result)
    return lost


def grouped_estimates(rows, fields, pair_dimensions=False, work_pair_offset=None):
    results = defaultdict(list)
    for r in rows:
        parts = r['key'].copy()
        if pair_dimensions:
            parts[1:3] = [(x + 31) // 32 for x in parts[1:3]]
        if work_pair_offset is not None and parts[7]:
            parts[7] = 1 + (parts[7] - 1 + work_pair_offset) // 2
        results[key_name([f for i, f in enumerate(parts) if i not in fields])].append(r)
    joined = [g for g in results.values() if len(g) > 1]
    measured = [[r for r in g if outcome(r) in ('alternative', 'confident_baseline')] for g in joined]
    return dict(groups=len(results), removed_exact_keys=len(rows)-len(results), multi_key_groups=len(joined),
                visits_in_multi_key_groups=sum(r['visits'] for g in joined for r in g),
                multi_measured_groups=sum(len(g) >= 2 for g in measured),
                different_confident_choices=sum(len({tile_best(r) for r in g}) > 1 for g in measured),
                undermeasured_visits_near_alternative=sum(r['visits'] for g in joined
                    if any(outcome(r) == 'alternative' for r in g) for r in g if r['evidence'] < MIN_EVIDENCE))


def dispositions(rows):
    return Counter(outcome(row) for row in rows)


def distribution(rows, fields):
    groups = defaultdict(Counter)
    for r in rows:
        item = groups[key_name([r['key'][i] for i in fields])]
        item['classes'] += 1
        item['visits'] += r['visits']
        item['has_evidence'] += r['evidence'] >= MIN_EVIDENCE
        item['reusable'] += outcome(r) == 'alternative'
    return sorted((dict(group=k, **v) for k, v in groups.items()), key=lambda r: -r['visits'])


def read_log(path):
    meta = json.loads(path.with_suffix('.json').read_text())
    start = timestamp(meta['started_at'])
    with path.open(errors='replace') as stream:
        windows, events, frames, research = timeline(stream, start)
    if not windows or not frames:
        raise ValueError(f'expected frame anchors and tile counters in {path.name}')
    env = meta['effective_config']['env']
    return dict(name=path.name, backend=env.get('HAYT_METALFX_FG'), capacity=env.get('HAYT_METAL_TILE_CAPACITY'),
                telemetry=env.get('HAYT_METAL_TILE_TELEMETRY'), report_count=len(windows), first=windows[0],
                last=windows[-1], events=len(events), last_frame=frames[-1][1],
                first_research=research[0] if research else None, last_research=research[-1] if research else None)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('before', type=Path)
    parser.add_argument('after', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('logs', type=Path, nargs='*')
    args = parser.parse_args()
    old, new = (json.loads(p.read_text()) for p in (args.before, args.after))
    if old['schema'] != 2 or new['schema'] != 2 or old['compatibility'] != new['compatibility']:
        parser.error('comparison requires compatible schema 2 snapshots')
    before, after = ({key_name(r['key']): r for r in c['classes']} for c in (old, new))
    old_options, new_options = ({k for k, r in c.items() if outcome(r) == 'alternative'} for c in (before, after))
    bins = coverage(new['classes'], before)
    lost = losses(before, after)
    variants = [dict(field=name, values=len({key_name([r['key'][idx]]) for r in new['classes']}),
                     **grouped_estimates(new['classes'], {idx})) for idx, name in enumerate(new['key_columns'])]
    variants.append(dict(field='aligned_tile_grid_32', **grouped_estimates(new['classes'], set(), True)))
    for offset in (0, 1):
        variants.append(dict(field=f'work_bucket_adjacent_pairs_{offset}',
                             **grouped_estimates(new['classes'], set(), work_pair_offset=offset)))
    variants.append(dict(field='drop_all_work_buckets', **grouped_estimates(new['classes'], set(range(5, 9)))))
    variants.append(dict(field='drop_draws_and_instances', **grouped_estimates(new['classes'], {5, 6})))
    stuck = [dict(key=key_name(r['key']), width=r['key'][1], height=r['key'][2], visits=r['visits'],
                  lifetime_valid=raw_valid(r), rounds=r['rounds'], evidence=r['evidence'], cheap=r['cheap_rounds'],
                  discarded=r['discarded_rounds'], settled=r['settled'])
             for r in new['classes'] if r['visits'] >= 100 and r['evidence'] < MIN_EVIDENCE]
    comparison = dict(previous_classes=len(before), current_classes=len(after),
                      absent_keys=len(before.keys()-after.keys()), new_keys=len(after.keys()-before.keys()),
                      previous_outcomes=dispositions(before.values()), current_outcomes=dispositions(after.values()),
                      reused=len(old_options & new_options), gained_reusable=len(new_options-old_options),
                      lost_reusable=len(old_options-new_options),
                      reusable_changed_arm=sum(tile_best(before[k]) != tile_best(after[k]) for k in old_options & new_options),
                      visited_alternatives=sum(r['visits'] > 0 and outcome(r) == 'alternative' for r in after.values()),
                      saved_valid_gain_floor=sum(max(0, raw_valid(r) - (raw_valid(before[k]) if k in before else 0))
                                                 for k, r in after.items()),
                      saved_accepted_gain_floor=sum(max(0, r['rounds'] - before.get(k, {}).get('rounds', 0))
                                                    for k, r in after.items()))
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / 'summary.json').write_text(json.dumps(comparison, indent=2) + '\n')
    write_csv(args.output / 'visit-coverage.csv', bins)
    write_csv(args.output / 'lost-reusable.csv', lost)
    write_csv(args.output / 'key-granularity.csv', variants)
    write_csv(args.output / 'frequent-undermeasured.csv', sorted(stuck, key=lambda r: -r['visits']))
    write_csv(args.output / 'prior-dimensions.csv', distribution(old['classes'], (1, 2)))
    write_csv(args.output / 'current-dimensions.csv', distribution(new['classes'], (1, 2)))
    if args.logs:
        data = [read_log(p) for p in args.logs]
        # The optional wide telemetry contains keyed rows. The exported log
        # summary only needs the aggregate counters for backend comparisons.
        for entry in data:
            for name in ('first_research', 'last_research'):
                if entry[name]:
                    entry[name] = {k: v for k, v in entry[name].items() if k not in ('rows', 'columns', 'evictions_by_set')}
        (args.output / 'log-accounting.json').write_text(json.dumps(data, indent=2) + '\n')


if __name__ == '__main__':
    main()
