"""Pack DOOM.DAT into a logical FAT12 NOR image and deflate it for the AT45.

The AT45 stays in 264-byte pages. The blob uses 256 bytes of each page.
"""
import os
import struct
import sys
import zlib

HERE = os.path.abspath(os.path.dirname(__file__))
PROJ = os.path.abspath(os.path.join(HERE, "..", ".."))
# How many of the hottest blocks to leave out of the raw selection, on the
# theory that the internal flash cache holds them anyway. Measured: it does
# not. Skipping the top 48 gave 618 ms a view against 349 ms with none
# skipped, because the cache only takes 48 of a working set that keeps moving
# as the demo walks the level, and the hottest blocks go on missing. Keep 0.
FCACHE_BLOCKS = 0
HOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "hotblocks.txt")
# Blocks the device was still seen decompressing while playing (see the
# file for how they were measured). They go into the raw set first: the
# hot profile buys the average, these buy the worst case, and a block that
# has to be inflated stalls the view by about 2,2 ms.
MISS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "missblocks.txt")
DOOM = os.path.join(PROJ, "src", "data", "DOOM.DAT")
OUT = os.path.join(PROJ, "build", "doomblob.bin")

# Measured, do not change without measuring again. Decoding a block costs a
# fixed ~676 us (Huffman header and table build) plus ~1.16 us per byte, so
# smaller blocks pay that fixed part more often: 1024 came out at 778 ms a
# view against 652 ms here, even though each miss was cheaper. The internal
# cache holds the same ~98 KiB either way, so halving the block only doubles
# the number of misses. 4096 would amortise the fixed cost better but halves
# the number of cached blocks again. 2048 is where this lands.
BLOCK = 2048
VOL = 0x100000
SAVE_SIZE = 65536
PHYS = 0x100000
# 32 and not 48: the overlay holds blocks the game rewrites (saves, FAT
# writes) and SAVE_SIZE is 65536, which is exactly 32 blocks. The 16 slots
# freed are 32 KiB more room for raw blocks, which lifts the measured
# coverage from 83 to 93 percent. Do not go below 32 -- a save would no
# longer fit.
OV_SLOTS = 65536 // BLOCK   # SAVE_SIZE is 65536; the overlay must hold one save
DIR_PHYS = 0x100


def layout(nblocks):
    """Directory, index and overlay all scale with the block count."""
    dir_bytes = (nblocks * 2 + 255) & ~255
    index_phys = DIR_PHYS + dir_bytes
    index_bytes = (nblocks * 4 + 255) & ~255
    payload_phys = index_phys + index_bytes
    ov_phys = (PHYS - OV_SLOTS * BLOCK) & ~0xFFF
    return dir_bytes, index_phys, payload_phys, ov_phys


def set12(fat, cluster, value):
    o = cluster + (cluster >> 1)
    if cluster & 1:
        fat[o] = (fat[o] & 0x0F) | ((value & 0xF) << 4)
        fat[o + 1] = (value >> 4) & 0xFF
    else:
        fat[o] = value & 0xFF
        fat[o + 1] = (fat[o + 1] & 0xF0) | ((value >> 8) & 0x0F)


def get12(fat, cluster):
    o = cluster + (cluster >> 1)
    e = fat[o] | (fat[o + 1] << 8)
    return (e >> 4) if cluster & 1 else (e & 0xFFF)


def build_logical(doom):
    clusters = (len(doom) + 4095) // 4096
    save_clusters = SAVE_SIZE // 4096
    nclus = clusters + save_clusters
    if (nclus + 2) * 3 // 2 > 1024 or nclus >= 4085:
        raise SystemExit("FAT12 too small for this DOOM.DAT")
    datasec = 8
    total = datasec + nclus * 8
    logical = VOL + total * 512
    if logical % BLOCK:
        raise SystemExit("logical size is not a block multiple")
    img = bytearray(b"\xFF" * logical)
    v = VOL
    img[v:v + 3] = b"\xEB\x3C\x90"
    img[v + 3:v + 11] = b"CBDOOM  "
    struct.pack_into("<HBHBHHBHHHII", img, v + 11,
                     512, 8, 1, 2, 48, 0, 0xF8, 2, 32, 2, 0, total)
    fat = bytearray(1024)
    set12(fat, 0, 0xFF8)
    set12(fat, 1, 0xFFF)
    first_save = 2 + clusters
    for c in range(2, 2 + clusters):
        set12(fat, c, 0xFFF if c == 1 + clusters else c + 1)
    for c in range(first_save, first_save + save_clusters):
        set12(fat, c, 0xFFF if c == first_save + save_clusters - 1 else c + 1)
    img[v + 512:v + 512 + 1024] = fat
    img[v + 512 + 1024:v + 512 + 2048] = fat
    def ent(name, cluster, size):
        e = bytearray(32)
        e[0:11] = name
        e[11] = 0x20
        struct.pack_into("<H", e, 26, cluster)
        struct.pack_into("<I", e, 28, size)
        return e
    root = v + 5 * 512
    img[root:root + 32] = ent(b"DOOM    DAT", 2, len(doom))
    img[root + 32:root + 64] = ent(b"SAVE    DAT", first_save, SAVE_SIZE)
    data = v + datasec * 512
    img[data:data + len(doom)] = doom
    # chain check, same rule as fat_open
    c = 2
    for _ in range(clusters):
        c = get12(fat, c)
    if c < 0xFF8:
        raise SystemExit("DOOM chain does not end")
    c = first_save
    for _ in range(save_clusters):
        c = get12(fat, c)
    if c < 0xFF8:
        raise SystemExit("SAVE chain does not end")
    if data & 0xFFF:
        raise SystemExit("cluster 2 is not 4K aligned")
    return img, nclus


def main():
    with open(DOOM, "rb") as f:
        doom = f.read()
    if doom[:8] != b"DMCDOOM\x00" and doom[:7] != b"DMCDOOM":
        # magic is 8 bytes; accept the leading text either way and let the device check it
        if not doom.startswith(b"DMCDOOM"):
            raise SystemExit("DOOM.DAT magic missing")
    img, nclus = build_logical(doom)
    nblocks = len(img) // BLOCK
    chunks = []
    raw_n = 0
    for i in range(nblocks):
        block = bytes(img[i * BLOCK:(i + 1) * BLOCK])
        cobj = zlib.compressobj(level=9, wbits=-15)
        comp = cobj.compress(block) + cobj.flush()
        if len(comp) >= BLOCK:
            chunks.append(b"\x00\x00" + block)
            raw_n += 1
        else:
            back = zlib.decompress(comp, wbits=-15)
            if back != block:
                raise SystemExit("roundtrip failed at block %d" % i)
            chunks.append(struct.pack("<H", len(comp)) + comp)
    # The device reads only a small part of the image: 225 of 1526 blocks over
    # boot, level load and a minute of play. Those are stored RAW, because a
    # raw block costs an SPI read and no inflate at all -- and with no inflate
    # there is no per-block header cost either, which is what used to make
    # small blocks a loss. Whatever room is left then goes to keeping real
    # compressed data for the blocks nearest the read set, and only what still
    # does not fit becomes a placeholder.
    DIR_BYTES, INDEX_PHYS, payload_phys, OV_PHYS = layout(nblocks)
    hits = {}
    try:
        for line in open(HOT, encoding="utf-8"):
            if line.strip() and not line.startswith("#"):
                b, h = line.split()
                hits[int(b)] = int(h)
    except OSError:
        pass
    missing = []
    try:
        for line in open(MISS, encoding="utf-8"):
            if line.strip() and not line.startswith("#"):
                b, c = line.split()
                missing.append((int(b), int(c)))
    except OSError:
        pass
    missing.sort(key=lambda t: -t[1])
    scale = 2048 // BLOCK if BLOCK <= 2048 else 1
    read = set()
    for b in hits:
        for k in range(scale):
            if b * scale + k < nblocks:
                read.add(b * scale + k)
    miss_order = []
    for b, _ in missing:
        for k in range(scale):
            i = b * scale + k
            if i < nblocks and i not in read:
                read.add(i)
                miss_order.append(i)
    budget = OV_PHYS - payload_phys
    used = sum(len(c) for c in chunks)
    # NO placeholders. Every block keeps its real data; the leftover room buys
    # raw storage for the measured read set, best hits per byte given up. A
    # 512 byte blob with 1389 placeholder blocks was tried and the game came
    # out flickering and broken as soon as the player left the profiled path.
    rest = sorted(read - set(miss_order),
                  key=lambda i: -hits.get(i // scale, 0) / max(1, (BLOCK + 2) - len(chunks[i])))
    order = miss_order + rest
    raw, covered = [], 0
    for i in order:
        cost = (BLOCK + 2) - len(chunks[i])
        if cost <= 0 or used + cost > budget:
            continue
        used += cost
        raw.append(i)
        covered += hits.get(i // scale, 0)
    kept = nblocks - len(raw)
    total = sum(hits.values())
    print("raw %d of %d blocks, no filler, covers %d/%d requests (%.0f%%), %d B free"
          % (len(raw), nblocks, covered, total, 100.0 * covered / total if total else 0, budget - used))
    for i in raw:
        chunks[i] = b"\x00\x00" + bytes(img[i * BLOCK:(i + 1) * BLOCK])
    raw_n = len(raw)
    print("raw %d, really compressed %d, filler %d of %d blocks; %d B free"
          % (len(raw), kept, nblocks - len(raw) - kept, nblocks, budget - used))
    payload = b"".join(chunks)
    if payload_phys + len(payload) > OV_PHYS:
        raise SystemExit(
            "payload %d does not fit under 0x%X (free %d)"
            % (len(payload), OV_PHYS, OV_PHYS - payload_phys)
        )
    blob = bytearray(b"\xFF" * (payload_phys + len(payload)))
    # directory stays 0x00: slot 0 means "use the compressed block"
    blob[DIR_PHYS:DIR_PHYS + DIR_BYTES] = b"\x00" * DIR_BYTES
    off = payload_phys
    index = bytearray()
    for ch in chunks:
        index += struct.pack("<I", off)
        blob[off:off + len(ch)] = ch
        off += len(ch)
    blob[INDEX_PHYS:INDEX_PHYS + len(index)] = index
    hdr = struct.pack(
        "<8s11I",
        b"CBDOOM01",
        len(img),
        BLOCK,
        nblocks,
        INDEX_PHYS,
        payload_phys,
        DIR_PHYS,
        DIR_BYTES,
        OV_PHYS,
        OV_SLOTS,
        BLOCK,
        0,
    )
    crc = zlib.crc32(hdr[:48]) & 0xFFFFFFFF
    hdr = hdr[:48] + struct.pack("<I", crc)
    blob[0:len(hdr)] = hdr
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as f:
        f.write(blob)
    print(
        "logical %d blocks %d clusters %d payload %d raw %d blob %d -> %s"
        % (len(img), nblocks, nclus, len(payload), raw_n, len(blob), OUT)
    )


if __name__ == "__main__":
    sys.exit(main() or 0)
