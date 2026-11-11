// Linux libraries the games link that a Windows host lacks, answered from
// the loader itself.
//
// FreeType (libfreetype.so.6): the loader's own static copy (SDL3_ttf's).
// Its API is the same on both sides on 32-bit x86 (cdecl, FT_Long 32 bits,
// the same public structures since FreeType 2.0): Ogre's font manager
// (the IGS Ogre games: Percussion Master 3, Power Truck, Speed Rider 2)
// reads FT_FaceRec and FT_GlyphSlotRec itself.
//
// libstdc++: the loader's copy (ll-deps) is GLIBCXX_3.4.7; MuziBox calls
// GLIBCXX_3.4.10's std::hash<std::string>::operator() (its hash table).
//
// The drand48 family (Speed Driver 2), missing from the C library's bridge.
//
// libpci (libpci.so.3): an empty bus. Fish Hunter SKL 2 lists the PCI
// devices of a few classes for a hardware fingerprint (any host's, on
// Linux); its libpci reads /sys/bus/pci, missing here, and its error stops
// the game.

#if defined(_WIN32) || defined(__MINGW32__)

#include "symbolResolver.hpp"
#include "hostLibsBridge.hpp"

#include <cstdlib>
#include <cstring>

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))

extern "C"
{
    // (FreeType's prototypes: handles and structures as pointers)
    int FT_Init_FreeType(void **library);
    int FT_Done_FreeType(void *library);
    int FT_New_Face(void *library, const char *path, long index, void **face);
    int FT_New_Memory_Face(void *library, const void *data, long size, long index, void **face);
    int FT_Done_Face(void *face);
    int FT_Set_Char_Size(void *face, long width, long height, unsigned int hres, unsigned int vres);
    int FT_Set_Pixel_Sizes(void *face, unsigned int width, unsigned int height);
    int FT_Load_Char(void *face, unsigned long code, int flags);
    int FT_Load_Glyph(void *face, unsigned int index, int flags);
    int FT_Render_Glyph(void *slot, int mode);
    unsigned int FT_Get_Char_Index(void *face, unsigned long code);
    int FT_Select_Charmap(void *face, int encoding);
    void FT_Set_Transform(void *face, void *matrix, void *delta);

    // (igs/igsAudio2.c: SDL 1.2's audio spec as a pointer)
    int SDL_OpenAudio2(void *desired, void *obtained);
    void SDL_PauseAudio2(int pause);
    void SDL_LockAudio2(void);
    void SDL_UnlockAudio2(void);
    void SDL_CloseAudio2(void);
    void SDL_MixAudio2(unsigned char *dst, const unsigned char *src, unsigned int len, int volume);
}

namespace
{
    // libstdc++'s _Hash_bytes for a 32-bit size_t (MurmurHash2), with
    // std::hash's seed: the same values as on Linux.
    size_t hashBytes(const unsigned char *data, size_t length, size_t seed)
    {
        const size_t m = 0x5bd1e995;
        size_t hash = seed ^ length;
        while (length >= 4)
        {
            size_t k;
            memcpy(&k, data, 4);
            k *= m;
            k ^= k >> 24;
            k *= m;
            hash *= m;
            hash ^= k;
            data += 4;
            length -= 4;
        }
        switch (length)
        {
        case 3:
            hash ^= static_cast<size_t>(data[2]) << 16;
            // fall through
        case 2:
            hash ^= static_cast<size_t>(data[1]) << 8;
            // fall through
        case 1:
            hash ^= data[0];
            hash *= m;
        }
        hash ^= hash >> 13;
        hash *= m;
        hash ^= hash >> 15;
        return hash;
    }

    // std::hash<std::string>::operator()(std::string) const: the string by
    // value, so by an invisible reference (i386): the old ABI's string, a
    // pointer to its characters, its length 12 bytes before them.
    size_t stringHash(const void *self, const char *const *string)
    {
        (void)self;
        const char *characters = *string;
        size_t length = *reinterpret_cast<const size_t *>(characters - 12);
        return hashBytes(reinterpret_cast<const unsigned char *>(characters), length, 0xc70f6907);
    }

    // POSIX's 48-bit linear congruential generator.
    unsigned short rand48State[3] = {0x330e, 0, 0};
    unsigned short rand48Multiplier[3] = {0xe66d, 0xdeec, 0x0005};
    unsigned short rand48Addend = 0xb;

    unsigned long long rand48Next(unsigned short state[3])
    {
        unsigned long long x = state[0] | (unsigned long long)state[1] << 16 | (unsigned long long)state[2] << 32;
        unsigned long long a = rand48Multiplier[0] | (unsigned long long)rand48Multiplier[1] << 16 |
                               (unsigned long long)rand48Multiplier[2] << 32;
        x = (a * x + rand48Addend) & 0xffffffffffffULL;
        state[0] = (unsigned short)x;
        state[1] = (unsigned short)(x >> 16);
        state[2] = (unsigned short)(x >> 32);
        return x;
    }

    double erand48(unsigned short state[3])
    {
        return (double)rand48Next(state) / 281474976710656.0;
    }

    double drand48(void)
    {
        return erand48(rand48State);
    }

    long nrand48(unsigned short state[3])
    {
        return (long)(rand48Next(state) >> 17);
    }

    long lrand48(void)
    {
        return nrand48(rand48State);
    }

    long jrand48(unsigned short state[3])
    {
        return (long)(int)(rand48Next(state) >> 16);
    }

    long mrand48(void)
    {
        return jrand48(rand48State);
    }

    void srand48(long seed)
    {
        rand48State[0] = 0x330e;
        rand48State[1] = (unsigned short)seed;
        rand48State[2] = (unsigned short)((unsigned long)seed >> 16);
        rand48Multiplier[0] = 0xe66d;
        rand48Multiplier[1] = 0xdeec;
        rand48Multiplier[2] = 0x0005;
        rand48Addend = 0xb;
    }

    unsigned short *seed48(unsigned short seed[3])
    {
        static unsigned short previous[3];
        memcpy(previous, rand48State, sizeof(previous));
        memcpy(rand48State, seed, sizeof(rand48State));
        rand48Multiplier[0] = 0xe66d;
        rand48Multiplier[1] = 0xdeec;
        rand48Multiplier[2] = 0x0005;
        rand48Addend = 0xb;
        return previous;
    }

    // struct pci_access: the scan's device list at +0x2c (libpci 3.x); the
    // rest the library's own, never read by the games.
    const size_t PCI_ACCESS_SIZE = 0x100;
    const size_t PCI_ACCESS_DEVICES = 0x2c;

    void *pciAlloc(void)
    {
        return calloc(1, PCI_ACCESS_SIZE);
    }

    void pciInit(void *access)
    {
        (void)access;
    }

    void pciScanBus(void *access)
    {
        if (access)
            memset(static_cast<char *>(access) + PCI_ACCESS_DEVICES, 0, sizeof(void *));
    }

    void pciCleanup(void *access)
    {
        free(access);
    }

    int pciFillInfo(void *device, int flags)
    {
        (void)device;
        return flags;
    }

    unsigned char pciReadByte(void *device, int position)
    {
        (void)device;
        (void)position;
        return 0;
    }

    char *pciLookupName(void *access, char *buffer, int size, int flags, ...)
    {
        (void)access;
        (void)flags;
        if (buffer && size > 0)
            buffer[0] = '\0';
        return buffer;
    }
}

namespace HostLibsBridge
{
    void initBridges()
    {
        MAP("FT_Init_FreeType", FT_Init_FreeType);
        MAP("FT_Done_FreeType", FT_Done_FreeType);
        MAP("FT_New_Face", FT_New_Face);
        MAP("FT_New_Memory_Face", FT_New_Memory_Face);
        MAP("FT_Done_Face", FT_Done_Face);
        MAP("FT_Set_Char_Size", FT_Set_Char_Size);
        MAP("FT_Set_Pixel_Sizes", FT_Set_Pixel_Sizes);
        MAP("FT_Load_Char", FT_Load_Char);
        MAP("FT_Load_Glyph", FT_Load_Glyph);
        MAP("FT_Render_Glyph", FT_Render_Glyph);
        MAP("FT_Get_Char_Index", FT_Get_Char_Index);
        MAP("FT_Select_Charmap", FT_Select_Charmap);
        MAP("FT_Set_Transform", FT_Set_Transform);

        MAP("_ZNKSt4hashISsEclESs", stringHash);

        MAP("drand48", drand48);
        MAP("erand48", erand48);
        MAP("lrand48", lrand48);
        MAP("nrand48", nrand48);
        MAP("mrand48", mrand48);
        MAP("jrand48", jrand48);
        MAP("srand48", srand48);
        MAP("seed48", seed48);

        // Speed Driver's second sound card (igs/igsAudio2.c), which IGS's
        // SDL_mixer calls.
        MAP("SDL_OpenAudio2", SDL_OpenAudio2);
        MAP("SDL_PauseAudio2", SDL_PauseAudio2);
        MAP("SDL_LockAudio2", SDL_LockAudio2);
        MAP("SDL_UnlockAudio2", SDL_UnlockAudio2);
        MAP("SDL_CloseAudio2", SDL_CloseAudio2);
        MAP("SDL_MixAudio2", SDL_MixAudio2);

        MAP("pci_alloc", pciAlloc);
        MAP("pci_init", pciInit);
        MAP("pci_scan_bus", pciScanBus);
        MAP("pci_cleanup", pciCleanup);
        MAP("pci_fill_info", pciFillInfo);
        MAP("pci_read_byte", pciReadByte);
        MAP("pci_lookup_name", pciLookupName);
    }
}

#endif
