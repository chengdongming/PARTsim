"""Check both decision shortcuts and measure CPU time on the same workload grid."""
import csv
import gzip
import json
import random
import re
import sys
import tempfile
import zipfile
from concurrent.futures import ProcessPoolExecutor
from functools import partial
from pathlib import Path

from campaign import H, ROOT, design, grid, name, run


def test(q, variant, archive=None):
 w,c,seed,u=design(q)
 with tempfile.TemporaryDirectory() as temp:
  p=Path(temp)
  if archive:
   with zipfile.ZipFile(archive) as f:base=json.loads(gzip.decompress(f.read('random3/'+name(q)+'/rtsim/trace.json.gz')))
  else:base=json.loads((run(p/'rtsim',w,c,Path('build/rtsim/rtsim'))/'trace.json').read_bytes())
  path=run(p/'fast',w,c,Path('build/rtsim')/variant)
  candidate=json.loads((path/'trace.json').read_bytes())
  idle,trial,hit,scan=map(int,re.search('ABSTATS (.*)',(path/'log').read_text()).group(1).split())
  assert idle+hit+scan==H
  for k in ['taskset_semantic_hash','same_slot_energy_summary','simulation_completed','observed_simulation_end_ms']:assert candidate[k]==base[k],(q,k)
  assert candidate['simulation_completed']
  def extract(d):
   sel={};end={};n=0
   for e in d['events']:
    k=e['event_type'];t=int(e['time'])
    if k=='scheduler_decision':
     n+=e['energy_comparison_count']
     assert t not in sel
     sel[t]=(e['ready_jobs'],e['selected_jobs'],e['available_energy_mJ_exact'],e['decision_reason'])
    if k in ('end_instance','dline_miss'):
     j=e['task_name'],int(e['arrival_time']);assert j not in end
     end[j]=(k,t)
   return sel,end,n
  a,b,n=extract(base);x,y,m=extract(candidate)
  assert a==x and b==y and len(b)==len(w.jobs) and len(a)==H-idle,(q,n,m)
  assert n==sum(len(z[1])+int(len(z[1])<min(q[0],len(z[0]))) for z in a.values())
  return dict(case=name(q),cores=q[0],tasks=q[1],load=q[2],seed=seed,supply=q[-1],ticks=H,idle=idle,active=len(a),trials=trial,hits=hit,fallback_checks=trial-hit,scans=scan,original=n,optimized=m,saved=n-m,jobs=len(b),miss=sum(t[0]=='dline_miss' for t in b.values()),equal=1)

def bench(q):
 w,c,*_=design(q)
 with tempfile.TemporaryDirectory() as tmp:
  d=run(Path(tmp)/'cpu',w,c,Path('build/rtsim/cpubench'))
  times=list(map(int,re.search('CPUNS (.*)',(d/'log').read_text()).group(1).split()))
  return [name(q)]+times


if __name__ == "__main__":
    archive = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    qs = list(grid())
    for variant, filename in (("fast", "cases.csv"), ("limit", "limit.csv")):
        check = partial(test, variant=variant, archive=archive)
        with ProcessPoolExecutor(7) as pool, (ROOT / "result" / filename).open(
            "w", encoding="utf-8-sig", newline=""
        ) as f:
            for i, row in enumerate(pool.map(check, qs)):
                if i == 0:
                    writer = csv.DictWriter(f, fieldnames=row.keys())
                    writer.writeheader()
                writer.writerow(row)
                if i % 100 == 0:
                    print(variant, i, flush=True)

    random.Random(132).shuffle(qs)
    with ProcessPoolExecutor(5) as pool, (ROOT / "result/host.csv").open("w", newline="") as f:
        out = csv.writer(f)
        out.writerow(["case", "original_ns64", "fast_ns64", "limit_ns64"])
        for i, row in enumerate(pool.map(bench, qs)):
            out.writerow(row)
            if i % 100 == 0:
                print("CPU", i, flush=True)
