"""Run next to reconstructed ZIPs. Pass path to extracted AB2026 as argument."""
import csv,sys,gzip,json,zipfile
from pathlib import Path
root=Path(sys.argv[1]).resolve()
sys.path.insert(0,str(root/'code/E3'))
from trace_audit import audit
with (root/'data/E3/results/triple.csv').open(encoding='utf-8-sig') as stream:
    cases={r['case']:r for r in csv.DictReader(stream)}
if len(cases)!=864:raise ValueError('Expected 864 cases')
for i,(mode,key) in enumerate([('rtsim','mig'),('aff','aff'),('rebind','rebind')],6):
    total=0
    with zipfile.ZipFile(Path(__file__).parent/f'AB-0{i}-E3-{mode}.zip') as z:
        for case,r in cases.items():
            data=json.loads(gzip.decompress(z.read(f'random3/{case}/{mode}/trace.json.gz')))
            n=audit(data)['migrations']
            if n!=int(r[key]):raise ValueError((case,mode,n,r[key]))
            total+=n
    print(mode, len(cases),'cases, migrations',total,flush=True)
