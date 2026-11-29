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

        // GCC 4.5+ (GLIBCXX_3.4.9/3.4.15) names the loader's older
        // libstdc++.so.6 does not have (MotoGP).
        MAP("_ZNSt8__detail15_List_node_base7_M_hookEPS0_", bridgeListNodeHook);
        MAP("_ZSt16__ostream_insertIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_PKS3_i", bridgeOstreamInsert);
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