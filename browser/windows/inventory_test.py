import base64
import struct
import sys
import tempfile
from pathlib import Path
from inventory import inspect, verify, installer_inventory


def rejects(action, *values):
    try:
        action(*values)
    except ValueError:
        return
    raise AssertionError("accepted malformed fixture")


blob = bytearray(512)
blob[:2] = b"MZ"
struct.pack_into("<I", blob, 60, 64)
struct.pack_into("<4sH", blob, 64, b"PE\0\0", 0x8664)
struct.pack_into("<HHH", blob, 84, 240, 2, 0x20b)
struct.pack_into("<HH", blob, 156, 2, 0x4140)
struct.pack_into("<I", blob, 196, 16)
struct.pack_into("<II", blob, 232, 504, 8)
inspect(blob)
for at in (0, 60, 64, 68, 84, 86, 88, 156, 157, 158, 196, 232, 236):
    bad = bytearray(blob)
    bad[at] = 0 if blob[at] else 1
    rejects(inspect, bad)
rejects(inspect, blob + b"x")
rejects(inspect, blob[:130])
rejects(verify, blob, "", "")
if len(sys.argv) == 2:
    source = Path(sys.argv[1]) / "sharedLogic/src/commonMain/kotlin/com/michelle/raouf/fetch_jet/core/update/UpdateSignature.kt"
    keys = source.read_text(encoding="utf-8")
    rejects(verify, blob, base64.b64encode(bytes(72)), keys)
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(temp)
        bad = folder / "wrong.msi"
        bad.write_bytes(bytes(16))
        rejects(installer_inventory, bad, keys)
        installer = folder / "FetchJetBrowserSetup.msi"
        installer.write_bytes(b"not an installer")
        rejects(installer_inventory, installer, keys)
        installer.write_bytes(bytes.fromhex("d0cf11e0a1b11ae1") + bytes(64))
        installer.with_suffix(".msi.sig").write_text(base64.b64encode(bytes(72)).decode("ascii"))
        rejects(installer_inventory, installer, keys)
print("PASS synthetic PE envelope checks and rejection of untrusted signatures")
