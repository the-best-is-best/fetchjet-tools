"""Inspect final signed bytes without executing them. No build, signing, publishing or app edits."""
import argparse
import base64
import hashlib
import json
import re
import struct
import subprocess
import tempfile
from pathlib import Path


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def inspect(image, max_bytes=8388608):
    require(512 <= len(image) <= max_bytes and image[:2] == b"MZ", "size or DOS header")
    pos, = struct.unpack_from("<I", image, 60)
    require(64 <= pos <= len(image) - 264 and image[pos:pos + 4] == b"PE\0\0", "PE header")
    machine, = struct.unpack_from("<H", image, pos + 4)
    size, flags, magic = struct.unpack_from("<HHH", image, pos + 20)
    require(machine == 0x8664 and size == 240 and magic == 0x20b, "require AMD64 PE32+")
    require(flags & 2 and not flags & 0x2000, "require an EXE")
    optional = pos + 24
    subsystem, protection = struct.unpack_from("<HH", image, optional + 68)
    require(subsystem == 2 and protection & 0x4140 == 0x4140, "require GUI, ASLR, NX, CFG")
    count, = struct.unpack_from("<I", image, optional + 108)
    offset, length = struct.unpack_from("<II", image, optional + 144)
    require(count >= 5 and offset >= optional + size and length >= 8 and
            offset + length == len(image), "require final certificate table")


def verify(image, signature, source):
    block = re.search(r"internal val UPDATE_PUBLIC_KEYS = listOf\((.*?)\)", source, re.DOTALL)
    require(block, "no app key list")
    keys = re.findall(r'"([A-Za-z0-9+/]{100,}={0,2})"', block[1])
    require(keys, "no app release keys")
    with tempfile.TemporaryDirectory() as work:
        key, sig = Path(work, "public.der"), Path(work, "signature.der")
        sig.write_bytes(base64.b64decode(signature, validate=True))
        for value in keys:
            key.write_bytes(base64.b64decode(value, validate=True))
            result = subprocess.run(
                ["openssl", "dgst", "-sha256", "-keyform", "DER", "-verify", str(key), "-signature", str(sig)],
                input=image, capture_output=True, timeout=10, check=False)
            if result.returncode == 0:
                return value
    raise ValueError("FetchJet release signature rejected")


def installer_inventory(path, keys, publisher=None):
    require(path.name in ("FetchJetBrowserSetup.exe", "FetchJetBrowserSetup.msi") and
            not path.is_symlink(), "unexpected installer asset")
    require(1 <= path.stat().st_size <= 33554432, "installer size")
    data = path.read_bytes()
    if path.suffix == ".exe":
        inspect(data, max_bytes=33554432)
    else:
        require(data.startswith(bytes.fromhex("d0cf11e0a1b11ae1")), "require MSI compound file")
    sig = path.with_suffix(path.suffix + ".sig").read_text(encoding="ascii").strip()
    require(88 <= len(sig) <= 104, "installer signature size")
    signer = verify(data, sig, keys)
    require(publisher is None or publisher == signer, "installer release key mismatch")
    return dict(name=path.name, bytes=len(data), sha256=hashlib.sha256(data).hexdigest(), signature=sig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("tag")
    parser.add_argument("exe", type=Path)
    parser.add_argument("--installer", type=Path, help="final separately Authenticode-signed installer")
    args = parser.parse_args()
    require(re.fullmatch(r"browser-\d+\.\d+\.\d+-[1-9]\d*", args.tag, re.ASCII), "invalid tag")
    require(args.exe.name == "FetchJetBrowser.exe" and not args.exe.is_symlink(), "unexpected asset")
    require(args.exe.stat().st_size <= 8388608, "oversize EXE")
    image = args.exe.read_bytes()
    inspect(image)
    signature = args.exe.with_suffix(".exe.sig").read_text(encoding="ascii").strip()
    require(88 <= len(signature) <= 104, "invalid signature size")
    source = args.app / "sharedLogic/src/commonMain/kotlin/com/michelle/raouf/fetch_jet/core/update"
    keys = (source / "UpdateSignature.kt").read_text(encoding="utf-8")
    publisher = verify(image, signature, keys)
    version = re.search(r'const val APP_VERSION = "([^"]+)"', (source / "AppVersion.kt").read_text(encoding="utf-8"))
    require(version, "missing app version")
    candidate = dict(tag=args.tag, host=version[1], abi=1, publisherSpki=publisher, bytes=len(image),
                     sha256=hashlib.sha256(image).hexdigest(), signature=signature)
    if args.installer is not None:
        candidate["installer"] = installer_inventory(args.installer, keys, publisher)
    print(json.dumps(candidate, indent=2))


if __name__ == "__main__":
    main()
