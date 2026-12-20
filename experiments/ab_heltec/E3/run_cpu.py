from campaign import *
import tempfile,csv
def bench(q):
 w,c,*_=design(q)
 with tempfile.TemporaryDirectory() as tmp:
  d=run(Path(tmp)/'cpu',w,c,Path('build/rtsim/cpubench'))
  times=list(map(int,re.search('CPUNS (.*)',(d/'log').read_text()).group(1).split()))
  return [name(q)]+times
if __name__=='__main__':
 qs=list(grid());random.Random(132).shuffle(qs)
 with ProcessPoolExecutor(5) as pool,open(ROOT/'result/host.csv','w') as f:
  out=csv.writer(f);out.writerow(['case','original_ns64','fast_ns64','limit_ns64'])
  for i,row in enumerate(pool.map(bench,qs)):
   out.writerow(row);f.flush()
   if i%100==0:print(i,flush=True)
