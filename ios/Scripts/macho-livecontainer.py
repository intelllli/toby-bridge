"""Transforme l'exécutable d'une app en bibliothèque, comme LiveContainer à l'installation
(LCPatchExecSlice). Usage : macho-livecontainer.py EXECUTABLE"""
import struct, sys

path = sys.argv[1]
data = bytearray(open(path, "rb").read())
magic, cpu, sub, kind, ncmds, size, flags, _ = struct.unpack_from("<8I", data, 0)
assert magic == 0xFEEDFACF and kind == 2, "exécutable arm64 attendu"
at, text = 32, None
for _i in range(ncmds):
    cmd, length = struct.unpack_from("<2I", data, at)
    if cmd == 0x19:
        name = bytes(data[at + 8:at + 24]).rstrip(b"\0")
        if name == b"__PAGEZERO":
            struct.pack_into("<2Q", data, at + 24, 0x100000000 - 0x4000, 0x4000)
        if name == b"__TEXT":
            for s in range(struct.unpack_from("<I", data, at + 64)[0]):
                section = at + 72 + 80 * s
                if bytes(data[section:section + 16]).rstrip(b"\0") == b"__text":
                    text = struct.unpack_from("<I", data, section + 48)[0]
    at += length

def dylib(cmd, name):
    raw = name.encode() + b"\0"
    raw += b"\0" * (-len(raw) % 8)
    return struct.pack("<6I", cmd, 24 + len(raw), 24, 2, 0x10000, 0x10000) + raw

extra = [dylib(0xD, path.split("/")[-1]), dylib(0xC, "@loader_path/../../Tweaks/TweakLoader.dylib")]
blob = b"".join(extra)
assert text and at + len(blob) + 16 <= text, "pas la place"
data[at:at + len(blob)] = blob
struct.pack_into("<4I", data, 12, 6, ncmds + len(extra), size + len(blob), (flags | 0x100000) & ~0x200000)
open(path, "wb").write(data)
