/*
 * Unpacks a DFSee compressed image (.imz), the format of the Raw Thrills
 * restore discs, into a sparse raw image. No root, no DFSee.
 *
 *   gcc -O2 -o dfsee-imz tools/dfsee-imz.c -lz
 *   dfsee-imz part0.imz part0.img
 *
 * The file is a 512-byte text header, "Tpack#", a u16 block size, then one
 * record per block: u16 type, u16 size, u32 CRC32 of the unpacked block.
 *   0x001c  LZW (MSB first, 9 to 12 bits), size bytes follow
 *   0x0010  stored, size bytes follow
 *   0xfcNN  a block filled with the byte NN, no data
 *   0xeefc  a block DFSee skipped (free space), no data
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zlib.h>

static int lzw(const uint8_t *in, size_t inLen, uint8_t *out, size_t outLen, int early)
{
    static uint16_t prefix[4096];
    static uint8_t suffix[4096], stack[4097];
    uint32_t bits = 0;
    int have = 0, width = 9, next = 258, prev = -1, first = 0;
    size_t pos = 0, done = 0;

    while (done < outLen)
    {
        while (have < width)
        {
            if (pos >= inLen)
                return -1;
            bits = (bits << 8) | in[pos++];
            have += 8;
        }
        int code = (bits >> (have - width)) & ((1 << width) - 1);
        have -= width;
        if (code == 256)
        {
            width = 9;
            next = 258;
            prev = -1;
            continue;
        }
        if (code == 257)
            break;
        int sp = 0, c = code;
        if (prev < 0 ? c > 255 : c > next)
            return -1;
        if (c == next)
        {
            stack[sp++] = first;
            c = prev;
        }
        while (c > 255)
        {
            stack[sp++] = suffix[c];
            c = prefix[c];
        }
        first = c;
        stack[sp++] = c;
        while (sp && done < outLen)
            out[done++] = stack[--sp];
        if (prev >= 0 && next < 4096)
        {
            prefix[next] = prev;
            suffix[next++] = first;
        }
        prev = code;
        if (next + early >= (1 << width) && width < 12)
            width++;
    }
    return done == outLen ? 0 : -1;
}

int main(int argc, char **argv)
{
    uint8_t head[0x208], rec[8], in[65536], out[65536];
    FILE *f = argc == 3 ? fopen(argv[1], "rb") : NULL;
    FILE *o = f ? fopen(argv[2], "wb") : NULL;

    if (!o)
    {
        fprintf(stderr, "usage: dfsee-imz <in.imz> <out.img>\n");
        return 2;
    }
    if (fread(head, 1, sizeof(head), f) != sizeof(head) || memcmp(head + 0x200, "Tpack#", 6))
    {
        fprintf(stderr, "not a DFSee compressed image\n");
        return 1;
    }
    size_t block = head[0x206] | head[0x207] << 8;
    uint64_t total = (uint64_t)(head[0x1cc] | head[0x1cd] << 8 | head[0x1ce] << 16 | (uint32_t)head[0x1cf] << 24) * 512;
    uint64_t n = 0, bad = 0;

    for (; n * block < total && fread(rec, 1, 8, f) == 8; n++)
    {
        unsigned type = rec[0] | rec[1] << 8, size = rec[2] | rec[3] << 8;
        uint32_t crc = rec[4] | rec[5] << 8 | rec[6] << 16 | (uint32_t)rec[7] << 24;
        size_t want = total - n * block < block ? total - n * block : block;
        int fill = (type >> 8) == 0xfc;

        if (type == 0xeefc || type == 0xfc00)
            continue;
        if (!fill && fread(in, 1, size, f) != size)
            break;
        if (fill)
            memset(out, type & 0xff, want);
        else if (type == 0x10)
            memcpy(out, in, want = size);
        else if (type != 0x1c)
        {
            fprintf(stderr, "block %llu: unknown type %#x\n", (unsigned long long)n, type);
            return 1;
        }
        else if ((lzw(in, size, out, want, 0) || crc32(0, out, want) != crc) &&
                 (lzw(in, size, out, want, 1) || crc32(0, out, want) != crc))
        {
            bad++;
            continue;
        }
        if (crc32(0, out, want) != crc)
            bad++;
        fseeko(o, n * block, SEEK_SET);
        fwrite(out, 1, want, o);
    }
    fflush(o);
    if (ferror(o) || ftruncate(fileno(o), total) || fclose(o))
    {
        perror(argv[2]);
        return 1;
    }
    printf("%llu blocks, %llu of %llu MiB, %llu bad\n", (unsigned long long)n,
           (unsigned long long)(n * block >> 20), (unsigned long long)(total >> 20), (unsigned long long)bad);
    return bad || n * block < total;
}
