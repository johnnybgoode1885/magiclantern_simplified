#!/usr/bin/env python3
"""Display, save and compare 5D4 Log settings traces from RAW4K.LOG.

Use a zero-based --take index among logged takes (default -1, last).
The camera records cached ML property codes. Values may be unknown or stale.
"""
import argparse
import json
from pathlib import Path
import re

FIELDS = 'mode resolution fps_x1000 crop af is metering raw_tv raw_av raw_iso raw_iso_auto wb kelvin'.split()


def traces(lines):
    lines = iter(lines)
    for line in lines:
        if not line.strip().startswith('settings_v1'):
            continue
        header = re.fullmatch(r'settings_v1 count=(\d+) dropped=(\d+)', line.strip())
        if not header or not 1 <= int(header[1]) <= 16:
            raise ValueError('Invalid settings header')
        events = []
        for _ in range(int(header[1])):
            row = next(lines, '').split()
            if len(row) != len(FIELDS) + 2 or row[0] != 'cfg':
                raise ValueError('Truncated settings trace')
            ms, *values = map(int, row[1:])
            if (not events and ms != 0) or (events and ms < events[-1]['ms']):
                raise ValueError('Invalid settings timestamp')
            events.append(dict(ms=ms, **dict(zip(FIELDS, values))))
        yield dict(dropped=int(header[2]), events=events)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['show', 'save', 'check'])
    parser.add_argument('log', type=Path)
    parser.add_argument('baseline', type=Path, nargs='?')
    parser.add_argument('--take', type=int, default=-1)
    args = parser.parse_args()
    try:
        with args.log.open(encoding='ascii', errors='replace') as log:
            trace = list(traces(log))[args.take]
        if args.action == 'show':
            print(json.dumps(trace, indent=2))
            return 0
        if not args.baseline:
            parser.error('save and check require a baseline path')
        if args.action == 'save':
            if trace['dropped'] or len(trace['events']) != 1:
                parser.error('Choose a stable take with no dropped changes')
            with args.baseline.open('x') as out:
                json.dump({k: trace['events'][0][k] for k in FIELDS}, out, indent=2)
            return 0
        reference = json.loads(args.baseline.read_text())
        if not isinstance(reference, dict) or set(reference) != set(FIELDS) or any(
                type(v) is not int for v in reference.values()):
            parser.error('Invalid reference settings')
        failed = bool(trace['dropped'])
        if failed:
            print('Dropped changes', trace['dropped'])
        for event in trace['events']:
            for field in FIELDS:
                if event[field] != reference[field]:
                    print(event['ms'], 'ms', field, reference[field], '->', event[field])
                    failed = True
        if not failed:
            print('All sampled settings match')
        return int(failed)
    except (IndexError, OSError, ValueError) as exc:
        parser.error(f'Unable to read or save settings ({exc})')


if __name__ == '__main__':
    raise SystemExit(main())
