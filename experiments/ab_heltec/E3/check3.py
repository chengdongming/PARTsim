from campaign import *
from collections import Counter
from trace_audit import audit
import csv,time
OUT=ROOT/'results';OUT.mkdir(exist_ok=True)
def save(n,rows):
 with (OUT/(n+'.csv')).open('w',encoding='utf-8-sig',newline='') as f:
  wr=csv.DictWriter(f,fieldnames=list(rows[0]));wr.writeheader();wr.writerows(rows)
def job(x):return x['task_name'],int(x['arrival_time'])
def inspect(path,w,costs,base,expected):
 d=json.loads(gzip.decompress(path.read_bytes()))
 assert d['simulation_completed'] and d['observed_simulation_end_ms']==H and d['energy_timing']=='HARVEST_BEFORE_DEBIT' and d['configured_scheduler']=='gpfp_asap_block'
 sm=d['same_slot_energy_summary']
 assert sm['observed_energy_intervals']==H and sm['clipped_energy_j']==0
 assert abs(sm['offered_energy_j']-sum(w.harvest)/w.scale)<1e-11
 assert abs(sm['battery_final_j']+sm['consumed_energy_j']-sm['offered_energy_j'])<1e-11
 a=audit(d)
 assert not a['open_excluded'] and not a['unknown']
 ev=d['events'];events=Counter(x['event_type'] for x in ev)
 assert events['arrival']==len(expected)==events['end_instance']+events['dline_miss']
 assert {job(x) for x in ev if x['event_type']=='arrival'}==set(expected)
 active={};cpu=[{} for _ in base];seen=set();stops=empty=checks=pre=blocked=mixed=0
 heads={};end={};short=0;rate={t.name:c for t,c in zip(w.tasks,costs)}
 for x in ev:
  k=x['event_type']
  if k not in ('scheduler_decision','end_instance','scheduled','descheduled','kill','dline_miss'):continue
  t=int(x['time'])
  if k=='scheduler_decision':
   cand=[job(z) for z in x['ready_jobs']];run=[job(z) for z in x['selected_jobs']]
   assert cand and t not in seen and run==cand[:len(run)] and run==base[t],(path,t,cand,run,base[t])
   seen.add(t);heads[t]=cand[:w.processors]
   for z in x['ready_jobs']:assert abs(float(z['task_unit_energy_mJ_exact'])*1000-rate[z['task_name']])<1e-9
   avail=float(x['available_energy_mJ_exact'])*1000
   assert abs(avail-budget[t])<1e-6,(path,t,avail,budget[t])
   need=sum(rate[j[0]] for j in run);short+=need>avail+1e-6
   denied=len(run)<len(heads[t]);stops+=denied;empty+=not run
   assert x['energy_comparison_count']==len(run)+denied
   checks+=x['energy_comparison_count'];continue
  j=job(x)
  if k=='scheduled':
   assert j not in active and 0<=x['cpu_id']<w.processors
   active[j]=t,x['cpu_id']
  else:
   if k in ('end_instance','dline_miss'):
    assert j not in end
    end[j]=(k,t)
   if j in active:
    t0,c=active.pop(j)
    for i in range(t0,t):
     assert c not in cpu[i]
     cpu[i][c]=j
 assert not active and end==expected and not short
 last={};mig=0;byjob=Counter()
 for t,dct in enumerate(cpu):
  assert sorted(dct.values())==sorted(base[t])
  for c,j in dct.items():
   if j in last and last[j]!=c:mig+=1;byjob[j]+=1
   last[j]=c
 assert a['migrations']==mig
 for x in ev:
  if x['event_type']=='descheduled':
   t=int(x['time']);j=job(x)
   assert t in heads
   if j in heads[t]:blocked+=1
   else:pre+=1;mixed+=x['reason']=='insufficient_energy'
 assert pre==a['native_preempt']+mixed and blocked==a['native_energy']-mixed
 assert H-len(seen)+empty+sum(bool(r) for r in base)==H
 assert abs(sm['consumed_energy_j']-sum(rate[j[0]] for row in base for j in row)/1e6)<1e-10
 return dict(mig=mig,after_gap=a['after_gap'],migrated_jobs=len(byjob),native_pre=a['native_preempt'],native_energy=a['native_energy'],mixed=mixed,priority=pre,energy=blocked,active=len(seen),idle=H-len(seen),stop=stops,empty=empty,checks=checks,miss=events['dline_miss'],consumed_uJ=round(sm['consumed_energy_j']*1e6,6))
def pair(q):
 global budget
 w,costs,seed,u=design(q);m,n,load,k,pct=q
 root=Path('random3')/name(q)
 a,b,c=(root/z/'trace.json.gz' for z in ['rtsim','aff','rebind'])
 for _ in range(1):
  if b.exists() and c.exists():break
  raise FileNotFoundError(str(root))
 ref=run_method(w,'GLOBAL-AB',details=True)
 ids=[(w.tasks[j.task].name,j.release) for j in w.jobs]
 base=[[ids[i] for i in r['jobs']] for r in ref['trace']]
 budget=[((ref['trace'][t-1]['battery'] if t else 0)+w.harvest[t])*1e6/w.scale for t in range(H)]
 finish={};rem=[w.tasks[j.task].C for j in w.jobs]
 for t,row in enumerate(ref['trace']):
  for i in row['jobs']:
   rem[i]-=1
   if not rem[i]:finish[ids[i]]=('end_instance',t+1)
 for j,x in enumerate(w.jobs):finish.setdefault(ids[j],('dline_miss',x.deadline))
 x=inspect(a,w,costs,base,finish);y=inspect(b,w,costs,base,finish)
 opt=inspect(c,w,costs,base,finish)
 assert all(x[z]==y[z]==opt[z] for z in x if z not in ('mig','after_gap','migrated_jobs'))
 raw=dict(case=name(q),M=m,N=n,target=load,seed=seed,pct=pct,U=u,jobs=len(ids),**x,aff=y['mig'],aff_gap=y['after_gap'],aff_jobs=y['migrated_jobs'],saved=x['mig']-y['mig'])
 raw.update(rebind=opt['mig'],rebind_gap=opt['after_gap'],rebind_jobs=opt['migrated_jobs'],delta=x['mig']-opt['mig'])
 raw.update(migration_per_job=x['mig']/len(ids),priority_per_job=x['priority']/len(ids),energy_per_job=x['energy']/len(ids),migration_per_s=x['mig']*1000/H,priority_per_s=x['priority']*1000/H,energy_per_s=x['energy']*1000/H)
 return raw
if __name__=='__main__':
 qs=list(grid());random.Random(3).shuffle(qs)
 rows=[]
 with ProcessPoolExecutor(5) as pool:
  for i,row in enumerate(pool.map(pair,qs)):
   rows.append(row)
   if i%50==0:print(i,flush=True)
 assert len(rows)==864
 save('triple',sorted(rows,key=lambda r:r['case']))
