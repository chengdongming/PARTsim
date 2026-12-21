"""Python 3.9+. Download or join the three original PARTsim trace archives."""
import argparse, hashlib, os, shutil, tempfile, time, zipfile
from pathlib import Path
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parent
URL = "https://raw.githubusercontent.com/chengdongming/PARTsim/5af2399cadf3a641a4b3b5311cdc844734d926ac/Heltec-AB-20261221/traces/parts/"
PACKAGES = {'AB-06-E3-rtsim.zip': '3a053836570076e983dfd83dbd79f211804b329984ea6792d6e198228f904d8f', 'AB-07-E3-aff.zip': '3cccf8903ad16bc8cfce3520014d00956a9e87287fd792853cc27c1060d2b397', 'AB-08-E3-rebind.zip': '70ac05b40ac4e3f26fcea8f344a48d12c3e9605a2d7f387b2609ee0012115949'}
PARTS = {'AB-06-E3-rtsim.zip.001': 'b8456a221b02487e8cc5a931b546718713a96b2cec48455e779cee35bf51185e', 'AB-06-E3-rtsim.zip.002': '28186dc680578bc4b268e1013124d33733d71412826ad94d972a40631e0f2f73', 'AB-06-E3-rtsim.zip.003': 'bf6a62c976b6cff7bbddb5096014a24585a9f08657f5e89696a8f2a3c8d8a3eb', 'AB-06-E3-rtsim.zip.004': '9dcb1c44dbeddec3e9b1a3f15043b617e79fc87e1d68f1b7a99248a951719cc7', 'AB-06-E3-rtsim.zip.005': '1f8265c8bfec04eb6073c4de4f033db6140f907f2e01b53e31e8f2723699410e', 'AB-06-E3-rtsim.zip.006': 'a1a2b5f362a9ee48a074887c958226cb64a2ae75dbacfcdddb9e76a8bc0d1e99', 'AB-06-E3-rtsim.zip.007': 'e4024a96a514bc1f62892169f78857e7052b438b2f556ad09536fd89bfba4eaa', 'AB-06-E3-rtsim.zip.008': 'eda951458f4f00fea67eabf4a1925b5a18ec594f052705a95d81436f2f24b26a', 'AB-06-E3-rtsim.zip.009': '235ed672ad964347b43f647daa8cb17d0de2b83f2019f058e9b9cc0b3e9664e9', 'AB-06-E3-rtsim.zip.010': 'f6df17625bdc6297090c440f64981810a7bd2c9bd31a9f5f33310562749d32c7', 'AB-06-E3-rtsim.zip.011': 'acd6cab50325bcdbf4b4df76f5f37fdbbc74c70cce12f24f6d32cfa57dcdab52', 'AB-07-E3-aff.zip.001': '9c391ac07262983dcf4f00924a8076b6670de0106740c82b035432b6fa24749e', 'AB-07-E3-aff.zip.002': '89a40aa2b9d931d2cc3a3e93763957d382d5163b655f9f487e58dc473ec8e076', 'AB-07-E3-aff.zip.003': 'b01567bb4490dc97f57f48a96afeedcadd95f6571d5cba5e2d95e45d6fdbb150', 'AB-07-E3-aff.zip.004': 'b169d8c1a917f235ab61cf1286acf5bd549dc0e5a9e6c2cd436ac4c4ca5788b0', 'AB-07-E3-aff.zip.005': '94954c2161de2ed4c08593c94637de9923ce3f30efa1c21f926b4ba8325e63e7', 'AB-07-E3-aff.zip.006': 'a84e20b19bf6353afef216e2f85a61b6501b65d17d9dbcd63e5f86154f94715b', 'AB-07-E3-aff.zip.007': 'a956383945b730590c8faa017c2025e0da861cb5a1a1484e5c03150ac1959e37', 'AB-07-E3-aff.zip.008': '7dfc3bb158a053cbcdaad34010917fe38f7c73670abc8798ad78c7ff0b87c000', 'AB-07-E3-aff.zip.009': 'ccb859c8c2c70168994efe64e32ac842e86ce9a023401958a7e980496243567c', 'AB-07-E3-aff.zip.010': 'c0fdd4dca602ec7362ef9e2bcd0d02c3357defd70169517b8220b8ca1f96a48b', 'AB-07-E3-aff.zip.011': 'df5a5d7c22433d565d74e0dcd831660469c6f65841d8dc73671e80aed0925a77', 'AB-08-E3-rebind.zip.001': '0fbc5a2ea2eed906e4c87b86f014d72c21dd056527e004d5d128ab5c63154b2e', 'AB-08-E3-rebind.zip.002': 'd0dc336d0561603d55115d4ca7802fd4f5a98d1012d1e34fc1d31e76cfbc82c1', 'AB-08-E3-rebind.zip.003': '40a17f85ef27be4a4b48c2a33a4ef30b1090343adbedf7a198951ba4de72aed0', 'AB-08-E3-rebind.zip.004': '15d9ec33da28a8589f82569c52c7a6fb5c181247ea8a56802b8245c94bd69ff2', 'AB-08-E3-rebind.zip.005': '3c6e6e5b4651b2699d2e405d3057bbb153ab9a0ec0378dd31189ce3295ddfe00', 'AB-08-E3-rebind.zip.006': 'b337dde778fcdffb283e4308f1aaeafa3de86b3160cb7f697095546799951f02', 'AB-08-E3-rebind.zip.007': '0f6fc3e72c53756cbc08cdb8adc028c5a57be3083ea27f8fd68313dea04491db', 'AB-08-E3-rebind.zip.008': '8013970e3389cf3df990bebd46be64e533ee49cec17eb2bfafd2ff21cb8658fa', 'AB-08-E3-rebind.zip.009': '0c2b3386b11d0cb16a3340fb11dd15d953e1c3235899c314bc5ea021bcfc9178', 'AB-08-E3-rebind.zip.010': '915f7fc00a0fd2039f98ce548ace767e0318f6423ddf3c2191f27c3d47162947', 'AB-08-E3-rebind.zip.011': '53719690bb7732989623f8d6ba3ce54e0d4e84cdc156f016a313d89997f909fa'}

def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1048576), b""):
            h.update(chunk)
    return h.hexdigest()

def get_part(name, cache):
    for p in [ROOT/"parts"/name, cache/name]:
        if p.is_file() and digest(p) == PARTS[name]:
            return p
    cache.mkdir(parents=True,exist_ok=True)
    target=cache/name
    for attempt in range(4):
        try:
            print("Downloading",name,flush=True)
            with tempfile.NamedTemporaryFile(dir=cache,delete=False) as tmp:
                temp=Path(tmp.name)
                with urlopen(URL+name,timeout=120) as response:
                    shutil.copyfileobj(response,tmp)
            if digest(temp)!=PARTS[name]:
                raise OSError("SHA-256 mismatch: "+name)
            os.replace(temp,target)
            return target
        except OSError:
            if attempt==3: raise
            time.sleep(2**attempt)
        finally:
            if 'temp' in locals(): temp.unlink(missing_ok=True)

def assemble(name, out):
    target=out/name
    cache=out/".ab-trace-cache"
    if not target.exists():
        parts=[get_part(name+f".{i:03}",cache) for i in range(1,12)]
        with tempfile.TemporaryDirectory(dir=out) as td:
            tmp=Path(td)/name
            with tmp.open('wb') as stream:
                for p in parts:
                    with p.open('rb') as src: shutil.copyfileobj(src,stream)
            if digest(tmp)!=PACKAGES[name]: raise SystemExit("Invalid archive: "+name)
            if target.exists(): raise SystemExit("Destination exists: "+str(target))
            tmp.rename(target)
        for p in parts:
            if p.parent==cache: p.unlink(missing_ok=True)
    if digest(target)!=PACKAGES[name]:
        raise SystemExit("Existing file differs, use a new output folder: "+str(target))
    with zipfile.ZipFile(target) as z:
        if len(set(z.namelist()))!=864 or z.testzip() is not None: raise SystemExit("Invalid ZIP: "+name)
    print("OK",name,"864 traces, SHA-256 verified")

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('groups',nargs='*',help='06 07 08 (default: all)')
    parser.add_argument('--out',type=Path,default=ROOT)
    args=parser.parse_args()
    groups=set(args.groups or ['06','07','08'])
    if groups-{'06','07','08'}:parser.error('Use 06, 07 or 08')
    args.out.mkdir(parents=True,exist_ok=True)
    for name in PACKAGES:
        if name[3:5] in groups:assemble(name,args.out)
