# Copyright (c) 2026 DIVIDE-Studio
"""Measure alternating screen passes on a static world probe run (DVD_GI_SCREEN=8)."""
import csv
import json
import re
import statistics
import sys
from pathlib import Path


def measure(run):
    attempt = Path(json.loads((run/'state.json').read_text(encoding='utf-8-sig'))['attempt'])
    result = (attempt/'result.txt').read_text()
    assert 'status=success' in result and 'frame_capture_truncated=1' not in result, attempt
    log = (attempt/'logs-after'/'console.log').read_text(errors='replace')
    assert 'mode=8 bytes=14745616' in log and 'tier=3' in log
    if run.name.endswith('-OpenGL') and '4.6.0 Core Profile Context' not in log:
        raise ValueError(f'Expected OpenGL 4.6 core at {attempt}')
    delay = 6 if run.name.endswith('-OpenGL') else 3
    prefix = r'\[ (\d+) \] \[ \d+ \] \[ INFO \] \[GI\] '
    cpu = {int(frame):int(step) for frame,step in re.findall(prefix+r'step=(\d+)',log)}
    assert list(cpu.values()) == list(range(len(cpu))) and len(cpu) >= 1440
    gpu = {}
    for frame,label,value in re.findall(prefix+r'gpu=\S*?/(?:GI )?(\w+) ms=([\d.]+)',log):
        submitted = int(frame)-delay
        if submitted in cpu:
            scopes = gpu.setdefault(cpu[submitted],{})
            scopes.setdefault(label,[]).append(float(value))
    modes = ['off','bounce','contact','fused','split']
    labels = [[],['ScreenBounce'],['ScreenContact'],['ScreenBoth'],['ScreenBounce','ScreenContact']]
    samples = {mode:[] for mode in modes}
    for step in range(len(cpu)//720*720-delay):
        group = (step//144)%5
        scopes = gpu[step]
        expected = ['Capture','Shadow','Relight'] + labels[group]
        assert sorted(k for k in scopes if k != 'MainPass') == sorted(expected), (step,scopes)
        assert all(len(scopes[k])==1 for k in expected)
        # The initial sweep warms every variant. Drop boundary transients.
        if step >= 720 and 32 <= step%144 < 136:
            assert scopes.get('MainPass'), step
            samples[modes[group]].append((
                sum(scopes[k][0] for k in expected[:3]),
                sum(scopes[k][0] for k in labels[group]),
                sum(scopes['MainPass']),
                sum(scopes.get('ScreenBounce',[])),
                sum(scopes.get('ScreenContact',[]))))
    for mode,rows in samples.items():
        row = dict(scene=run.name,mode=mode,n=len(rows))
        for key,series in zip(('world','dispatch','main','bounce','contact'),zip(*rows)):
            row[key] = round(statistics.median(series),5)
        row['dispatch95'] = round(sorted(r[1] for r in rows)[round(.95*(len(rows)-1))],5)
        row['combined'] = statistics.median(r[1]+r[2] for r in rows)
        if mode == 'off':
            base = row['combined']
        row['delta'] = round(row.pop('combined')-base,5)
        yield row


if __name__ == '__main__':
    root = Path(sys.argv[1])
    results = [row for run in sorted(root.glob('*-*/state.json')) for row in measure(run.parent)]
    writer = csv.DictWriter(sys.stdout,fieldnames=results[0].keys(),lineterminator='\n')
    writer.writeheader()
    writer.writerows(results)
