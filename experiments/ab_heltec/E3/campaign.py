from pathlib import Path
import os,random,hashlib,subprocess,sys,re,json,gzip,shutil
from concurrent.futures import ProcessPoolExecutor
from fractions import Fraction as F
from experiments.hearts.replay import Workload,Task,run_method
ROOT=Path(__file__).resolve().parent
CUT=600
H=701
def grid():
 for m,n in [(2,6),(2,10),(4,10)]:
  for u in (45,70,90):
   for k in range(32):
    for pct in (80,100,120):
     yield m,n,u,k,pct
def name(q):return '_'.join(map(str,q))
def design(q):
 m,n,u,k,pct=q; seed=2026121700000+m*1000000+n*10000+u*100+k
 r=random.Random(seed)
 periods=sorted(r.sample(range(20,101),n))
 costs=[r.randint(1,4) for _ in periods]
 while True:
  weights=[r.uniform(.2,1.8) for _ in periods]
  wc=[max(1,round(t*w*m*u/(100*sum(weights)))) for t,w in zip(periods,weights)]
  U=sum(F(c,t) for c,t in zip(wc,periods))
  if max(F(c,t) for c,t in zip(wc,periods))<F(9,10) and abs(U/m-F(u,100))<=F(1,200):break
 tasks=[Task('T'+str(i+1),c,t,F(p,10**6)) for i,(c,t,p) in enumerate(zip(wc,periods,costs))]
 z=random.Random(seed+10**10)
 profile=[z.choice((0,0,1,1,1,2,2,3)) for _ in range(H)]
 rate=sum(F(c*p,t) for c,p,t in zip(wc,costs,periods))
 # floor cumulative supply to 10 nJ units, then difference
 mult=rate*pct*CUT/sum(profile[:CUT])
 total=0;prior=0;harvest=[]
 for y in profile:
  total+=y;due=int(total*mult)
  harvest.append(F(due-prior,10**8));prior=due
 return Workload.create(tasks,m,harvest,0,1000,release_cutoff=CUT),costs,seed,float(U)
def run(d,w,costs,exe):
 d.mkdir(parents=True,exist_ok=True)
 task='release_horizon: 600\ntaskset:\n'
 for i,x in enumerate(w.tasks):
  task+=f'''  - name: T{i+1}
    iat: {x.T}
    runtime: {x.C}
    startcpu: 0
    deadline: {x.T}
    ph: 0
    params: "period={x.T},wcet={x.C},arrival_offset=0,task_energy_factor={costs[i]/372:.17g},workload=hash"
    code:
      - fixed({x.C}, hash)

'''
 (d/'jobs.yml').write_text(task)
 (d/'power.csv').write_text('t,W\n'+''.join(f'{i},{v*1000/w.scale:.17g}\n' for i,v in enumerate((*w.harvest,0))))
 s=Path('configs/templates/system_config_unified_template.yml').read_text()
 s=re.sub(r'speed_params: .*','speed_params: [1, 0, 0, 0]',s)
 s=s.replace('numcpus: 4',f'numcpus: {w.processors}').replace('scheduler: gpfp_tie','scheduler: gpfp_asap_block').replace('initial_energy: 100.0','initial_energy: 0.0')
 s=re.sub('(?m)^  (day_of_year|time_of_day_ms|base_harvesting_rate|harvesting_scale|use_real_solar_data|solar_data_file|pv_efficiency|pv_area_m2):.*\n','',s)
 s+=f'''
harvesting:
  source: sampled_trace
  sampled_trace:
    file: {d.resolve()}/power.csv
    time_column: t
    value_column: W
    value_type: electrical_power
'''
 (d/'sys.yml').write_text(s)
 cmd=[str(exe),str(d/'sys.yml'),str(d/'jobs.yml'),str(w.horizon),'--energy-timing','same-slot','--semantic-traces','-t',str(d/'trace.json'),'--run-id',d.name,'--taskset-semantic-hash',hashlib.sha256(task.encode()).hexdigest()]
 with (d/'log').open('w') as f:
  subprocess.run(cmd,env=dict(os.environ,PYTHONPATH=str(Path.cwd()),PARTSIM_QUIET_STDOUT='1'),stdout=f,stderr=f,timeout=60,check=True)
 return d
def paired(q):
 w,costs,seed,U=design(q)
 root=Path('random3')/name(q)
 for mode in ['rtsim','aff']:
  d=root/mode
  if (d/'trace.json.gz').exists():continue
  run(d,w,costs,Path('build/rtsim')/mode)
  dest=d/'trace.json'
  with dest.open('rb') as inp,gzip.open(d/'tmp.gz','wb',compresslevel=2) as out:shutil.copyfileobj(inp,out)
  (d/'tmp.gz').replace(d/'trace.json.gz');dest.unlink()
 return name(q)
if __name__=='__main__':
 qs=list(grid());random.Random(3).shuffle(qs)
 with ProcessPoolExecutor(6) as pool:
  for i,n in enumerate(pool.map(paired,qs)):
   if i%25==0: print(i,n,flush=True)
