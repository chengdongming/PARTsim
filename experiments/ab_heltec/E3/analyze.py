from check3 import *
import numpy as np
from statistics import mean
def read(p):
 with p.open(encoding='utf-8-sig') as f:return list(csv.DictReader(f))
def num(x):
 try:return int(x)
 except ValueError:return float(x)
data=[{k:num(v) if k!='case' else v for k,v in r.items()} for r in read(OUT/'triple.csv')]
assert len(set(x['case'] for x in data))==len(data)==864
def agg(a):
 d={k:sum(r[k] for r in a) for k in ['jobs','miss','mig','aff','rebind','priority','energy','native_pre','native_energy','mixed','checks','stop','idle','active','empty','migrated_jobs','after_gap']}
 for k in ['aff','rebind']:
  d[k+'_pct']=100*(1-d[k]/d['mig'])
  d[k+'_win']=sum(r['mig']>r[k] for r in a)
  d[k+'_equal']=sum(r['mig']==r[k] for r in a)
  d[k+'_loss']=sum(r['mig']<r[k] for r in a)
 for k in ['priority','energy','mig','aff','rebind']:
  d[k+'_per_job']=d[k]/d['jobs'];d[k+'_per_s']=d[k]*1000/(H*len(a))
 return dict(runs=len(a),**d,miss_pct=d['miss']*100/d['jobs'],all_pass=sum(x['miss']==0 for x in a))
sets=[];supplies=[]
for q in grid():
 w,c,seed,u=design(q)
 if q[-1]==80:sets.append(dict(seed=seed,M=q[0],N=q[1],target=q[2],U=u,U_norm=u/q[0],periods=' '.join(str(t.T) for t in w.tasks),wcet=' '.join(str(t.C) for t in w.tasks),unit_uJ=' '.join(map(str,c))))
 rate=sum(F(t.C,t.T)*t.energy for t in w.tasks)
 supplies.append(dict(case=name(q),seed=seed,supply=q[-1],real_supply_pct=float(100*sum(w.harvest[:CUT])/w.scale/CUT/rate),offered_uJ=sum(w.harvest)*1e6/w.scale))
assert len({(x['periods'],x['wcet'],x['unit_uJ']) for x in sets})==288
save('tasks',sets);save('supply',supplies)
groups=[]
for dims in ([],['pct'],['target'],['M','N'],['M','N','target','pct']):
 for vals in sorted({tuple(x[k] for k in dims) for x in data}):
  a=[x for x in data if tuple(x[k] for k in dims)==vals]
  groups.append(dict(group='_'.join(dims) or 'all',level='/'.join(map(str,vals)) or 'all',**agg(a)))
save('groups',groups)
