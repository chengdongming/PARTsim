from pathlib import Path
import gzip,hashlib,io,csv
root=Path(__file__).resolve().parent
out=root/'restored'
out.mkdir(exist_ok=True)
for r in csv.DictReader((root/'sources.csv').open(encoding='utf-8-sig')):
 name=r['file']
 parts=sorted((root/'raw').glob(name+'.gz.*'))
 assert len(parts)==int(r['parts'])
 content=gzip.decompress(b''.join(p.read_bytes() for p in parts))
 if hashlib.sha256(content).hexdigest()!=r['sha256']:raise ValueError(name)
 dst=out/name
 if dst.exists():
  if dst.read_bytes()!=content:raise FileExistsError(dst)
 else:
  with dst.open('xb') as f:f.write(content)
 print(name,len(content),'OK')
