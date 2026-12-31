"""Run with Python 3.9+ in the archive. Outputs verified originals in restored/."""
from pathlib import Path
import hashlib, gzip,sys,urllib.request
root=Path(__file__).resolve().parent
out=root/'restored'
out.mkdir(exist_ok=True)
url='https://raw.githubusercontent.com/chengdongming/PARTsim/refs/heads/archive/heltec-ab-20261231/Heltec-AB-20261231/raw/'
def read(name):
    f=root/'raw'/name
    if f.exists(): return f.read_bytes()
    if '--download' not in sys.argv: raise FileNotFoundError(name)
    with urllib.request.urlopen(url+name, timeout=120) as r: return r.read()
def restore(name,n,sha):
    b=gzip.decompress(b''.join(read(f'{name}.gz.{i:03d}') for i in range(1,n+1)))
    if hashlib.sha256(b).hexdigest()!=sha: raise ValueError(name)
    dst=out/name
    if dst.exists():
        if dst.read_bytes()!=b: raise FileExistsError(dst)
    else:
        with dst.open('xb') as f: f.write(b)
    print(name,len(b),'SHA256 OK')
restore('asdf.csv',15,'fde2f4b2892ae74f737a5a5fdfafec4e692bb79dcc48380947f8dcff471e7c19')
restore('qwe.csv',4,'f7b49c9ba53711a56ffa308c244bf027637b8f31c68cabd58bbb05cdc5a06de2')
restore('asdzz.csv',4,'73b65ab1bbfd14734ebcbb7c4a547d1c72134b520bec7c28ca16c54aff4e2a87')
restore('zxc.csv',4,'b3069d2eef74886a7cf17f836bb74a3011efe913b54580edc757841e5524ce46')
