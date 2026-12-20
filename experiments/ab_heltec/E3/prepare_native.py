"""Stage the verified PARTsim sources in a private build directory."""
from hashlib import sha256
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
BASE = "304f94a9f3ad080f260754ed038322696d195ecf"


def prepare():
    prefix = "./E3/native/"
    manifest = (HERE.parent / "SHA256SUMS").read_text(encoding="utf-8")
    count = 0
    for line in manifest.splitlines():
        digest, path = line.split("  ", 1)
        if not path.startswith(prefix) or path == prefix + "GNUmakefile":
            continue
        name = path.removeprefix(prefix)
        target = HERE / "native" / name
        count += 1
        if target.exists():
            if sha256(target.read_bytes()).hexdigest() != digest:
                raise SystemExit(f"Local changes in {target}. Move it aside before rebuilding.")
            continue
        source = REPO / name
        data = source.read_bytes() if source.is_file() else b""
        if sha256(data).hexdigest() != digest:
            try:
                data = subprocess.check_output(["git", "-C", str(REPO), "show", f"{BASE}:{name}"])
            except (OSError, subprocess.CalledProcessError) as exc:
                raise SystemExit(f"Cannot read {name}. Run git fetch origin {BASE} in PARTsim.") from exc
        if sha256(data).hexdigest() != digest:
            raise SystemExit(f"Unexpected PARTsim source version for {name}")
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as out:
            out.write(data)
    if not count:
        raise SystemExit("No native sources in SHA256SUMS")
    print(f"Verified {count} PARTsim source files.")


if __name__ == "__main__":
    prepare()
