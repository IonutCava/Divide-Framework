# Copyright (c) 2026 DIVIDE-Studio
"""Read only the successful attempt of each queued raster GI measurement."""
import argparse
import csv
import json
from pathlib import Path
import re
import statistics


def percentile(values, fraction):
    return sorted(values)[round((len(values)-1)*fraction)]


def read(run):
    attempt = Path(json.loads((run/'state.json').read_text(encoding='utf-8-sig'))['attempt'])
    result = (attempt/'result.txt').read_text(encoding='utf-8-sig')
    assert 'status=success' in result and 'frame_capture_truncated=1' not in result, attempt
    log = (attempt/'logs-after'/'console.log').read_text(errors='replace')
    data = {}
    for label, value in re.findall(r'\[GI\] gpu=\S*/GI (\w+) ms=([\d.]+)',log):
        data.setdefault(label,[]).append(float(value))
    submission = [float(x) for x in re.findall(r'\[GI\] step=\d+ submitUS=([\d.]+)',log)]
    frames = [(float(mean),float(peak)) for end,mean,peak in
              re.findall(r'\[GI\] frameEnd=(\d+) gpuMeanMS=([\d.]+) peakMS=([\d.]+)',log)
              if int(end)>128]
    assert frames, attempt
    means,peaks = zip(*frames)
    row = dict(run=run.parent.name,view=run.name,blocks=len(frames),
               frame_med=round(statistics.median(means),4),frame_p95=percentile(means,.95),
               frame_max=max(peaks))
    if not data:
        if run.parent.name.startswith('scope'):
            raise ValueError(f'Missing GPU scopes at {run}')
        return row
    # The logger prefixes every resolved GPU timestamp with the engine step
    # that collected it. Require a continuous stream at the measured latency.
    pattern = r'\[ (\d+) \] \[ \d+ \] \[ INFO \] \[GI\] '
    cpu_steps = [int(n) for n in re.findall(pattern+r'step=',log)]
    delay = 6 if run.name.endswith('-OpenGL') else 3
    if cpu_steps != list(range(cpu_steps[0],cpu_steps[0]+len(submission))):
        raise ValueError(f'Noncontiguous submissions at {run}')
    for key in ('Capture','Shadow','Relight'):
        steps = [int(n) for n in re.findall(pattern+r'gpu=\S*/GI '+key,log)]
        if steps != cpu_steps[delay:]:
            raise ValueError(f'Check timestamp loss or latency for {key} at {run}')
    capture,shadow,relight = (data[k] for k in ('Capture','Shadow','Relight'))
    assert len(capture)==len(shadow)==len(relight)>80, (run,data.keys())
    assert abs(len(capture)-len(submission))<12, (run,len(capture),len(submission))
    resident,upload = re.search(r'resident=(\d+) composeUploadMS=([\d.]+)',log).groups()
    row.update(resident=int(resident),upload_ms=float(upload),samples=len(capture),
               first_ms=capture[0],max_ms=max(capture[1:]),
               submit_us=statistics.median(submission[64:]),submit_p95=percentile(submission[64:],.95))
    trace = list(zip(capture,shadow,relight))
    with (run/'raster.csv').open('w',newline='') as out:
        writer = csv.writer(out)
        writer.writerow(('sample','capture_ms','shadow_ms','relight_ms','total_ms'))
        for i,t in enumerate(trace):
            writer.writerow((i+1,*t,round(sum(t),6)))
    for key,values in data.items():
        row[key] = statistics.median(values[64:])
    cost = [sum(t) for t in trace[64:]]
    row.update(total_med=statistics.median(cost),total_p95=percentile(cost,.95),total_max=max(cost))
    if run.name.startswith(('flight-', 'travel-')):
        fast_end = 150 if run.name.startswith('travel-') else 180
        for name,lo,hi in [('slow',64,120),('fast',120,fast_end),('held',200,290)]:
            row[name+'_max'] = max(capture[lo:hi])
            row[name+'_median'] = statistics.median(capture[lo:hi])
        # 180 * 16667 us lands 60 us into the track's 1 ms transition.
        row['cut_181'], row['cut_182'] = capture[180:182]
        row['cut_max'] = max(capture[180:182])
        row['cut_sample'] = max(range(180,182),key=capture.__getitem__)+1
    return {k:round(v,5) if isinstance(v,float) else v for k,v in row.items()}


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('root',type=Path)
    args = parser.parse_args()
    rows = [read(p.parent) for p in sorted(args.root.glob('*/*/state.json'))
            if p.parent.parent.name.startswith(('scope','perf')) and
            (p.parent/'timeline.log').is_file() and
            any('diagnostic completed' in line for line in
                (p.parent/'timeline.log').read_text(errors='replace').splitlines()[-1:])]
    with (args.root/'metrics.csv').open('w',newline='') as out:
        writer = csv.DictWriter(out,fieldnames=list(dict.fromkeys(k for row in rows for k in row)))
        writer.writeheader()
        writer.writerows(rows)
