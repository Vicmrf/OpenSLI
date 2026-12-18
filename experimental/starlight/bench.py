"""Read one completed Starlight 0.46.8 benchmark. Aggregate diagnostics only."""
import argparse
import csv
import io
import json
import math
from pathlib import Path
import sys

HEADER = ("step,setting,picture,fps,frame ms,worst frame ms,RT ms,bounce ms,"
          "reflections ms,lamps ms,sun ms,glass ms,scene ms,video memory MB,"
          "place,position").split(",")
# The CSV's picture field identifies the step even with screenshots disabled.
STEPS = ("Ray tracing on", "Ray tracing off", "Reflections off", "Bounce lighting off",
         "RT lamps off", "Sun shadows off", "Glass reflections off", "Water reflections off",
         "Glass refraction off", "Ray Reconstruction off", "Reflection amount Less",
         "Reflection amount level 2", "Reflection amount level 3", "Reflection amount level 4",
         "Reflection amount Maximum", "Quality Low", "Quality Medium", "Quality High",
         "Quality Insane", "Ray tracing on (end)")
LIMIT = 262144


def analyze(data):
    if len(data) > LIMIT or b'\0' in data:
        raise ValueError('invalid input size or encoding')
    rows = list(csv.reader(io.StringIO(data.decode('utf-8-sig'), newline=''), strict=True))
    if not rows or rows[0] != HEADER or len(rows) != len(STEPS) + 1:
        raise ValueError('need the complete 20-step 0.46.8 results.csv')
    metrics = []
    for i, row in enumerate(rows[1:]):
        if len(row) != len(HEADER) or row[0] != str(i+1) or row[2] != STEPS[i]:
            raise ValueError('wrong schema or sequence at step %d' % (i+1))
        nums = [float(s) for s in row[3:14]]
        if (any(not math.isfinite(n) or n < 0 or n > 1e9 for n in nums)
                or min(nums[:2]) < 0.01 or not nums[-1].is_integer()):
            raise ValueError('invalid numeric value at step %d' % (i+1))
        fps, ms = nums[:2]
        # Both fields are independently rounded to hundredths by the writer.
        if abs(fps * ms - 1000) > .0051 * (fps + ms) + .0001:
            raise ValueError('inconsistent fps and frame ms at step %d' % (i+1))
        metrics.append(dict(zip(HEADER[3:14], nums)))
    start, end = (m["frame ms"] for m in (metrics[0], metrics[-1]))
    return {
        "schema": "starlight-0.46.8-summary-v1",
        "evidence": "unverified aggregate input, no per-frame timing",
        "eligible_for_admission": False,
        "baseline_drift_ms": round(end-start, 4),
        "baseline_drift_percent": round(100*(end-start)/start, 3),
        "comparison": "positive delta means faster with that setting, relative to each baseline",
        "steps": [{"step": i+1, "setting": STEPS[i], "metrics": m,
                   "delta_vs_start_ms": round(start-m["frame ms"], 4),
                   "delta_vs_end_ms": round(end-m["frame ms"], 4)}
                  for i, m in enumerate(metrics)]
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("results", type=Path)
    args = p.parse_args()
    try:
        if not args.results.is_file():
            raise ValueError("expected a regular file")
        with args.results.open('rb') as f:
            result = analyze(f.read(LIMIT+1))
        print(json.dumps(result, indent=2, allow_nan=False))
    except (OSError, ValueError, csv.Error, OverflowError):
        print("Rejected input. Check format, encoding, step order, completeness and numeric values.",
              file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
