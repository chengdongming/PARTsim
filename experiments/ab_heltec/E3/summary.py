from pathlib import Path
import csv,statistics as st
base=Path(__file__).resolve().parent/'result'
def read(s):
 with open(base/(s+'.csv'),encoding='utf-8-sig') as f:return {r['case']:r for r in csv.DictReader(f)}
a=read('cases');b=read('limit');h=read('host')
assert len(a)==864 and a.keys()==b.keys()==h.keys()
for i in a:
 assert all(a[i][x]==b[i][x] for x in ['original','miss','jobs','active','equal','ticks','idle'])
 assert a[i]['equal']=='1'
def group(label,items):
 def tot(col,d=b):return sum(int(d[i][col]) for i in items)
 old=tot('original')
 r=dict(group=label,inputs=len(items),ticks=tot('ticks'),active=tot('active'),jobs=tot('jobs'),miss=tot('miss'),original=old)
 for tag,t in [('fast',a),('limit',b)]:
  n=tot('optimized',t)
  r.update({tag+'_'+k:v for k,v in dict(checks=n,saved_pct=100*(old-n)/old,less=sum(int(t[i]['saved'])>0 for i in items),tie=sum(int(t[i]['saved'])==0 for i in items),more=sum(int(t[i]['saved'])<0 for i in items),hits=tot('hits',t),failed=tot('fallback_checks',t),scans=tot('scans',t)).items()})
 for m in ['original','fast','limit']:
  key=m+'_ns64'
  r[m+'_host_us']=tot(key,h)/64000/len(items)
  r[m+'_host_reduction_pct']=100*(1-tot(key,h)/tot('original_ns64',h))
  r[m+'_host_median_us']=st.median(int(h[i][key])/64000 for i in items)
 return r
rows=[group('all',list(a))]
for c in ['supply','load','configuration']:
 def field(i):return a[i][c] if c!='configuration' else a[i]['cores']+'c'+a[i]['tasks']+'t'
 for v in sorted({field(i) for i in a},key=lambda v:int(v) if v.isdigit() else v):
  rows.append(group(c+'_'+v,[i for i in a if field(i)==v]))
with open(base/'summary.csv','w',encoding='utf-8-sig') as f:
 w=csv.DictWriter(f,fieldnames=rows[0].keys());w.writeheader();w.writerows(rows)
for r in rows:print(r['group'],*[round(r[k],3) for k in ['original','fast_checks','limit_checks','limit_saved_pct','limit_more','original_host_us','fast_host_us','limit_host_us','limit_host_reduction_pct']])
