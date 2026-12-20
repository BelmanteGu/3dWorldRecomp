#!/usr/bin/env python3
"""Inspect and merge shader packs (runtime/src/gfx/vulkan/shader_pack.h).

usage:
  shaderpack.py info  PACK
  shaderpack.py merge OUT PACK [PACK ...]    union by key; the first pack that has a key wins
  shaderpack.py diff  WANTED PACK            how much of WANTED's shaders PACK has (by key), vertex and pixel
  shaderpack.py retag OUT PACK REFERENCE     PACK for the build that recorded REFERENCE (another glslang version: the
                                             PC's and the APK's differ, and the game ignores a pack with the other's
                                             fingerprint). Refused unless every shader both have is the same one
  shaderpack.py stamp OUT PACK 4 16.0.0      PACK for a build of translator version 4 with glslang 16.0.0 (the APK), without
                                             a pack recorded there; the options (NaN rules) stay those of PACK
  shaderpack.py noloops OUT PACK             PACK without the shaders that have a loop (translator version 4 changed
                                             only those): then retag makes a version 3 pack serve a version 4 build

A pack is the translator's output for the shaders a game really used (metadata the renderer reads from the
Latte decompiler, SPIR-V, identity hashes), keyed by content hashes: a pack made on a PC serves a phone.
Packs only merge when they come from the same translator (same header fingerprint).

Format (little endian), the same as shader_pack.cpp:
  "WWSP0001"  u64 fingerprint  u32 uses u32 shaders u32 blobs
  uses:    u64 linkage, u8 unitCount, u8 units[18], u32 exports, u8 streamout
  blobs:   u64 hash, u32 words, u32 zsize, zlib bytes
  shaders: u64 key, u32 size, record (its last 8 bytes: the SPIR-V blob hash)
  u64 checksum of everything before it
"""
import struct
import sys

MAGIC = b"WWSP0001"
M64 = (1 << 64) - 1
UNITS = 18
USE_SIZE = 8 + 1 + UNITS + 4 + 1


def fast_hash(data, seed=0x9E3779B97F4A7C15):
    h = seed
    n = len(data) & ~7
    for (w,) in struct.iter_unpack("<Q", memoryview(data)[:n]):
        h = ((h ^ w) * 0xFF51AFD7ED558CCD) & M64
        h ^= h >> 32
    for b in data[n:]:
        h = ((h ^ b) * 0x100000001B3) & M64
    return h ^ (h >> 29)


def parse(path):
    data = open(path, "rb").read()
    if len(data) < 8 + 8 + 12 + 8 or data[:8] != MAGIC:
        sys.exit("%s: not a shader pack" % path)
    if struct.unpack_from("<Q", data, len(data) - 8)[0] != fast_hash(data[:-8]):
        sys.exit("%s: damaged (checksum)" % path)
    fingerprint, uses_n, shaders_n, blobs_n = struct.unpack_from("<QIII", data, 8)
    at = 8 + 8 + 12
    uses = {}
    for _ in range(uses_n):
        uses[struct.unpack_from("<Q", data, at)[0]] = data[at:at + USE_SIZE]
        at += USE_SIZE
    blobs = {}
    for _ in range(blobs_n):
        h, words, zsize = struct.unpack_from("<QII", data, at)
        blobs[h] = data[at:at + 16 + zsize]
        at += 16 + zsize
    shaders = {}
    for _ in range(shaders_n):
        key, size = struct.unpack_from("<QI", data, at)
        shaders[key] = data[at + 12:at + 12 + size]
        at += 12 + size
    if at != len(data) - 8:
        sys.exit("%s: trailing bytes" % path)
    return fingerprint, uses, blobs, shaders


def info(path):
    fingerprint, uses, blobs, shaders = parse(path)
    raw = sum(struct.unpack_from("<I", b, 8)[0] * 4 for b in blobs.values())
    comp = sum(len(b) - 16 for b in blobs.values())
    vertex = sum(1 for r in shaders.values() if r[0])
    print("%s: %d shaders (%d vertex, %d pixel), %d programs, %d SPIR-V blobs" %
          (path, len(shaders), vertex, len(shaders) - vertex, len(uses), len(blobs)))
    print("  fingerprint %016x; SPIR-V %.1f MB, compressed %.1f MB" % (fingerprint, raw / 1e6, comp / 1e6))


def diff(wanted_path, pack_path):
    _, _, _, wanted = parse(wanted_path)
    _, _, _, have = parse(pack_path)
    for name, flag in (("vertex", 1), ("pixel", 0)):
        keys = [k for k, r in wanted.items() if r[0] == flag]
        found = sum(1 for k in keys if k in have)
        print("%s: %d of %d (%.1f%%)" % (name, found, len(keys), 100.0 * found / max(1, len(keys))))
    print("%s also has %d shaders %s lacks" % (pack_path, sum(1 for k in have if k not in wanted), wanted_path))


def merge(out, paths):
    fingerprint = None
    uses, blobs, shaders = {}, {}, {}
    for path in paths:
        f, u, b, s = parse(path)
        if fingerprint is None:
            fingerprint = f
        elif f != fingerprint:
            sys.exit("%s: made by another translator (fingerprint %016x, not %016x)" % (path, f, fingerprint))
        before = len(shaders)
        for k, v in u.items():
            uses.setdefault(k, v)
        for k, v in b.items():
            blobs.setdefault(k, v)
        for k, v in s.items():
            shaders.setdefault(k, v)
        print("%s: %d shaders (%d new)" % (path, len(s), len(shaders) - before))
    body = bytearray(MAGIC + struct.pack("<QIII", fingerprint, len(uses), len(shaders), len(blobs)))
    for v in uses.values():
        body += v
    for v in blobs.values():
        body += v
    for k, v in shaders.items():
        h = struct.unpack_from("<Q", v, len(v) - 8)[0]
        if h not in blobs:
            sys.exit("shader %016x lacks its SPIR-V blob" % k)
        body += struct.pack("<QI", k, len(v)) + v
    body += struct.pack("<Q", fast_hash(bytes(body)))
    open(out, "wb").write(body)
    print("%s: %d shaders, %d programs, %d blobs, %.1f MB" % (out, len(shaders), len(uses), len(blobs), len(body) / 1e6))


def noloops(out, pack_path):
    import zlib
    fingerprint, uses, blobs, shaders = parse(pack_path)
    looped = set()
    for h, b in blobs.items():
        words = struct.unpack("<%dI" % struct.unpack_from("<I", b, 8)[0], zlib.decompress(b[16:]))
        at = 5
        while at < len(words):
            if words[at] & 0xFFFF == 246:  # OpLoopMerge
                looped.add(h)
                break
            at += words[at] >> 16
    kept = {k: v for k, v in shaders.items() if struct.unpack_from("<Q", v, len(v) - 8)[0] not in looped}
    blobs = {h: b for h, b in blobs.items() if h not in looped}
    body = bytearray(MAGIC + struct.pack("<QIII", fingerprint, len(uses), len(kept), len(blobs)))
    for v in uses.values():
        body += v
    for v in blobs.values():
        body += v
    for k, v in kept.items():
        body += struct.pack("<QI", k, len(v)) + v
    body += struct.pack("<Q", fast_hash(bytes(body)))
    open(out, "wb").write(body)
    print("%s: %d shaders, %d with a loop left out" % (out, len(kept), len(shaders) - len(kept)))


def retag(out, pack_path, reference_path, least=100):
    _, uses, _, shaders = parse(pack_path)
    target, ref_uses, _, ref_shaders = parse(reference_path)
    # a record ends with its SPIR-V's hash, which follows glslang; the rest (metadata, GLSL identity) must not differ
    common = [k for k in shaders if k in ref_shaders]
    different = sum(1 for k in common if shaders[k][:-8] != ref_shaders[k][:-8])
    different += sum(1 for k in uses if k in ref_uses and uses[k] != ref_uses[k])
    if len(common) < least or different:
        sys.exit("not retagged: %d shaders in common (at least %d wanted), %d different" % (len(common), least, different))
    data = bytearray(open(pack_path, "rb").read()[:-8])
    struct.pack_into("<Q", data, 8, target)
    data += struct.pack("<Q", fast_hash(bytes(data)))
    open(out, "wb").write(data)
    print("%s: fingerprint %016x, %d shaders in common checked" % (out, target, len(common)))


def expected(translator, options, glslang, sizes):
    """The fingerprint a build expects (shader_pack.cpp fingerprint, shaders.cpp cache_fingerprint): translator version, its
    option bits (8: the R600's NaN rules, every phone), the glslang version, the sizes of the structs kept as raw bytes"""
    h = 14695981039346656037
    for c in b"WWVKSC02:glsl450:vk1.1:spv1.3:noopt:resources1:strictmul1:finite1:\0":
        h = ((h ^ c) * 1099511628211) & M64
    spirv = (options << 8) ^ h ^ (glslang[0] << 48) ^ (glslang[1] << 32) ^ (glslang[2] << 16)
    return fast_hash(struct.pack("<6Q", translator, spirv, *sizes, 18))


def stamp(out, pack_path, translator, glslang):
    """PACK for a build with another glslang, when no pack of that build is at hand: only if PACK is this translator's"""
    sizes, here = (316, 37, 196), parse(pack_path)[0]
    known = [(o, g) for o in (0, 8) for g in ((16, 6, 0), (16, 0, 0)) if expected(translator, o, g, sizes) == here]
    if not known:
        sys.exit("%s: fingerprint %016x is not translator %d with known options" % (pack_path, here, translator))
    target = expected(translator, known[0][0], glslang, sizes)
    data = bytearray(open(pack_path, "rb").read()[:-8])
    struct.pack_into("<Q", data, 8, target)
    data += struct.pack("<Q", fast_hash(bytes(data)))
    open(out, "wb").write(data)
    print("%s: fingerprint %016x (options %d, glslang %d.%d.%d)" % (out, target, known[0][0], *glslang))


def main(argv):
    if len(argv) == 3 and argv[1] == "info":
        info(argv[2])
    elif len(argv) == 4 and argv[1] == "diff":
        diff(argv[2], argv[3])
    elif len(argv) == 4 and argv[1] == "noloops":
        noloops(argv[2], argv[3])
    elif len(argv) == 6 and argv[1] == "stamp":
        stamp(argv[2], argv[3], int(argv[4]), tuple(int(v) for v in argv[5].split(".")))
    elif len(argv) == 5 and argv[1] == "retag":
        retag(argv[2], argv[3], argv[4])
    elif len(argv) >= 4 and argv[1] == "merge":
        merge(argv[2], argv[3:])
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
