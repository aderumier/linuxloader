// A sampling profiler for linuxloader.exe, for slowness seen on real Windows
// only (Wine runs the same code at full speed): LL_PROFILE=<seconds> samples
// every thread's instruction pointer each millisecond for that long, after
// LL_PROFILE_DELAY seconds (default 60: past the loading), and writes
// ll-profile.txt in the game's folder: each thread's CPU use, the hottest
// places (Windows module + offset, or the Linux module's), with the Linux
// return addresses found on the stack, and the frame rate.
#ifdef _WIN32
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

volatile LONG llProfileSwaps;

typedef struct
{
    char name[96];
    uint32_t base, size;
} LxMod;
static LxMod lxMods[256];
static volatile LONG lxModCount;

void llProfileModule(const char *path, uint32_t base, uint32_t size)
{
    LONG i = InterlockedIncrement(&lxModCount) - 1;
    if (i >= 256)
        return;
    const char *slash = strrchr(path, '/'), *bslash = strrchr(path, '\\');
    if (bslash > slash)
        slash = bslash;
    snprintf(lxMods[i].name, sizeof(lxMods[i].name), "%s", slash ? slash + 1 : path);
    lxMods[i].base = base;
    lxMods[i].size = size;
    // (with the fault reports: where each Linux module is)
    if (getenv("LL_FAULT_STACK"))
        fprintf(stderr, "Linux module %08x-%08x %s\n", base, base + size, lxMods[i].name);
}

static void where(uint32_t addr, char *out, size_t len)
{
    LONG n = lxModCount < 256 ? lxModCount : 256;
    for (LONG i = 0; i < n; i++)
        if (addr - lxMods[i].base < lxMods[i].size)
        {
            snprintf(out, len, "%s+%#x", lxMods[i].name, addr - lxMods[i].base);
            return;
        }
    HMODULE h = NULL;
    char name[MAX_PATH];
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)addr,
                           &h) &&
        GetModuleFileNameA(h, name, sizeof(name)))
    {
        const char *b = strrchr(name, '\\');
        snprintf(out, len, "%s+%#x", b ? b + 1 : name, addr - (uint32_t)(uintptr_t)h);
        return;
    }
    snprintf(out, len, "%#x", addr);
}

static int inLinux(uint32_t addr)
{
    LONG n = lxModCount < 256 ? lxModCount : 256;
    for (LONG i = 0; i < n; i++)
        if (addr - lxMods[i].base < lxMods[i].size)
            return 1;
    return 0;
}

#define MAX_THREADS 128
#define HASH_SIZE 65536
typedef struct
{
    uint32_t eip, caller, tid, count;
} Hit;
static Hit hits[HASH_SIZE];

typedef struct
{
    DWORD tid;
    HANDLE h;
    ULONGLONG cpu0, cpu1;
    uint32_t samples, running;
} Th;
static Th threads[MAX_THREADS];
static int threadCount;

static ULONGLONG cpuTime(HANDLE h)
{
    FILETIME c, e, k, u;
    if (!GetThreadTimes(h, &c, &e, &k, &u))
        return 0;
    return (((ULONGLONG)k.dwHighDateTime << 32) | k.dwLowDateTime) + (((ULONGLONG)u.dwHighDateTime << 32) | u.dwLowDateTime);
}

static void refreshThreads(DWORD self)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = {0};
    te.dwSize = sizeof(te);
    DWORD pid = GetCurrentProcessId();
    if (snap == INVALID_HANDLE_VALUE)
        return;
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
    {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self)
            continue;
        int known = 0;
        for (int i = 0; i < threadCount; i++)
            known |= threads[i].tid == te.th32ThreadID;
        if (known || threadCount == MAX_THREADS)
            continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!h)
            continue;
        threads[threadCount].tid = te.th32ThreadID;
        threads[threadCount].h = h;
        threads[threadCount].cpu0 = cpuTime(h);
        threadCount++;
    }
    CloseHandle(snap);
}

static void record(uint32_t eip, uint32_t caller, uint32_t tid)
{
    uint32_t k = (eip * 2654435761u ^ caller * 40503u ^ tid) & (HASH_SIZE - 1);
    for (int probe = 0; probe < HASH_SIZE; probe++, k = (k + 1) & (HASH_SIZE - 1))
    {
        if (!hits[k].count)
        {
            hits[k].eip = eip;
            hits[k].caller = caller;
            hits[k].tid = tid;
            hits[k].count = 1;
            return;
        }
        if (hits[k].eip == eip && hits[k].caller == caller && hits[k].tid == tid)
        {
            hits[k].count++;
            return;
        }
    }
}

// A return address: right after a call (e8 rel32, or ff /2 in its
// register, memory and displacement forms), not a data pointer into the
// module that happens to be on the stack.
static int inLoader(uint32_t addr)
{
    static uint32_t base, size;
    if (!base)
    {
        HMODULE exe = GetModuleHandleA(NULL);
        IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((uint8_t *)exe + ((IMAGE_DOS_HEADER *)exe)->e_lfanew);
        size = nt->OptionalHeader.SizeOfImage;
        base = (uint32_t)(uintptr_t)exe;
    }
    return addr - base - 0x1000 < size - 0x1000;
}

static int afterCall(uint32_t addr)
{
    const uint8_t *p = (const uint8_t *)(uintptr_t)addr;
    if (!inLinux(addr - 7) && !inLoader(addr - 7))
        return 0;
    if (p[-5] == 0xe8)
        return 1;
    for (int n = 2; n <= 7; n++)
        if (p[-n] == 0xff && ((p[-n + 1] >> 3) & 7) == 2)
            return 1;
    return 0;
}

// The first return address into a Linux module on the stack (frame
// pointers or not): who called into the bridge or Windows.
static uint32_t linuxCaller(HANDLE h, uint32_t esp)
{
    uint32_t words[256];
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (void *)(uintptr_t)esp, words, sizeof(words), &got))
    {
        // (the stack's end: read less)
        if (!ReadProcessMemory(GetCurrentProcess(), (void *)(uintptr_t)esp, words, 256, &got))
            return 0;
    }
    for (SIZE_T i = 0; i < got / 4; i++)
        if (inLinux(words[i]) && afterCall(words[i]))
            return words[i];
    return 0;
}

// LL_FAULT_STACK set: a fault's place and the return addresses on its
// stack (Linux modules' and the loader's), on stderr, for the first few.
void llFaultStack(uint32_t code, uint32_t eip, uint32_t esp)
{
    static LONG reported;
    if (!getenv("LL_FAULT_STACK") || InterlockedIncrement(&reported) > 8)
        return;
    char line[2048], a[160];
    where(eip, a, sizeof(a));
    int n = snprintf(line, sizeof(line), "Fault %08x at %s, stack:", code, a);
    uint32_t words[2048];
    SIZE_T got = 0;
    for (SIZE_T size = sizeof(words); size >= 256 && !got; size /= 2)
        if (!ReadProcessMemory(GetCurrentProcess(), (void *)(uintptr_t)esp, words, size, &got))
            got = 0;
    int shown = 0;
    for (SIZE_T i = 0; i < got / 4 && shown < 24 && n < (int)sizeof(line) - 64; i++)
        if ((inLinux(words[i]) || inLoader(words[i])) && afterCall(words[i]))
        {
            where(words[i], a, sizeof(a));
            n += snprintf(line + n, sizeof(line) - (size_t)n, " %s", a);
            shown++;
        }
    fprintf(stderr, "%s\n", line);
    fflush(stderr);
}

// The Linux return addresses on a thread's stack (up to max, from the top):
// a rough call chain, for a thread found waiting.
static int linuxStack(HANDLE h, uint32_t *out, int max)
{
    CONTEXT c;
    c.ContextFlags = CONTEXT_CONTROL;
    if (SuspendThread(h) == (DWORD)-1)
        return 0;
    int n = 0;
    if (GetThreadContext(h, &c))
    {
        static uint32_t words[4096];
        SIZE_T got = 0;
        for (SIZE_T size = sizeof(words); size >= 256 && !got; size /= 2)
            if (!ReadProcessMemory(GetCurrentProcess(), (void *)(uintptr_t)c.Esp, words, size, &got))
                got = 0;
        if (inLinux(c.Eip) && n < max)
            out[n++] = c.Eip;
        for (SIZE_T i = 0; i < got / 4 && n < max; i++)
            if ((inLinux(words[i]) || inLoader(words[i])) && afterCall(words[i]))
                out[n++] = words[i];
    }
    ResumeThread(h);
    return n;
}

static int byCount(const void *a, const void *b)
{
    return (int)((const Hit *)b)->count - (int)((const Hit *)a)->count;
}

static DWORD WINAPI profiler(LPVOID arg)
{
    int seconds = (int)(intptr_t)arg;
    const char *d = getenv("LL_PROFILE_DELAY");
    Sleep((d ? atoi(d) : 60) * 1000);
    timeBeginPeriod(1);
    DWORD self = GetCurrentThreadId();
    refreshThreads(self);
    LONG swaps0 = llProfileSwaps;
    ULONGLONG t0 = GetTickCount64(), lastRefresh = t0;
    uint32_t rounds = 0;
    while (GetTickCount64() - t0 < (ULONGLONG)seconds * 1000)
    {
        for (int i = 0; i < threadCount; i++)
        {
            Th *t = &threads[i];
            if (SuspendThread(t->h) == (DWORD)-1)
                continue;
            CONTEXT c;
            c.ContextFlags = CONTEXT_CONTROL;
            if (GetThreadContext(t->h, &c))
            {
                uint32_t caller = linuxCaller(t->h, c.Esp);
                ResumeThread(t->h);
                t->samples++;
                record(c.Eip, inLinux(c.Eip) ? 0 : caller, t->tid);
            }
            else
                ResumeThread(t->h);
        }
        rounds++;
        if (GetTickCount64() - lastRefresh > 1000)
        {
            refreshThreads(self);
            lastRefresh = GetTickCount64();
        }
        Sleep(1);
    }
    double elapsed = (GetTickCount64() - t0) / 1000.0;
    LONG swaps = llProfileSwaps - swaps0;
    for (int i = 0; i < threadCount; i++)
        threads[i].cpu1 = cpuTime(threads[i].h);

    FILE *f = fopen("ll-profile.txt", "w");
    if (!f)
        return 0;
    fprintf(f, "%.1f s, %u rounds (%.0f per second), %ld swaps (%.1f fps)\n\n", elapsed, rounds, rounds / elapsed, swaps,
            swaps / elapsed);
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    fprintf(f, "CPUs: %lu\n\nThreads (CPU %% of one core):\n", si.dwNumberOfProcessors);
    for (int i = 0; i < threadCount; i++)
    {
        CONTEXT c;
        fprintf(f, "  tid %5lu  cpu %5.1f%%  samples %u\n", threads[i].tid, (threads[i].cpu1 - threads[i].cpu0) / 1e5 / elapsed,
                threads[i].samples);
        (void)c;
    }
    fprintf(f, "\nLinux modules:\n");
    for (LONG i = 0; i < lxModCount && i < 256; i++)
        fprintf(f, "  %08x %08x %s\n", lxMods[i].base, lxMods[i].size, lxMods[i].name);

    // Top places per thread, the busiest threads first.
    static Hit sorted[HASH_SIZE];
    int n = 0;
    for (int k = 0; k < HASH_SIZE; k++)
        if (hits[k].count)
            sorted[n++] = hits[k];
    qsort(sorted, n, sizeof(Hit), byCount);
    for (int i = 0; i < threadCount; i++)
    {
        if (!threads[i].samples)
            continue;
        fprintf(f, "\nThread %lu (cpu %.1f%%):\n", threads[i].tid, (threads[i].cpu1 - threads[i].cpu0) / 1e5 / elapsed);
        int shown = 0;
        for (int j = 0; j < n && shown < 25; j++)
        {
            if (sorted[j].tid != threads[i].tid)
                continue;
            char a[160], b[160] = "";
            where(sorted[j].eip, a, sizeof(a));
            if (sorted[j].caller)
                where(sorted[j].caller, b, sizeof(b));
            fprintf(f, "  %5.1f%%  %-40s %s%s\n", 100.0 * sorted[j].count / threads[i].samples, a, b[0] ? "<- " : "", b);
            shown++;
        }
        uint32_t stack[24];
        int depth = linuxStack(threads[i].h, stack, 24);
        if (depth)
        {
            fprintf(f, "  stack now:");
            for (int k = 0; k < depth; k++)
            {
                char a[160];
                where(stack[k], a, sizeof(a));
                fprintf(f, " %s", a);
            }
            fprintf(f, "\n");
        }
    }
    fclose(f);
    fprintf(stderr, "LL_PROFILE: ll-profile.txt written\n");
    return 0;
}

void llProfileStart(void)
{
    const char *s = getenv("LL_PROFILE");
    if (!s || atoi(s) <= 0)
        return;
    CloseHandle(CreateThread(NULL, 0, profiler, (LPVOID)(intptr_t)atoi(s), 0, NULL));
}
#endif
