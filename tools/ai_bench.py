"""Local llama-bench comparison. No model downloads, network or driver changes."""
import argparse
import csv
import datetime
import json
import math
from pathlib import Path
import re
import shutil
import subprocess
import sys


def cases(primary, secondary, ratios):
    yield 'solo', 'none', primary, ''
    for mode in ('layer', 'tensor'):
        yield mode + '-auto', mode, primary + '/' + secondary, ''
        for ratio in ratios:
            yield mode + '-' + ratio.replace('/', '-'), mode, primary + '/' + secondary, ratio


def parse(text, mode, devices, depth, ratio):
    result = {}
    for line in text.splitlines():
        if not line.strip():
            continue
        r = json.loads(line)
        if r['split_mode'] != mode or r['devices'] != devices or int(r['n_depth']) != depth:
            raise ValueError('Backend did not report the requested configuration')
        if ratio and [float(i) for i in r['tensor_split'].split('/')] != [float(i) for i in ratio.split('/')]:
            raise ValueError('Reported split weights differ')
        kind = {(512, 0): 'pp512', (0, 128): 'tg128'}[(int(r['n_prompt']), int(r['n_gen']))]
        rate = float(r['avg_ts'])
        if not math.isfinite(rate) or rate <= 0 or kind in result:
            raise ValueError('Invalid or duplicate measurement')
        result[kind] = rate
    if len(result) != 2:
        raise ValueError('Expected separate prompt and generation results')
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--bench', default='llama-bench', help='CUDA llama-bench executable')
    ap.add_argument('--model', required=True, type=Path, help='Local GGUF file')
    ap.add_argument('--primary', default='CUDA0')
    ap.add_argument('--secondary', default='CUDA1')
    ap.add_argument('--ratio', action='append', help='primary/secondary, repeatable. Default 2/1')
    ap.add_argument('--depth', type=int, default=0, help='prefilled token count')
    ap.add_argument('--reps', type=int, default=5)
    ap.add_argument('--plan', action='store_true', help='only print argument lists')
    args = ap.parse_args()
    ratios = list(dict.fromkeys(args.ratio or ['2/1']))
    if any(not re.fullmatch(r'[1-9][0-9]{0,2}/[1-9][0-9]{0,2}', s) for s in ratios):
        ap.error('Use positive integer weights like 2/1')
    if not (0 <= args.depth <= 1000000 and 1 <= args.reps <= 100):
        ap.error('Invalid depth or repetitions')
    pair = (args.primary, args.secondary)
    if pair[0] == pair[1] or any(not re.fullmatch(r'CUDA[0-9]+', x) for x in pair):
        ap.error('Choose two distinct names from llama-bench --list-devices')
    exe = args.bench if args.plan else shutil.which(args.bench)
    if not args.plan:
        if not exe or not args.model.is_file():
            ap.error('Specify a local llama-bench executable and a GGUF file')
        exe = str(Path(exe).resolve())
        folder = Path('results') / datetime.datetime.now().strftime('ai-%Y%m%d-%H%M%S-%f')
        folder.mkdir(parents=True)
        print('Local logs and results in', folder)
        def probe(option):
            p = subprocess.run([exe, option], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, errors='replace', timeout=60, check=True)
            (folder / (option[2:]+'.txt')).write_text(p.stdout, encoding='utf8')
            return p.stdout
        help_text = probe('--help')
        listed = probe('--list-devices')
        if any(not re.search(r'\b'+name+r'\b', listed) for name in pair):
            ap.error('Both requested CUDA devices must be visible to llama-bench')
    rows = []
    baseline = {}
    for name, mode, devices, ratio in cases(*pair, ratios):
        cmd = [exe, '-m', str(args.model), '-dev', devices, '-sm', mode,
               '-ngl', '999', '-fa', 'on', '-ctk', 'f16', '-ctv', 'f16',
               '-p', '512', '-n', '128', '-d', str(args.depth), '-r', str(args.reps), '-o', 'jsonl']
        if ratio:
            cmd += ['-ts', ratio]
        if args.plan:
            print(json.dumps(cmd))
            continue
        row = {'case': name, 'depth': args.depth, 'status': 'pending'}
        rows.append(row)
        if mode == 'tensor' and not any('tensor' in line and '--split-mode' in line for line in help_text.splitlines()):
            row['status'] = 'skipped, tensor absent from help'
            continue
        (folder / (name+'.args.json')).write_text(json.dumps(cmd), encoding='utf8')
        try:
            with (folder / (name+'.log')).open('wb') as err:
                p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=err, timeout=3600)
            (folder / (name+'.jsonl')).write_bytes(p.stdout)
            p.check_returncode()
            rates = parse(p.stdout.decode('utf8'), mode, devices, args.depth, ratio)
            row.update(rates)
            if mode == 'none':
                baseline = rates
            if baseline:
                row.update({k+'_vs_solo':round(v/baseline[k],4) for k,v in rates.items()})
            row['status'] = 'measured, inspect placement'
        except (subprocess.SubprocessError, ValueError, TypeError, KeyError, OSError) as exc:
            row['status'] = 'failed, '+str(exc)
        print(name, row['status'], row.get('tg128',''), flush=True)
    if not args.plan:
        with (folder/'summary.csv').open('w', newline='', encoding='utf8') as out:
            writer = csv.DictWriter(out, fieldnames=['case','depth','status','pp512','tg128',
                                                     'pp512_vs_solo','tg128_vs_solo'])
            writer.writeheader()
            writer.writerows(rows)
        if any(r['status'].startswith('failed') for r in rows):
            return 2
    return 0


if __name__ == '__main__':
    sys.exit(main())
