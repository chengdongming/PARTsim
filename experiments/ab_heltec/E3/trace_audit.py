"""Read a full PARTsim JSON trace. Count positive-duration dispatch segments only."""
import sys,json
from collections import Counter,defaultdict
from decimal import Decimal
from pathlib import Path
def audit(data):
 if data.get('simulation_completed') is False:raise ValueError('incomplete simulation')
 openjob={};segments=defaultdict(list);decisions=Counter();stats=Counter()
 def close(job,t,why):
  start,cpu=openjob.pop(job)
  if start<t:segments[job].append((start,t,cpu,why))
  else:stats['zero_length']+=1
 prev=Decimal('-Infinity');scheduled=0
 for e in data['events']:
  k=e['event_type']
  if k=='scheduler_decision':
   decisions[e.get('decision_reason','unknown')]+=1
  if k not in ('scheduled','descheduled','kill','end_instance','dline_miss'):continue
  t=Decimal(str(e['time']))
  if t<prev:raise ValueError('time regression')
  prev=t
  job=(e['task_name'],Decimal(str(e['arrival_time'])))
  if k=='scheduled':
   scheduled+=1
   if e.get('cpu_id') is None or int(e['cpu_id'])<0:raise ValueError('missing CPU')
   if job in openjob:
    if openjob[job][0]!=t:raise ValueError('unclosed previous schedule')
    close(job,t,'same_tick')
   openjob[job]=(t,int(e['cpu_id']))
  elif job in openjob:
   close(job,t,e.get('reason','unknown') if k=='descheduled' else k)
  elif k=='descheduled':raise ValueError('orphan deschedule')
 if not scheduled:raise ValueError('missing scheduled events')
 busy=defaultdict(list)
 for j,ss in segments.items():
  for a,b,c,r in ss:
   busy[c].append((a,b))
   if r in ('preemption','insufficient_energy','unknown'):stats[r]+=1
  for u,v in zip(ss,ss[1:]):
   if u[2]!=v[2]:
    stats['migration']+=1
    if u[1]<v[0]:stats['after_gap']+=1
 for spans in busy.values():
  spans.sort()
  if any(a[1]>b[0] for a,b in zip(spans,spans[1:])):raise ValueError('CPU overlap')
 return dict(positive_segments=sum(map(len,segments.values())),migrations=stats['migration'],after_gap=stats['after_gap'],native_preempt=stats['preemption'],native_energy=stats['insufficient_energy'],unknown=stats['unknown'],zero_length=stats['zero_length'],open_excluded=len(openjob),decision_events=dict(decisions))
if __name__=='__main__':
 print(json.dumps(audit(json.loads(Path(sys.argv[1]).read_text())),indent=2))
