"""Deneyleri sırayla çalıştır; ham logdan bağımsız FIFO ve sayaç denetimi yap."""
from collections import deque
import argparse
import csv
from datetime import datetime
import os
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'outputs'
EXE = ROOT / ('simulator.exe' if os.name == 'nt' else 'simulator')
IO = re.compile(r'\b(PUT|GET) ([PC]\d+) ([A-Z]) value=(\d+) size=(\d+)')
MUTEX = re.compile(r'\b(LOCK|UNLOCK) ([PC]\d+) ([A-Z])$')


def verify(log, seconds, workers, quiet=False, early=False):
    caps, fifo, mutex, counters = {}, {}, {}, {}
    summary = None
    deadlocks = 0
    recovery = 0
    logical = 0
    head, tail, critical = [], deque(maxlen=200), []
    total = {'PUT': 0, 'GET': 0}
    with log.open(encoding='utf-8') as source:
        for n, raw in enumerate(source, 1):
            line = raw.rstrip()
            if n <= 200:
                head.append((n, line))
            tail.append((n, line))
            if m := MUTEX.search(line):
                action, tid, name = m.groups()
                if action == 'LOCK':
                    assert name not in mutex, line
                    mutex[name] = tid
                else:
                    assert mutex.pop(name) == tid, line
            elif m := IO.search(line):
                action, tid, name, value, size = m.groups()
                assert mutex[name] == tid, line
                q = fifo.setdefault(name, deque())
                tally = counters.setdefault(name, {'PUT': 0, 'GET': 0, 'max': 0})
                if action == 'PUT': q.append(value)
                else: assert q.popleft() == value, line
                assert len(q) == int(size), line
                tally[action] += 1
                tally['max'] = max(tally['max'], len(q))
                total[action] += 1
            elif '] DEADLOCK ' in line:
                deadlocks += 1
                if deadlocks <= 4:
                    critical.append((n, line))
            elif re.search(r'\] (WAITFOR|STUCK|BLOCKED|CONTENTION)\b', line):
                if deadlocks + logical <= 4:
                    critical.append((n, line))
            elif '] RECOVERY ' in line:
                recovery += 1
                if recovery <= 4:
                    critical.append((n, line))
            elif '] LOGICAL_DEADLOCK ' in line:
                logical += 1
                if logical <= 4:
                    critical.append((n, line))
            elif line.startswith('BUFFER '):
                _, name, *data = line.split()
                assert name not in caps, line
                caps[name] = {k: int(v) for k, v in (field.split('=') for field in data)}
            elif line.startswith('SUMMARY '):
                assert summary is None, line
                summary = dict(field.split('=') for field in line.split()[1:])
            elif line.startswith('THREAD '):
                workers -= 1
    assert not mutex and workers == 0
    assert summary and summary['invariants'] == 'OK'
    elapsed = float(summary['duration_s'])
    assert (0 < elapsed < seconds if early else seconds <= elapsed < seconds + 1), summary
    assert deadlocks == int(summary['deadlocks']) and logical == int(summary['logical_deadlocks']), summary
    assert (deadlocks + logical > 0 and recovery == 0 if early else 0 <= deadlocks - recovery <= 1), summary
    if quiet:
        assert not any(total.values())
    else:
        assert total['GET'] == int(summary['gets']) and total['PUT'] == int(summary['puts'])
        assert fifo.keys() <= caps.keys()
        for name, state in caps.items():
            tally = counters.get(name, {'GET': 0, 'PUT': 0, 'max': 0})
            assert tally['GET'] == state['gets'] and tally['PUT'] == state['puts']
            assert tally['max'] <= state['capacity'] and len(fifo.get(name, ())) == state['size']
    excerpt, last = [], 0
    for n, line in sorted(dict(head + critical + list(tail)).items()):
        if n > last + 1:
            excerpt.append(f'... {n - last - 1} ara satır çıkarıldı ...')
        excerpt.append(line)
        last = n
    return summary, '\n'.join(excerpt) + '\n'


def run(stem, log, seconds, workers, mode='logging'):
    flags = [] if mode == 'logging' else ['--quiet' if mode == 'quiet' else '--no-recovery']
    with log.open('wb') as stdout:
        stamp = datetime.now().astimezone().isoformat(timespec='seconds')
        proc = subprocess.run([str(EXE), *flags, f'configs/{stem}.cfg'], cwd=ROOT, stdout=stdout,
                              stderr=subprocess.PIPE, timeout=seconds + 15)
    early = mode == 'no_recovery'
    if proc.returncode != (6 if early else 0) or proc.stderr:
        raise RuntimeError((stem, mode, proc.returncode, proc.stderr.decode('utf-8', errors='replace')))
    summary, clip = verify(log, seconds, workers, mode == 'quiet', early)
    return {'start_local': stamp, 'exit_code': proc.returncode, **summary}, clip


def write_csv(path, rows):
    with path.open('w', newline='', encoding='utf-8') as file:
        writer = csv.DictWriter(file, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runs', type=int, choices=range(3, 6), default=3)
    args = parser.parse_args()
    OUT.mkdir(exist_ok=True)
    rows = []
    scratch = Path(os.environ.get('HERMES_PROJECT_SCRATCH', OUT))
    with TemporaryDirectory(prefix='deney-', dir=scratch) as tmp:
        log = Path(tmp) / 'current.log'
        _, clip = run('ornek', log, 20, 6)
        (OUT / 'ornek.txt').write_text(clip, encoding='utf-8')
        for case, workers in enumerate((4, 20, 9, 14, 12), 1):
            stem = f'deney_{case}'
            modes = ['logging'] + (['quiet'] if case == 2 else []) + (['no_recovery'] if case == 3 else [])
            # Süreçler çakışmaz; karşılaştırma çiftlerinin sırası dönüşümlüdür.
            for attempt in range(1, args.runs + 1):
                for mode in modes if attempt % 2 else reversed(modes):
                    row, clip = run(stem, log, 60, workers, mode)
                    if attempt == 1:
                        suffix = '' if mode == 'logging' else '_' + mode
                        (OUT / f'{stem}{suffix}.txt').write_text(clip, encoding='utf-8')
                    rows.append({'experiment': case, 'run': attempt, 'mode': mode, **row})
                    write_csv(OUT / 'ozet-devam.csv', rows)
                    print(case, attempt, mode, row['duration_s'], row['throughput'], row['deadlocks'],
                          row['logical_deadlocks'], row['invariants'], flush=True)
    os.replace(OUT / 'ozet-devam.csv', OUT / 'ozet.csv')
    print('Koşular tamamlandı; kısa kayıtlar ve CSV özeti hazır.', flush=True)


if __name__ == '__main__':
    main()
