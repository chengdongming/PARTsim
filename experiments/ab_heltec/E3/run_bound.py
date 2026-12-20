from campaign import *
import csv,zipfile,tempfile
from collections import Counter
archive=Path(sys.argv[1]).resolve() if len(sys.argv)>1 else None
def test(q):
 w,c,seed,u=design(q)
 with tempfile.TemporaryDirectory() as temp:
  p=Path(temp)
  if archive:
   with zipfile.ZipFile(archive) as f:base=json.loads(gzip.decompress(f.read('random3/'+name(q)+'/rtsim/trace.json.gz')))
  else:base=json.loads((run(p/'rtsim',w,c,Path('build/rtsim/rtsim'))/'trace.json').read_bytes())
  path=run(p/'fast',w,c,Path('build/rtsim/limit'))
  fast=json.loads((path/'trace.json').read_bytes())
  idle,trial,hit,scan=map(int,re.search('ABSTATS (.*)',(path/'log').read_text()).group(1).split())
  assert idle+hit+scan==H
  for k in ['taskset_semantic_hash','same_slot_energy_summary','simulation_completed','observed_simulation_end_ms']:assert fast[k]==base[k],(q,k)
  assert fast['simulation_completed']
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
  a,b,n=extract(base);x,y,m=extract(fast)
  assert a==x and b==y and len(b)==len(w.jobs) and len(a)==H-idle,(q,n,m)
  assert n==sum(len(z[1])+int(len(z[1])<min(q[0],len(z[0]))) for z in a.values())
  return dict(case=name(q),cores=q[0],tasks=q[1],load=q[2],seed=seed,supply=q[-1],ticks=H,idle=idle,active=len(a),trials=trial,hits=hit,fallback_checks=trial-hit,scans=scan,original=n,optimized=m,saved=n-m,jobs=len(b),miss=sum(t[0]=='dline_miss' for t in b.values()),equal=1)
if __name__=='__main__':
 qs=list(grid())
 with ProcessPoolExecutor(7) as pool, open(ROOT/'result/limit.csv','w',encoding='utf-8-sig') as f:
  for i,r in enumerate(pool.map(test,qs)):
   if not i:wr=csv.DictWriter(f,fieldnames=r);wr.writeheader()
   wr.writerow(r);f.flush()
   if i%100==0:print(i,flush=True)
