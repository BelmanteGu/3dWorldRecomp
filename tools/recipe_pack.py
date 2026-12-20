#!/usr/bin/env python3
"""Pipeline recipe packs (runtime/src/gfx/vulkan/pipeline_recipe.cpp, format WWVKPR02) recorded on one GPU, for another.

usage: recipe_pack.py info PACK
       recipe_pack.py merge OUT PACK [PACK...]     every pipeline of packs recorded on the same GPU; the first that has one wins
       recipe_pack.py retag OUT PACK REFERENCE     PACK with the GPU fingerprint of REFERENCE. Refused unless the pipelines
                                                   both have are described alike (the packs come from your game: keep them local)
"""
import struct
import sys
import zlib


def parse(path):
    d = open(path, "rb").read()
    if d[:8] != b"WWVKPR02" or struct.unpack_from("<I", d, 60)[0] != zlib.crc32(d[64:]):
        sys.exit("%s: not a recipe pack, or damaged" % path)
    count, raw = struct.unpack_from("<I", d, 56)[0], zlib.decompress(d[68:])
    at, shaders = 4, []
    for _ in range(struct.unpack_from("<I", raw, 0)[0]):
        n = struct.unpack_from("<I", raw, at)[0] * 4
        shaders.append(raw[at + 4:at + 4 + n])
        at += 4 + n
    records = {}
    for _ in range(count):
        n = struct.unpack_from("<I", raw, at)[0]
        r = raw[at + 4:at + 4 + n]
        at += 4 + n
        k = struct.unpack_from("<I", r, 0)[0]
        records[r[4:4 + k * 4]] = r[4 + k * 4:]  # every field is a 32-bit word, the bytes of the key too
    if at != len(raw):
        sys.exit("%s: trailing bytes" % path)
    return d, shaders, records


def split(record):
    """The shader numbers of a record (recipe_fields: the uniform flag, then a number and the bindings per stage), the rest"""
    numbers, rest, at = [], record[:4], 4
    for _ in range(2):
        number, bindings = struct.unpack_from("<2I", record, at)
        numbers.append(number)
        rest += record[at + 4:at + 8 + bindings * 16]
        at += 8 + bindings * 16
    return numbers, rest + record[at:]


def join(record, numbers):
    """split() undone, with other shader numbers"""
    out, at = record[:4], 4
    for number in numbers:
        bindings = struct.unpack_from("<I", record, at + 4)[0]
        out += struct.pack("<I", number) + record[at + 4:at + 8 + bindings * 16]
        at += 8 + bindings * 16
    return out + record[at:]


def merge(out, paths):
    gpu, table, numbers, body, seen = None, [], {}, [], set()
    for path in paths:
        d, shaders, records = parse(path)
        gpu = gpu or d[8:56]
        if d[8:56] != gpu:
            sys.exit("%s: recorded on another GPU" % path)
        new = 0
        for key, record in records.items():
            if key in seen:
                continue
            seen.add(key)
            new += 1
            mine = []
            for n in split(record)[0]:
                if shaders[n] not in numbers:
                    numbers[shaders[n]] = len(table)
                    table.append(shaders[n])
                mine.append(numbers[shaders[n]])
            whole = struct.pack("<I", len(key) // 4) + key + join(record, mine)
            body.append(struct.pack("<I", len(whole)) + whole)
        print("%s: %d pipelines (%d new)" % (path, len(records), new))
    raw = struct.pack("<I", len(table)) + b"".join(struct.pack("<I", len(x) // 4) + x for x in table) + b"".join(body)
    rest = struct.pack("<I", len(raw)) + zlib.compress(raw, 6)
    open(out, "wb").write(b"WWVKPR02" + gpu + struct.pack("<2I", len(body), zlib.crc32(rest)) + rest)
    print("%s: %d pipelines, %d shaders" % (out, len(body), len(table)))


def main(argv):
    if len(argv) == 3 and argv[1] == "info":
        d, shaders, records = parse(argv[2])
        print("%s: %d pipelines, %d shaders, GPU %s" % (argv[2], len(records), len(shaders), d[8:56].hex()))
    elif len(argv) >= 4 and argv[1] == "merge":
        merge(argv[2], argv[3:])
    elif len(argv) == 5 and argv[1] == "retag":
        d, shaders, records = parse(argv[3])
        ref, ref_shaders, ref_records = parse(argv[4])
        common = [k for k in records if k in ref_records]
        unlike = other = 0
        for k in common:
            # the shader numbers count within each pack: the shaders themselves must be the same, and all the rest
            (ia, resta), (ib, restb) = split(records[k]), split(ref_records[k])
            unlike += resta != restb
            other += resta == restb and any(shaders[x] != ref_shaders[y] for x, y in zip(ia, ib))
        # a recipe with another shader is thrown away by the game when its draw comes (take_warm_pipeline): no harm in a few
        print("%d pipelines, %d in common with the reference, %d with another state, %d with another shader" % (len(records), len(common), unlike, other))
        if len(common) < 100 or unlike or other * 100 > len(common):
            sys.exit("not retagged")
        open(argv[2], "wb").write(d[:8] + ref[8:56] + d[56:])
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
