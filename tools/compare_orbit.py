"""Run the five Orbit policies in rotating order and collect per-run evidence."""
import argparse
import csv
import datetime
import math
from pathlib import Path
import statistics
import subprocess
import sys


def percentile(data,q):
    values=sorted(data)
    i=(len(values)-1)*q
    return values[int(i)]+(values[math.ceil(i)]-values[int(i)])*(i-int(i))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--exe',type=Path,default=Path('OpenSLI.exe' if sys.platform=='win32' else 'OpenSLI'))
    parser.add_argument('--primary',type=int,required=True)
    parser.add_argument('--secondary',type=int,required=True)
    parser.add_argument('--height',type=int,choices=[720,1080,1440,2160],default=720)
    parser.add_argument('--samples',type=int,default=4)
    parser.add_argument('--frames',type=int,default=120)
    parser.add_argument('--rounds',type=int,default=3)
    parser.add_argument('--quick',action='store_true',help='run one diagnostic audit for each policy')
    a=parser.parse_args()
    exe=a.exe.resolve()
    if a.primary==a.secondary or a.rounds<1 or not exe.is_file():
        parser.error('Choose two different device IDs and an existing OpenSLI executable')
    dest=exe.parent/'results'
    dest.mkdir(exist_ok=True)
    output=dest/datetime.datetime.now().strftime('comparison-%Y%m%d-%H%M%S-%f.csv')
    modes=['strips','gvulkan','link-columns','fixed-pixels','adaptive']
    with output.open('x',newline='',encoding='utf8') as out:
        log=csv.writer(out)
        log.writerow(['round','policy','solo_ms','split_ms','solo_p95_ms','split_p95_ms',
                      'median_guest_pct','verdict','report'])
        for j in range(1 if a.quick else a.rounds):
            for policy in modes:
                cmd=[str(exe),'--primary',str(a.primary),'--secondary',str(a.secondary),'--'+policy,
                     '--height',str(a.height),'--samples',str(a.samples),'--frames',str(a.frames)]
                if a.quick:
                    cmd+=['--quick','--audit']
                print('Running',j+1,policy,flush=True)
                result=subprocess.run(cmd,cwd=exe.parent,stdout=subprocess.PIPE,text=True,errors='replace')
                if result.returncode:
                    print(result.stdout)
                    raise SystemExit('Test failed. Stopped before aggregating an invalid run.')
                path=next(x.strip()[8:] for x in result.stdout.splitlines() if x.strip().startswith('Report: '))
                folder=(exe.parent/path).parent
                verdict=(folder/'summary.txt').read_text(encoding='utf8',errors='replace').splitlines()[1]
                with (folder/'frames.csv').open() as src:
                    rows=list(csv.DictReader(src))
                if len(rows)!=(12 if a.quick else a.frames) or any(r['policy']!=policy for r in rows):
                    raise SystemExit('Mismatched run. Use the bundled executable and shader.')
                solo,split,share=([float(r[k]) for r in rows] for k in ('solo_ms','split_ms','secondary_percent'))
                log.writerow([j+1,policy,statistics.median(solo),statistics.median(split),
                              percentile(solo,.95),percentile(split,.95),statistics.median(share),
                              verdict,str(Path(path).relative_to('results'))])
                out.flush()
            modes=modes[2:]+modes[:2]
    print('Per-run summary saved in',output)


if __name__=='__main__':
    main()
