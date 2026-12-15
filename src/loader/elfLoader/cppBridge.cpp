#if defined(_WIN32) || defined(__MINGW32__)
#include "cppBridge.hpp"
#include "symbolResolver.hpp"
#include "../log/log.h"
#include <cstdio>
#include <cstring>

#define MAP(name, func) SymbolResolver::GetInstance().RegisterVTable(name, reinterpret_cast<void *>(func))

namespace CppBridge
{

    const char *bridgeBadAllocWhat();
    const char *bridgeBadExceptionWhat();
    void bridgeListNodeHook(void *node, void *position);
    void *bridgeOstreamInsert(void *os, const char *s, int n);

    void initBridges()
    {
        log_info("Initializing C++ Bridges...");

        MAP("_ZdlPv", bridgeOperatorDelete);
        MAP("_Znwj", bridgeOperatorNew);
        MAP("_Znaj", bridgeOperatorNewArray);
        MAP("_ZdaPv", bridgeOperatorDelete);

        // std::exception::what() for the old ABI, where they are exported
        // from libstdc++ rather than inlined.
        MAP("_ZNKSt9bad_alloc4whatEv", bridgeBadAllocWhat);
        MAP("_ZNKSt13bad_exception4whatEv", bridgeBadExceptionWhat);

    }

    // GCC 4.5+ (GLIBCXX_3.4.9/3.4.15) names the loader's older libstdc++.so.6
    // does not have (MotoGP, Hero of Robots' Ogre): registered for every
    // game, unlike the operators above.
    // GCC 4.1+'s helpers behind operator>> and operator<<, each the old
    // library's operator of the same type (the same arguments): found in it
    // at the first call.
    static void *oldOperator(const char *name)
    {
        void *f = SymbolResolver::GetInstance().FindNativeSymbol(name);
        if (!f)
            log_error("C++ bridge: %s not in the loader's libstdc++", name);
        return f;
    }

#define EXTRACT(T, oldName)                                                                                            \
    static void *extract_##T(void *is, T *v)                                                                           \
    {                                                                                                                  \
        typedef void *(__attribute__((cdecl)) * Fn)(void *, T *);                                                      \
        static Fn f;                                                                                                   \
        if (!f)                                                                                                        \
            f = (Fn)oldOperator(oldName);                                                                              \
        return f(is, v);                                                                                               \
    }
#define INSERT(N, T, oldName)                                                                                          \
    static void *insert_##N(void *os, T v)                                                                             \
    {                                                                                                                  \
        typedef void *(__attribute__((cdecl)) * Fn)(void *, T);                                                        \
        static Fn f;                                                                                                   \
        if (!f)                                                                                                        \
            f = (Fn)oldOperator(oldName);                                                                              \
        return f(os, v);                                                                                               \
    }
    typedef unsigned int uint_;
    typedef unsigned long ulong_;
    typedef unsigned short ushort_;
    EXTRACT(bool, "_ZNSirsERb")
    EXTRACT(double, "_ZNSirsERd")
    EXTRACT(float, "_ZNSirsERf")
    EXTRACT(uint_, "_ZNSirsERj")
    EXTRACT(long, "_ZNSirsERl")
    EXTRACT(ulong_, "_ZNSirsERm")
    EXTRACT(ushort_, "_ZNSirsERt")
    INSERT(bool, bool, "_ZNSolsEb")
    INSERT(double, double, "_ZNSolsEd")
    INSERT(long, long, "_ZNSolsEl")
    INSERT(ulong, unsigned long, "_ZNSolsEm")
    INSERT(pointer, const void *, "_ZNSolsEPKv")
    INSERT(llong, long long, "_ZNSolsEx")
    INSERT(ullong, unsigned long long, "_ZNSolsEy")
#undef EXTRACT
#undef INSERT

    // std::tr1::hash<std::string>::operator()(std::string) const: GCC 4.x's
    // FNV-1a over the string's bytes. The string comes by value, so as a
    // pointer to it; the old ABI's string is a pointer to its characters,
    // its length 12 bytes before them.
    static unsigned int tr1StringHash(const void *self, const char *const *str)
    {
        (void)self;
        const unsigned char *p = (const unsigned char *)*str;
        unsigned int n = *(const unsigned int *)(p - 12), h = 2166136261u;
        while (n--)
            h = (h ^ *p++) * 16777619u;
        return h;
    }

    // std::tr1::__detail::__prime_list (GLIBCXX_3.4.10), the bucket counts of
    // the tr1 hash tables (GCC's 257 primes for a 32-bit size_t): data the
    // games copy in (R_386_COPY), all zeros without it, every table then
    // without buckets (Hero of Robots' Ogre divides by 0).
    static const unsigned long tr1PrimeList[257] = {
2u, 3u, 5u, 7u, 11u, 13u,
17u, 19u, 23u, 29u, 31u, 37u,
41u, 43u, 47u, 53u, 59u, 61u,
67u, 71u, 73u, 79u, 83u, 89u,
97u, 103u, 109u, 113u, 127u, 137u,
139u, 149u, 157u, 167u, 179u, 193u,
199u, 211u, 227u, 241u, 257u, 277u,
293u, 313u, 337u, 359u, 383u, 409u,
439u, 467u, 503u, 541u, 577u, 619u,
661u, 709u, 761u, 823u, 887u, 953u,
1031u, 1109u, 1193u, 1289u, 1381u, 1493u,
1613u, 1741u, 1879u, 2029u, 2179u, 2357u,
2549u, 2753u, 2971u, 3209u, 3469u, 3739u,
4027u, 4349u, 4703u, 5087u, 5503u, 5953u,
6427u, 6949u, 7517u, 8123u, 8783u, 9497u,
10273u, 11113u, 12011u, 12983u, 14033u, 15173u,
16411u, 17749u, 19183u, 20753u, 22447u, 24281u,
26267u, 28411u, 30727u, 33223u, 35933u, 38873u,
42043u, 45481u, 49201u, 53201u, 57557u, 62233u,
67307u, 72817u, 78779u, 85229u, 92203u, 99733u,
107897u, 116731u, 126271u, 136607u, 147793u, 159871u,
172933u, 187091u, 202409u, 218971u, 236897u, 256279u,
277261u, 299951u, 324503u, 351061u, 379787u, 410857u,
444487u, 480881u, 520241u, 562841u, 608903u, 658753u,
712697u, 771049u, 834181u, 902483u, 976369u, 1056323u,
1142821u, 1236397u, 1337629u, 1447153u, 1565659u, 1693859u,
1832561u, 1982627u, 2144977u, 2320627u, 2510653u, 2716249u,
2938679u, 3179303u, 3439651u, 3721303u, 4026031u, 4355707u,
4712381u, 5098259u, 5515729u, 5967347u, 6456007u, 6984629u,
7556579u, 8175383u, 8844859u, 9569143u, 10352717u, 11200489u,
12117689u, 13109983u, 14183539u, 15345007u, 16601593u, 17961079u,
19431899u, 21023161u, 22744717u, 24607243u, 26622317u, 28802401u,
31160981u, 33712729u, 36473443u, 39460231u, 42691603u, 46187573u,
49969847u, 54061849u, 58488943u, 63278561u, 68460391u, 74066549u,
80131819u, 86693767u, 93793069u, 101473717u, 109783337u, 118773397u,
128499677u, 139022417u, 150406843u, 162723577u, 176048909u, 190465427u,
206062531u, 222936881u, 241193053u, 260944219u, 282312799u, 305431229u,
330442829u, 357502601u, 386778277u, 418451333u, 452718089u, 489790921u,
529899637u, 573292817u, 620239453u, 671030513u, 725980837u, 785430967u,
849749479u, 919334987u, 994618837u, 1076067617u, 1164186217u, 1259520799u,
1362662261u, 1474249943u, 1594975441u, 1725587117u, 1866894511u, 2019773507u,
2185171673u, 2364114217u, 2557710269u, 2767159799u, 2993761039u, 3238918481u,
3504151727u, 3791104843u, 4101556399u, 4294967291u, 4294967291u};

    // GCC 4.5's std::_List_node_base members (GLIBCXX_3.4.14 only, gone from
    // the libstdc++ in ll-deps): std::list's links (Dead Heat Riders). The
    // node is {next, prev}; a member function takes this as its first
    // argument, cdecl.
    struct ListNode
    {
        ListNode *next, *prev;
    };

    // this goes before position.
    static void listHook(ListNode *self, ListNode *position)
    {
        self->next = position;
        self->prev = position->prev;
        position->prev->next = self;
        position->prev = self;
    }

    static void listUnhook(ListNode *self)
    {
        self->prev->next = self->next;
        self->next->prev = self->prev;
    }

    // [first, last) moved before this.
    static void listTransfer(ListNode *self, ListNode *first, ListNode *last)
    {
        if (self == last)
            return;
        last->prev->next = self;
        first->prev->next = last;
        self->prev->next = first;
        ListNode *tmp = self->prev;
        self->prev = last->prev;
        last->prev = first->prev;
        first->prev = tmp;
    }

    static void listReverse(ListNode *self)
    {
        ListNode *n = self;
        do
        {
            ListNode *t = n->next;
            n->next = n->prev;
            n->prev = t;
            n = n->prev;
        } while (n != self);
    }

    static void ctypeWidenInit(const void *self);
    static const char *badCastWhat(const void *self);
    static const char *badTypeidWhat(const void *self);
    static void *wostreamInsert(void *os, const unsigned int *s, int n);

    void initLibstdcxxBridges()
    {
        MAP("_ZNSt3tr18__detail12__prime_listE", const_cast<unsigned long *>(tr1PrimeList));
        // The same table for std::unordered_map (GCC 4.5, WMMT5DX+).
        MAP("_ZNSt8__detail12__prime_listE", const_cast<unsigned long *>(tr1PrimeList));
        MAP("_ZNSt15_List_node_base7_M_hookEPS_", listHook);
        MAP("_ZNSt15_List_node_base9_M_unhookEv", listUnhook);
        MAP("_ZNSt15_List_node_base11_M_transferEPS_S0_", listTransfer);
        MAP("_ZNSt15_List_node_base10_M_reverseEv", listReverse);
        MAP("_ZNSi10_M_extractIbEERSiRT_", extract_bool);
        MAP("_ZNSi10_M_extractIdEERSiRT_", extract_double);
        MAP("_ZNSi10_M_extractIfEERSiRT_", extract_float);
        MAP("_ZNSi10_M_extractIjEERSiRT_", extract_uint_);
        MAP("_ZNSi10_M_extractIlEERSiRT_", extract_long);
        MAP("_ZNSi10_M_extractImEERSiRT_", extract_ulong_);
        MAP("_ZNSi10_M_extractItEERSiRT_", extract_ushort_);
        MAP("_ZNSo9_M_insertIbEERSoT_", insert_bool);
        MAP("_ZNSo9_M_insertIdEERSoT_", insert_double);
        MAP("_ZNSo9_M_insertIlEERSoT_", insert_long);
        MAP("_ZNSo9_M_insertImEERSoT_", insert_ulong);
        MAP("_ZNSo9_M_insertIPKvEERSoT_", insert_pointer);
        MAP("_ZNKSt3tr14hashISsEclESs", tr1StringHash);
        MAP("_ZNSt8__detail15_List_node_base7_M_hookEPS0_", bridgeListNodeHook);
        MAP("_ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i", bridgeOstreamInsert);
        // WMMT4/5DX+, Gundam (GCC 4.5).
        MAP("_ZNSo9_M_insertIxEERSoT_", insert_llong);
        MAP("_ZNSo9_M_insertIyEERSoT_", insert_ullong);
        MAP("_ZSt16__ostream_insertIwSt11char_traitsIwEERSt13basic_ostreamIT_T0_ES6_PKS3_i", wostreamInsert);
        MAP("_ZNKSt5ctypeIcE13_M_widen_initEv", ctypeWidenInit);
        MAP("_ZNKSt8bad_cast4whatEv", badCastWhat);
        MAP("_ZNKSt10bad_typeid4whatEv", badTypeidWhat);
    }

    // std::ctype<char>::_M_widen_init() (GLIBCXX_3.4.11), which the games'
    // inlined widen() calls once: the cache of do_widen over the 256 chars.
    // The old library's ctype<char> has the same fields (its constructor
    // clears _M_widen_ok at 0x1c and _M_narrow_ok at 0x21d): _M_widen is at
    // 0x1d; do_widen(lo, hi, to) is the vtable's eighth entry.
    static void ctypeWidenInit(const void *self)
    {
        typedef const char *(__attribute__((cdecl)) * DoWiden)(const void *, const char *, const char *, char *);
        unsigned char *ctype = (unsigned char *)self;
        char table[256];
        for (int i = 0; i < 256; i++)
            table[i] = (char)i;
        DoWiden doWiden = (DoWiden)(*(void ***)self)[7];
        doWiden(self, table, table + 256, (char *)ctype + 0x1d);
        ctype[0x1c] = memcmp(table, ctype + 0x1d, 256) ? 2 : 1;
    }

    static const char *badCastWhat(const void *self)
    {
        (void)self;
        return "std::bad_cast";
    }

    static const char *badTypeidWhat(const void *self)
    {
        (void)self;
        return "std::bad_typeid";
    }

    // std::__ostream_insert for wchar_t (glibc's 4-byte wchar_t): the old
    // library's operator<< of a terminated copy, its write() for embedded
    // NULs.
    static void *wostreamInsert(void *os, const unsigned int *s, int n)
    {
        typedef void *(__attribute__((cdecl)) * InsertFn)(void *, const unsigned int *);
        typedef void *(__attribute__((cdecl)) * WriteFn)(void *, const unsigned int *, int);
        static InsertFn insert;
        static WriteFn write;
        int nul = 0;

        if (!insert)
            insert = (InsertFn)oldOperator("_ZStlsIwSt11char_traitsIwEERSt13basic_ostreamIT_T0_ES6_PKS3_");
        if (!write)
            write = (WriteFn)oldOperator("_ZNSt13basic_ostreamIwSt11char_traitsIwEE5writeEPKwi");
        if (n < 0)
            n = 0;
        for (int i = 0; i < n; i++)
            nul |= s[i] == 0;
        if (insert && !nul)
        {
            unsigned int *copy = (unsigned int *)malloc(((size_t)n + 1) * sizeof(*copy));
            if (copy)
            {
                memcpy(copy, s, (size_t)n * sizeof(*copy));
                copy[n] = 0;
                void *ret = insert(os, copy);
                free(copy);
                return ret;
            }
        }
        return write ? write(os, s, n) : os;
    }

    // std::__detail::_List_node_base::_M_hook(position): links this node
    // in before position ({next, prev}), as the old _List_node_base::hook.
    void bridgeListNodeHook(void *node, void *position)
    {
        void **self = (void **)node, **pos = (void **)position;
        self[0] = pos;
        self[1] = pos[1];
        ((void **)pos[1])[0] = self;
        pos[1] = self;
    }

    // std::__ostream_insert(os, s, n), what operator<< of a string calls (the
    // field width and fill honoured): the old library's operator<< of a C
    // string on a terminated copy, its write() for embedded NULs.
    void *bridgeOstreamInsert(void *os, const char *s, int n)
    {
        typedef void *(__attribute__((cdecl)) * InsertFn)(void *, const char *);
        typedef void *(__attribute__((cdecl)) * WriteFn)(void *, const char *, int);
        static InsertFn insert;
        static WriteFn write;

        if (!insert)
            insert = (InsertFn)SymbolResolver::GetInstance().FindNativeSymbol("_ZStlsISt11char_traitsIcEERSt13basic_ostreamIcT_ES5_PKc");
        if (!write)
            write = (WriteFn)SymbolResolver::GetInstance().FindNativeSymbol("_ZNSo5writeEPKci");
        if (n < 0)
            n = 0;
        if (insert && !memchr(s, 0, (size_t)n))
        {
            char small[256];
            char *copy = n < (int)sizeof(small) ? small : (char *)malloc((size_t)n + 1);
            if (copy)
            {
                memcpy(copy, s, (size_t)n);
                copy[n] = 0;
                void *ret = insert(os, copy);
                if (copy != small)
                    free(copy);
                return ret;
            }
        }
        if (write)
            return write(os, s, n);
        log_error("C++ bridge: no ostream insertion in the native libstdc++");
        return os;
    }

    const char *bridgeBadAllocWhat()
    {
        return "std::bad_alloc";
    }

    const char *bridgeBadExceptionWhat()
    {
        return "std::bad_exception";
    }

    void *bridgeOperatorNew(size_t size)
    {
        log_trace("Intercepted operator new, size: %zu", size);
        // Zeroed, as the heap is (MemoryManager::customMalloc).
        return calloc(1, size ? size : 1);
    }

    void *bridgeOperatorNewArray(size_t size)
    {
        log_trace("Intercepted operator new[], size: %zu", size);
        return calloc(1, size ? size : 1);
    }

    void bridgeOperatorDelete(void *ptr)
    {
        log_trace("Intercepted operator delete, ptr: %p", ptr);
        free(ptr);
    }

} // namespace CppBridge

#endif