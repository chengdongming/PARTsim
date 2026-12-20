from campaign import *
def alternate(q):
 w,costs,seed,U=design(q)
 d=Path('random3')/name(q)/'rebind'
 if (d/'trace.json.gz').exists(): return name(q)
 run(d,w,costs,Path('build/rtsim/rebind'))
 with (d/'trace.json').open('rb') as inp,gzip.open(d/'tmp.gz','wb',compresslevel=2) as out:shutil.copyfileobj(inp,out)
 (d/'tmp.gz').replace(d/'trace.json.gz');(d/'trace.json').unlink()
 return name(q)
if __name__=='__main__':
 qs=list(grid());random.Random(3).shuffle(qs)
 with ProcessPoolExecutor(6) as pool:
  for i,v in enumerate(pool.map(alternate,qs)):
   if i%25==0:print(i,v,flush=True)
