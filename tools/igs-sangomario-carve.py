#!/usr/bin/env python3
"""Carve SangoMario (IGS E2100, 2011, never dumped) out of Westtrip MD018CN.

Westtrip MD018CN (e2200_westtrip_md018cn.chd) was imaged over an older ext3
filesystem from a build machine: 4 KiB blocks, starting at disk sector
771120, mostly past the disk's end. What is left of it lies in p3's free
space: kernel sources and two copies of SangoMario's directory. The inode
tables are gone, so each file is followed from its first block: 12 direct
blocks, then the indirect block (and the double indirect after the last block
it maps), as ext2 lays them out.

- the executable: the ELF header whose section table ends at 3018324 bytes;
- the action banks (ACT_ZL3D) and sounds (RIFF WAVE): headers found under
  the FPGA asset cipher, followed to FILE_END / the RIFF size, written as
  they were on the disk (encrypted, whole 16-byte blocks);
- the font and asic36.bin (another game's board firmware, read and not
  used): right after the system directory's block;
- names: copy A's sound directory lists its 120 WAVs in creation order, the
  order its files were written in; copy B holds the same files sorted
  without regard to case (ls's order). Their duplicates tie the two orders.
  The banks are named by their contents and the game's strings.

Lost: Loading.rom, Award1..12.rom (the loader stands TestMark.rom in for
them), 37 sounds (BGM_01 .. WinAwardVoice_09), two banks whose maps were
overwritten.

The board's firmware is embedded in the executable (0x082a2020, 512 KiB):
  tools/igs036-firmware.py --elf <out>/SangoMario --at 0x082a2020 --size 0x80000
      --ref <decrypted asic36.bin> --ref <Ocean Party's roms/oceanparty_eprom.bin>
      <out>/roms/sangomario_eprom.bin
with the decrypted asic36.bin from
  tools/igs036-firmware.py --body <out>/asic36.bin --no-fpga --ref <the same> asic.bin

usage: igs-sangomario-carve.py <e2200_westtrip_md018cn.chd | raw image> <out dir>
(a CHD is extracted with chdman to <out dir>/../westtrip.img first)
"""

import collections
import hashlib
import mmap
import os
import struct
import subprocess
import sys

BASE = 771120 * 512  # the old filesystem
BLOCK = 4096
ELF_SIZE, ELF_SHA1 = 3018324, "f27b2351c09bc15a1cc2766814a32077022142b4"
ASIC_SHA1 = "edfaf28e3ab71b4fa0e386b92a3310b138457449"
# The asset cipher (as upstream igs-loader writes it): XOR the mask, rotate
# the 64-bit halves right by 1 and 3, flip bit 7 in eight bytes, shuffle.
MASK = bytes.fromhex("d6467a35a3f0567e9770edd09d26564e")
PERM = [14, 10, 8, 1, 0, 12, 9, 4, 3, 6, 11, 7, 2, 13, 5, 15]
FLIP = [0, 0x80, 0, 0, 0x80, 0, 0x80, 0x80, 0, 0, 0x80, 0, 0x80, 0x80, 0, 0x80]
M64 = (1 << 64) - 1
# the banks (first block of each copy that survived whole): their names
BANKS = {175136: "Background1", 176891: "Background2", 178248: "Background3", 180662: "Effect",
         192138: "IOTest", 192266: "Jackpot", 205057: "Option", 206944: "SysFont", 207105: "TestMark",
         207122: "UserInterface"}
SOUND_DIR = 213543  # copy A's sound directory
SYSTEM_FILES = 329531  # copy A's system/ChineseFont16.fon, asic36.bin after it


def decrypt(data):
    out = bytearray()
    for at in range(0, len(data) - len(data) % 16, 16):
        c = bytes(a ^ b for a, b in zip(data[at:at + 16], MASK))
        lo = int.from_bytes(c[:8], "little")
        hi = int.from_bytes(c[8:], "little")
        lo = (lo >> 1 | lo << 63) & M64
        hi = (hi >> 3 | hi << 61) & M64
        u = bytes(b ^ f for b, f in zip(lo.to_bytes(8, "little") + hi.to_bytes(8, "little"), FLIP))
        out += bytes(u[PERM[i]] for i in range(16))
    return bytes(out)


class Disk:
    def __init__(self, path):
        self.file = open(path, "rb")
        self.map = mmap.mmap(self.file.fileno(), 0, access=mmap.ACCESS_READ)
        self.blocks = (len(self.map) - BASE) // BLOCK

    def block(self, n):
        return self.map[BASE + n * BLOCK:BASE + (n + 1) * BLOCK] if n < self.blocks else None

    def entries(self, n):
        data = self.block(n)
        return None if data is None else [x for x in struct.unpack("<1024I", data) if x]

    def chain(self, first, count=None):
        """The file's blocks from its first one (count None: all it maps)."""
        want = count or 1 << 30
        blocks = list(range(first, first + min(12, want)))
        if want > 12:
            single = self.entries(first + 12)
            if not single or single[0] != first + 13:
                return None if count else blocks
            blocks += single[:want - 12]
            if want > 12 + 1024 and len(single) == 1024:
                double = self.entries(blocks[-1] + 1)
                if double is None or (double and double[0] != blocks[-1] + 2):
                    return None if count else blocks
                for level1 in double:
                    if len(blocks) >= want:
                        break
                    more = self.entries(level1)
                    if more is None:
                        return None if count else blocks
                    blocks += more[:want - len(blocks)]
        blocks = blocks[:want]
        if (count and len(blocks) < count) or any(b >= self.blocks for b in blocks):
            return None
        return blocks

    def read(self, first, size):
        blocks = self.chain(first, (size + BLOCK - 1) // BLOCK)
        return None if blocks is None else b"".join(self.block(b) for b in blocks)[:size]

    def directory(self, n):
        data, entries, at = self.block(n), [], 0
        while at < BLOCK:
            inode, length, name_length, _ = struct.unpack_from("<IHBB", data, at)
            if length < 8:
                break
            entries.append((inode, data[at + 8:at + 8 + name_length].decode("latin1")))
            at += length
        return entries


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    source, out = sys.argv[1], sys.argv[2]
    if source.endswith(".chd"):
        image = os.path.join(os.path.dirname(os.path.abspath(out)), "westtrip.img")
        if not os.path.exists(image):
            subprocess.run(["chdman", "extracthd", "-i", source, "-o", image], check=True)
        source = image
    disk = Disk(source)
    os.makedirs(os.path.join(out, "action"), exist_ok=True)
    os.makedirs(os.path.join(out, "sound"), exist_ok=True)
    os.makedirs(os.path.join(out, "system"), exist_ok=True)

    # every header: the executable, the banks, the sounds
    elf, waves = None, []
    for n in range(disk.blocks):
        head = disk.map[BASE + n * BLOCK:BASE + n * BLOCK + 64]
        if head[:5] == b"\x7fELF\x01":
            shoff, = struct.unpack_from("<I", head, 32)
            entsize, count = struct.unpack_from("<HH", head, 46)
            if shoff + entsize * count == ELF_SIZE:
                elf = n
            continue
        plain = decrypt(head[:16])
        if plain[:4] == b"RIFF" and plain[8:12] == b"WAVE":
            waves.append((n, struct.unpack_from("<I", plain, 4)[0] + 8))

    data = disk.read(elf, ELF_SIZE)
    assert hashlib.sha1(data).hexdigest() == ELF_SHA1, "SangoMario not found whole"
    with open(os.path.join(out, "SangoMario"), "wb") as f:
        f.write(data)
    os.chmod(os.path.join(out, "SangoMario"), 0o755)

    for first, name in BANKS.items():
        blocks = disk.chain(first)
        raw = b"".join(disk.block(b) for b in blocks)
        plain, at = decrypt(raw), 12
        while at + 12 <= len(plain):
            tag, size = plain[at:at + 8], struct.unpack_from("<I", plain, at + 8)[0]
            at += 12 + (0 if tag == b"FILE_END" else size)
            if tag == b"FILE_END":
                break
        else:
            sys.exit(f"{name}: no FILE_END")
        with open(os.path.join(out, "action", name + ".rom"), "wb") as f:
            f.write(raw[:(at + 15) // 16 * 16])

    # the sounds: whole ones, deduplicated, then in runs of adjacent files
    files, seen = [], {}
    for first, size in waves:
        stored = (size + 15) // 16 * 16
        raw = disk.read(first, stored)
        if raw is None:
            files.append(dict(first=first, raw=None, last=None, copy=None))
            continue
        digest = hashlib.sha1(raw).hexdigest()
        blocks = disk.chain(first, (stored + BLOCK - 1) // BLOCK)
        files.append(dict(first=first, raw=raw, last=blocks[-1], copy=seen.get(digest)))
        seen.setdefault(digest, first)
    inode_order = [name for _, name in sorted(disk.directory(SOUND_DIR))[2:]]
    assert len(inode_order) == 120
    sorted_order = sorted(inode_order, key=str.lower)
    runs, run = [], []
    for f in files:
        if run and (run[-1]["last"] is None or f["first"] > run[-1]["last"] + 2):
            runs.append(run)
            run = []
        run.append(f)
    runs.append(run)
    # copy A: its first run from the first name, the next (one broken file)
    # and the one after it go on from there, the last run ends with the last
    # name (the system directory, the next inode, follows it); copy B (the
    # last run) from the first sorted name
    names = {}
    split = next(i for i, r in enumerate(runs) if any(f["copy"] is not None for f in r))
    copy_a, copy_b = runs[:split], [f for r in runs[split:] for f in r]
    at = 0
    for r in copy_a[:-1]:
        for k, f in enumerate(r):
            names[f["first"]] = inode_order[at + k]
        at += len(r)
    for k, f in enumerate(copy_a[-1]):
        names[f["first"]] = inode_order[120 - len(copy_a[-1]) + k]
    for k, f in enumerate(copy_b):
        names[f["first"]] = sorted_order[k]
    for f in files:
        if f["copy"] is not None:
            assert names[f["first"]] == names[f["copy"]], "the two orders disagree"
    written = set()
    for f in files:
        if f["raw"] is not None and f["copy"] is None:
            with open(os.path.join(out, "sound", names[f["first"]]), "wb") as w:
                w.write(f["raw"])
            written.add(names[f["first"]])

    # the font (its size from its glyphs), asic36.bin right after it
    big = b"".join(disk.block(b) for b in disk.chain(SYSTEM_FILES))
    count, = struct.unpack_from("<I", big, 0)
    at = 4
    for _ in range(count):
        at += 4 + big[at + 2] * big[at + 3]
    font_size = at + 1032
    font = disk.read(SYSTEM_FILES, font_size)
    with open(os.path.join(out, "system", "ChineseFont16.fon"), "wb") as f:
        f.write(font)
    font_last = disk.chain(SYSTEM_FILES, (font_size + BLOCK - 1) // BLOCK)[-1]
    asic = disk.read(font_last + 1, 0x80000)
    assert hashlib.sha1(asic).hexdigest() == ASIC_SHA1, "asic36.bin not found whole"
    with open(os.path.join(out, "asic36.bin"), "wb") as f:
        f.write(asic)

    lost = [n for n in inode_order if n not in written]
    print(f"{out}: SangoMario, asic36.bin, the font, {len(BANKS)} banks, {len(written)} sounds "
          f"({len(lost)} lost: {', '.join(lost)})")


if __name__ == "__main__":
    main()
