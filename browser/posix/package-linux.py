import argparse
import io
import subprocess
import tarfile
from pathlib import Path
from uuid import uuid4

parser = argparse.ArgumentParser()
parser.add_argument("version")
args = parser.parse_args()
if len(args.version.split(".")) != 3 or not all(
        v.isascii() and v.isdigit() and len(v) <= 6 for v in args.version.split(".")):
    parser.error("expected major.minor.patch")
build = Path(__file__).resolve().parent / "build"
binary = build / "FetchJetBrowser"
image = binary.read_bytes()
if binary.is_symlink() or not image.startswith(b"\x7fELF\x02\x01") or image[18:20] != b"\x3e\0":
    raise ValueError("expected x86_64 Linux helper")
if len(image) > 8388608 or b"http://127.0.0.1:" in image:
    raise ValueError("unexpected helper")
out = build / ("private-" + uuid4().hex)
out.mkdir()
(out / "debian-binary").write_bytes(b"2.0\n")
control = f"""Package: fetchjet-browser
Version: {args.version}
Architecture: amd64
Maintainer: FetchJet
Depends: libwebkit2gtk-4.1-0, libgtk-3-0
Description: Optional FetchJet browser helper for private validation
""".encode()


def archive(name, files):
    with tarfile.open(out / name, "w:xz", format=tarfile.USTAR_FORMAT) as tar:
        for path, mode, data in files:
            item = tarfile.TarInfo(path)
            item.uid = item.gid = 0
            item.uname = item.gname = "root"
            item.mode = mode
            if data is None:
                item.type = tarfile.DIRTYPE
                tar.addfile(item)
            else:
                item.size = len(data)
                tar.addfile(item, io.BytesIO(data))


archive("control.tar.xz", [("./control", 0o644, control)])
target = "./opt/fetchjet/browser-v1/FetchJetBrowser"
archive("data.tar.xz", [(d, 0o755, None) for d in ("./opt", "./opt/fetchjet", "./opt/fetchjet/browser-v1")]
        + [(target, 0o755, image)])
deb = out / "fetchjet-browser-amd64.deb"
subprocess.run(["ar", "rcD", deb.name, "debian-binary", "control.tar.xz", "data.tar.xz"], cwd=out, check=True)
subprocess.run(["dpkg-deb", "--info", deb], check=True)
raw = subprocess.check_output(["dpkg-deb", "--fsys-tarfile", deb])
with tarfile.open(fileobj=io.BytesIO(raw)) as tar:
    assert [entry.name for entry in tar if not entry.isdir()] == [target]
    assert all(entry.uid == entry.gid == 0 and entry.mode == 0o755 for entry in tar)
    assert tar.extractfile(target).read() == image
print("PASS private unsigned archive, protected modes, one exact executable", deb)
