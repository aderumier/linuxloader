// The main ELF's own TLS block (local-exec %gs accesses) on Windows.
//
// A Linux i386 executable with a PT_TLS segment reads its thread variables
// at fixed negative offsets from the thread pointer: %gs:-8, or %gs:(%reg)
// with %reg = -8 loaded before (Tank! Tank! Tank!: ~3000 sites, the register
// often a callee-saved one set long before). Windows has no Linux %gs, but
// %fs is the 32-bit TEB, a per-thread block the system switches for us. Its
// segment ends at 0xfff (no negative offsets), so the block lives in a run
// of the TEB's own TLS slots (TlsSlots, %fs:0xe10 + 4 * index), zeroed for
// every new thread: thread-pointer offset o is %fs:(bias + o).
//
// The executable's code is rewritten before it runs (a linear sweep, gcc's
// text holds no data):
//  - %gs:disp: the prefix becomes %fs (0x64), the displacement disp + bias;
//  - %gs:(R): the prefix becomes %fs, and each mov $o, R whose value reaches
//    it (a forward scan until R changes) becomes mov $(bias + o), R.
// A site reached by an offset the scan missed faults once per execution
// (%fs:(o) is past the segment's end): the handler adds the bias to the
// register and the instruction runs again (logged, with a count).
// %gs:0x18, glibc's pointer guard (setjmp mangling), becomes %fs:0x18, the
// TEB's self pointer: a per-thread constant, which mangling only needs.
// The stack guard (%gs:0x14) is redirected separately (ElfLoader).

#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <vector>

#include "../log/log.h"

extern "C"
{
#include "../../minhook/src/hde/hde32.h"
}

namespace GsTls
{
    static uint32_t blockSize;       // the TLS block, aligned: thread pointer - blockSize .. thread pointer
    static const uint8_t *initImage; // .tdata, or null
    static uint32_t initSize;
    static uint32_t bias;            // %fs offset of the thread pointer (0: not set up)
    static DWORD firstSlot, slotCount;

    static const uint32_t TEB_TLS_SLOTS = 0xe10;

    // A run of contiguous TLS slots for the block (TlsAlloc hands the lowest
    // free index: the run is taken from the first ones free), its first
    // index a multiple of step: the block keeps its alignment in the TEB
    // (page-aligned, the slots at 0xe10), as the thread pointer's on Linux
    // (WMMT5DX+'s movaps to a 16-byte aligned %gs:(R) faulted otherwise).
    static bool allocSlots(DWORD count, DWORD step)
    {
        std::vector<DWORD> got;
        for (;;)
        {
            DWORD index = TlsAlloc();
            if (index == TLS_OUT_OF_INDEXES || index >= 64)
            {
                if (index != TLS_OUT_OF_INDEXES)
                    TlsFree(index);
                break;
            }
            got.push_back(index);
            size_t n = got.size();
            if (n >= count && got[n - 1] - got[n - count] == count - 1 && got[n - count] % step == 0)
            {
                firstSlot = got[n - count];
                for (size_t i = 0; i + count < n; i++)
                    TlsFree(got[i]);
                return true;
            }
        }
        for (DWORD index : got)
            TlsFree(index);
        return false;
    }

    void SetMainTls(uint32_t memsz, uint32_t align, const uint8_t *image, uint32_t filesz)
    {
        if (align < 4)
            align = 4;
        blockSize = (memsz + align - 1) & ~(align - 1);
        initImage = image;
        initSize = filesz;
        slotCount = blockSize / 4;
        if (!slotCount || !allocSlots(slotCount, align / 4))
        {
            log_error("TLS: no room in the TEB's TLS slots for the main ELF's %u-byte TLS block", blockSize);
            blockSize = 0;
            return;
        }
        bias = TEB_TLS_SLOTS + 4 * firstSlot + blockSize;
        log_info("TLS: the main ELF's %u-byte TLS block is per thread in TLS slots %lu..%lu (%%fs:0x%x - offset)",
                 blockSize, firstSlot, firstSlot + slotCount - 1, bias);
    }

    // The calling thread's block: the .tdata copied in (the slots start at 0).
    void InitThread(void)
    {
        static thread_local bool done;
        if (done || !bias || !initImage || !initSize)
            return;
        done = true;
        for (DWORD i = 0; i < slotCount && i * 4 < initSize; i++)
        {
            uint32_t word = 0;
            memcpy(&word, initImage + i * 4, initSize - i * 4 < 4 ? initSize - i * 4 : 4);
            TlsSetValue(firstSlot + i, (void *)(uintptr_t)word);
        }
    }

    static bool inBlock(uint32_t offset)
    {
        int32_t o = (int32_t)offset;
        return o < 0 && (uint32_t)-o <= blockSize;
    }

    // The %gs prefix's position in a decoded instruction (hde32 keeps the
    // last segment prefix only), or -1.
    static int gsPrefix(const uint8_t *insn, const hde32s &hs)
    {
        if (!(hs.flags & F_PREFIX_SEG) || hs.p_seg != 0x65)
            return -1;
        for (int i = 0; i < 4; i++)
        {
            if (insn[i] == 0x65)
                return i;
            if (insn[i] != 0x66 && insn[i] != 0xf2 && insn[i] != 0xf3 && insn[i] != 0xf0 && insn[i] != 0x67)
                break;
        }
        return -1;
    }

    // The register a %gs:(R) operand adds (base only, no index), or -1.
    static int baseRegister(const hde32s &hs)
    {
        if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3 || (hs.flags & F_PREFIX_67))
            return -1;
        if (hs.modrm_rm == 4)
        {
            if (hs.sib_index != 4 || (hs.sib_base == 5 && hs.modrm_mod == 0))
                return -1;
            return hs.sib_base;
        }
        if (hs.modrm_rm == 5 && hs.modrm_mod == 0)
            return -1;
        return hs.modrm_rm;
    }

    // Where the displacement of a disp32-only operand is, or -1.
    static int disp32Only(const uint8_t *insn, const hde32s &hs)
    {
        int prefixes = 0;
        while (prefixes < 4 && (insn[prefixes] == 0x65 || insn[prefixes] == 0x66 || insn[prefixes] == 0xf2 ||
                                insn[prefixes] == 0xf3 || insn[prefixes] == 0xf0))
            prefixes++;
        const uint8_t *op = insn + prefixes;
        if (*op >= 0xa0 && *op <= 0xa3)
            return prefixes + 1;
        if (!(hs.flags & F_MODRM) || hs.modrm_mod != 0)
            return -1;
        int modrmAt = prefixes + (*op == 0x0f ? 2 : 1);
        if (hs.modrm_rm == 5)
            return modrmAt + 1;
        if (hs.modrm_rm == 4 && hs.sib_base == 5 && hs.sib_index == 4)
            return modrmAt + 2;
        return -1;
    }

    static int skipPrefixes(const uint8_t *insn)
    {
        int n = 0;
        while (n < 4 && (insn[n] == 0x65 || insn[n] == 0x64 || insn[n] == 0x66 || insn[n] == 0xf2 || insn[n] == 0xf3 ||
                         insn[n] == 0xf0 || insn[n] == 0x2e || insn[n] == 0x3e))
            n++;
        return n;
    }

    // Whether an instruction may change general register r (conservative).
    static bool writes(const uint8_t *insn, const hde32s &hs, int r)
    {
        const uint8_t *p = insn + skipPrefixes(insn);
        uint8_t op = p[0];
        bool rmIsR = (hs.flags & F_MODRM) && hs.modrm_mod == 3 && hs.modrm_rm == r;
        bool regIsR = (hs.flags & F_MODRM) && hs.modrm_reg == r;

        if (op == 0x0f)
        {
            uint8_t op2 = p[1];
            if ((op2 >= 0x40 && op2 <= 0x4f) || op2 == 0xaf || op2 == 0xb6 || op2 == 0xb7 || op2 == 0xbe ||
                op2 == 0xbf || op2 == 0xbc || op2 == 0xbd || op2 == 0x2c || op2 == 0x2d || op2 == 0x50 ||
                op2 == 0xd7 || op2 == 0xc5)
                return regIsR;
            if ((op2 >= 0x90 && op2 <= 0x9f) || op2 == 0x7e || op2 == 0xa4 || op2 == 0xa5 || op2 == 0xac ||
                op2 == 0xad || op2 == 0xab || op2 == 0xb3 || op2 == 0xbb || op2 == 0xba)
                return rmIsR;
            if (op2 == 0xb0 || op2 == 0xb1 || op2 == 0xc0 || op2 == 0xc1)
                return rmIsR || regIsR || r == 0;
            if (op2 >= 0xc8 && op2 <= 0xcf)
                return (op2 & 7) == r;
            if (op2 == 0xa2)
                return r <= 3;
            if (op2 == 0x31)
                return r == 0 || r == 2;
            return false; // SSE/x87 moves and arithmetic, jcc, prefetch...
        }
        if (op == 0xe8 || op == 0x9a || (op == 0xff && (hs.modrm_reg == 2 || hs.modrm_reg == 3)))
            return r <= 2; // a call: eax, ecx, edx are the callee's
        if ((op & 0xf8) == 0x40 || (op & 0xf8) == 0x48 || (op & 0xf8) == 0x58 || (op & 0xf8) == 0xb8)
            return (op & 7) == r; // inc, dec, pop, mov $imm
        if (op >= 0x91 && op <= 0x97)
            return r == 0 || (op & 7) == r; // xchg %eax
        if (op == 0x98 || op == 0x99)
            return r == 0 || r == 2;
        if ((op & 0xfe) == 0xa4 || (op & 0xfe) == 0xa6 || (op & 0xfe) == 0xaa || (op & 0xfe) == 0xac ||
            (op & 0xfe) == 0xae)
            return r == 1 || r == 6 || r == 7 || r == 0; // string ops
        if (op == 0xa0 || op == 0xa1)
            return r == 0;
        if (op == 0xf6 || op == 0xf7)
            return (hs.modrm_reg >= 4) ? (r == 0 || r == 2) : (hs.modrm_reg >= 2 && rmIsR); // mul/div; not/neg
        if (op == 0x69 || op == 0x6b || op == 0x8d)
            return regIsR;
        if (!(hs.flags & F_MODRM))
            return false;
        // ALU r/m forms (00-3f): the direction bit names the destination;
        // cmp (38-3b) and test write nothing.
        if (op < 0x40)
        {
            if ((op & 0xf8) == 0x38)
                return false;
            return (op & 2) ? regIsR : rmIsR;
        }
        switch (op)
        {
        case 0x84: case 0x85:
            return false;
        case 0x86: case 0x87:
            return regIsR || rmIsR;
        case 0x8a: case 0x8b:
            return regIsR;
        case 0x88: case 0x89: case 0xc6: case 0xc7:
            return rmIsR;
        case 0x80: case 0x81: case 0x83:
            return rmIsR && hs.modrm_reg != 7;
        case 0xc0: case 0xc1: case 0xd0: case 0xd1: case 0xd2: case 0xd3: case 0xfe: case 0xff:
            return rmIsR;
        }
        return rmIsR;
    }

    static bool endsFlow(const uint8_t *insn, const hde32s &hs)
    {
        uint8_t op = insn[skipPrefixes(insn)];
        return op == 0xc3 || op == 0xc2 || op == 0xe9 || op == 0xeb || op == 0xcc || op == 0xf4 ||
               (op == 0xff && (hs.modrm_reg == 4 || hs.modrm_reg == 5));
    }

    void ScanText(uint8_t *code, size_t size)
    {
        if (!bias)
            return;
        struct Insn
        {
            uint32_t at;
            uint8_t len;
        };
        std::vector<Insn> insns;
        insns.reserve(size / 3);
        for (size_t at = 0; at < size;)
        {
            hde32s hs;
            unsigned len = hde32_disasm(code + at, &hs);
            if (!len || (hs.flags & F_ERROR) || at + len > size)
                len = 1;
            insns.push_back({(uint32_t)at, (uint8_t)len});
            at += len;
        }

        DWORD old;
        VirtualProtect(code, size, PAGE_EXECUTE_READWRITE, &old);
        size_t direct = 0, viaRegister = 0, movs = 0, skipped = 0;
        std::vector<uint8_t> siteRegister(insns.size(), 0xff);
        for (size_t i = 0; i < insns.size(); i++)
        {
            uint8_t *insn = code + insns[i].at;
            hde32s hs;
            hde32_disasm(insn, &hs);
            int prefix = gsPrefix(insn, hs);
            if (prefix < 0)
                continue;
            int dispAt = disp32Only(insn, hs);
            if (dispAt >= 0)
            {
                uint32_t disp;
                memcpy(&disp, insn + dispAt, 4);
                if (inBlock(disp))
                {
                    disp += bias;
                    memcpy(insn + dispAt, &disp, 4);
                    insn[prefix] = 0x64;
                    direct++;
                }
                else if (disp >= 0x18 && disp < 0x1c)
                {
                    insn[prefix] = 0x64; // the pointer guard: the TEB's self pointer
                    direct++;
                }
                else
                    skipped++;
                continue;
            }
            int r = baseRegister(hs);
            if (r < 0 || r == 4)
            {
                skipped++;
                continue;
            }
            insn[prefix] = 0x64;
            siteRegister[i] = (uint8_t)r;
            viaRegister++;
        }

        // The offsets loaded for those sites.
        for (size_t i = 0; i < insns.size(); i++)
        {
            uint8_t *insn = code + insns[i].at;
            int r;
            uint8_t *immAt;
            if ((insn[0] & 0xf8) == 0xb8 && insns[i].len == 5)
                r = insn[0] & 7, immAt = insn + 1;
            else if (insn[0] == 0xc7 && (insn[1] & 0xf8) == 0xc0 && insns[i].len == 6)
                r = insn[1] & 7, immAt = insn + 2;
            else
                continue;
            uint32_t imm;
            memcpy(&imm, immAt, 4);
            if (!inBlock(imm))
                continue;
            for (size_t j = i + 1; j < insns.size() && j < i + 200; j++)
            {
                if (siteRegister[j] == r)
                {
                    imm += bias;
                    memcpy(immAt, &imm, 4);
                    movs++;
                    break;
                }
                uint8_t *next = code + insns[j].at;
                hde32s hs;
                hde32_disasm(next, &hs);
                if (writes(next, hs, r) || endsFlow(next, hs))
                    break;
            }
        }
        VirtualProtect(code, size, old, &old);
        FlushInstructionCache(GetCurrentProcess(), code, size);
        if (direct || viaRegister || skipped)
            log_info("TLS: %zu direct and %zu register %%gs sites now %%fs, %zu offsets rebased, %zu left", direct,
                 viaRegister, movs, skipped);
    }

    // A rewritten %fs:(R) site reached with R still a raw offset (a path the
    // scan missed): rebase R, run it again.
    bool HandleFault(CONTEXT *ctx)
    {
        if (!bias)
            return false;
        uint8_t *insn = (uint8_t *)(uintptr_t)ctx->Eip;
        if (IsBadReadPtr(insn, 16))
            return false;
        hde32s hs;
        hde32_disasm(insn, &hs);
        if (!(hs.flags & F_PREFIX_SEG) || hs.p_seg != 0x64)
            return false;
        static DWORD CONTEXT::*const regs[8] = {&CONTEXT::Eax, &CONTEXT::Ecx, &CONTEXT::Edx, &CONTEXT::Ebx,
                                                &CONTEXT::Esp, &CONTEXT::Ebp, &CONTEXT::Esi, &CONTEXT::Edi};
        int r = baseRegister(hs);
        if (r < 0 || r == 4 || !inBlock(ctx->*regs[r]))
            return false;
        ctx->*regs[r] += bias;

        static LONG count;
        LONG n = InterlockedIncrement(&count);
        if (n <= 8 || (n & (n - 1)) == 0)
            log_warn("TLS: %%fs site %p reached with a raw offset in reg %d (%ld times so far)", insn, r, n);
        return true;
    }
} // namespace GsTls
