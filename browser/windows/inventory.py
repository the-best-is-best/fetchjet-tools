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


def inspect(image):
    require(512 <= len(image) <= 8388608 and image[:2] == b"MZ", "size or DOS header")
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
                return
    raise ValueError("FetchJet release signature rejected")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("tag")
    parser.add_argument("exe", type=Path)
    args = parser.parse_args()
    require(re.fullmatch(r"browser-\d+\.\d+\.\d+-[1-9]\d*", args.tag, re.ASCII), "invalid tag")
    require(args.exe.name == "FetchJetBrowser.exe" and not args.exe.is_symlink(), "unexpected asset")
    require(args.exe.stat().st_size <= 8388608, "oversize EXE")
    image = args.exe.read_bytes()
    inspect(image)
    signature = args.exe.with_suffix(".exe.sig").read_text(encoding="ascii").strip()
    require(88 <= len(signature) <= 104, "invalid signature size")
    source = args.app / "sharedLogic/src/commonMain/kotlin/com/michelle/raouf/fetch_jet/core/update"
    verify(image, signature, (source / "UpdateSignature.kt").read_text(encoding="utf-8"))
    version = re.search(r'const val APP_VERSION = "([^"]+)"', (source / "AppVersion.kt").read_text(encoding="utf-8"))
    require(version, "missing app version")
    print(json.dumps(dict(tag=args.tag, host=version[1], abi=1, bytes=len(image),
                          sha256=hashlib.sha256(image).hexdigest(), signature=signature), indent=2))


if __name__ == "__main__":
    main()
