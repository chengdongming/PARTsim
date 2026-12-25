"""Python 3.9+. Run inside the download directory. No third-party dependencies."""
import hashlib, shutil, urllib.request, zipfile
from pathlib import Path
base='https://raw.githubusercontent.com/chengdongming/PARTsim/refs/heads/archive/heltec-ab-20261225/Heltec-AB-20261225/'
def digest(p):
    h=hashlib.sha256()
    with p.open('rb') as f:
        for b in iter(lambda:f.read(1048576),b''): h.update(b)
    return h.hexdigest()
def fetch(name,expected=None):
    p=Path(name)
    if not p.exists():
        print('Downloading',name)
        with urllib.request.urlopen(base+name,timeout=120) as r:
            data=r.read()
        if expected and hashlib.sha256(data).hexdigest()!=expected: raise ValueError(name)
        with p.open('xb') as f: f.write(data)
    if expected and digest(p)!=expected: raise ValueError('Checksum mismatch: '+name)
    return p
files={}
for line in fetch('SHA256SUMS').read_text().splitlines():
    h,name=line.split()
    if Path(name).name!=name: raise ValueError(name)
    files[name]=fetch(name,h)
out=Path('restored')
out.mkdir(exist_ok=False)
with zipfile.ZipFile(files['results.zip']) as z:z.extractall(out)
for line in (out/'SHA256SUMS').read_text(encoding='utf-8').splitlines():
    h,name=line.split('  ',1)
    if digest(out/name)!=h: raise ValueError(name)
for line in (out/'RAW_SHA256SUMS').read_text().splitlines():
    h,name=line.split()
    key=Path(name).stem
    archive=key+'.zip'
    p=files.get(archive)
    if not p:
        p=out/archive
        with p.open('xb') as target:
            for k in sorted(files):
                if k.startswith(archive+'.'):
                    with files[k].open('rb') as src: shutil.copyfileobj(src,target)
    target=out/(key if key in ['7894','7412','9632','9874'] else 'recheck')/name
    with zipfile.ZipFile(p) as z,z.open(name) as src,target.open('xb') as f: shutil.copyfileobj(src,f)
    if digest(target)!=h:raise ValueError(name)
    if p.parent==out:p.unlink()
    print('OK',target)
print('Verified results and raw files in restored/')
