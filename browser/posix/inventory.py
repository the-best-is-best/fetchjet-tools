import argparse
import hashlib
import json
import re
import runpy
import subprocess
import tarfile
import io
from pathlib import Path

common = runpy.run_path(str(Path(__file__).resolve().parents[1] / "windows/inventory.py"))
require = common["require"]
verify = common["verify"]


def checked(path, limit, keys):
    require(path.is_file() and not path.is_symlink() and 1 <= path.stat().st_size <= limit, "invalid asset")
    signature = path.with_suffix(path.suffix + ".sig")
    require(signature.is_file() and not signature.is_symlink() and signature.stat().st_size <= 108, "missing signature")
    detached = signature.read_text(encoding="ascii").strip()
    require(88 <= len(detached) <= 104, "signature size")
    data = path.read_bytes()
    signer = verify(data, detached, keys)
    return signer, dict(bytes=len(data), sha256=hashlib.sha256(data).hexdigest(), signature=detached)


def inventory(app, tag, exe, installer):
    require(re.fullmatch(r"browser-\d+\.\d+\.\d+-[1-9]\d*", tag, re.ASCII), "invalid tag")
    require(exe.name == "FetchJetBrowser", "unexpected helper")
    require(installer.name in ("fetchjet-browser-amd64.deb", "FetchJetBrowser-arm64.pkg"), "unexpected installer")
    source = app / "sharedLogic/src/commonMain/kotlin/com/michelle/raouf/fetch_jet/core/update"
    keys = (source / "UpdateSignature.kt").read_text(encoding="utf8")
    version = re.search(r'const val APP_VERSION = "([^"]+)"', (source / "AppVersion.kt").read_text(encoding="utf8"))
    require(version, "missing app version")
    publisher, package = checked(exe, 8388608, keys)
    signer, setup = checked(installer, 33554432, keys)
    require(signer == publisher, "installer release key mismatch")
    if installer.suffix == ".deb":
        require(subprocess.check_output(["dpkg-deb", "-f", installer, "Architecture"]).strip() == b"amd64", "architecture")
        data = subprocess.check_output(["dpkg-deb", "--fsys-tarfile", installer], timeout=20)
        with tarfile.open(fileobj=io.BytesIO(data)) as tar:
            target = "./opt/fetchjet/browser-v1/FetchJetBrowser"
            require([i.name for i in tar if not i.isdir()] == [target], "unexpected payload")
            require(all(i.uid == i.gid == 0 and i.mode == 0o755 for i in tar), "unsafe permissions")
            require(tar.getmember(target).isreg() and tar.extractfile(target).read() == exe.read_bytes(), "payload mismatch")
    else:
        subprocess.run(["codesign", "--verify", "--strict", "--deep", exe.parents[2]], check=True)
        subprocess.run(["spctl", "--assess", "--type", "install", installer], check=True)
    return dict(tag=tag, host=version[1], abi=1, publisherSpki=publisher, **package,
                installer=dict(name=installer.name, **setup))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Private review only. Requires independent OS publisher and installation review.")
    parser.add_argument("app", type=Path)
    parser.add_argument("tag")
    parser.add_argument("exe", type=Path)
    parser.add_argument("installer", type=Path)
    args = parser.parse_args()
    print(json.dumps(inventory(**vars(args)), indent=2))
