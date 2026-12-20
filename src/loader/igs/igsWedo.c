// We Dancing Online 2's IGS036 board, behind a PLX9030: no firmware of it
// is dumped, so the board is answered at the game's own mailbox
// (igsGame.h's wedoBoard), its symbols kept in the executable.
//
// The game writes a request (pcicard_vPciCardWrite: the port command,
// 0x30 or 0x50 for the first, and the length of its data) and reads the
// reply (pcicard_vPciCardRead) through a 0xe8-byte package: the payload,
// 40 words at +0x48 (RC4 enciphered on the wire, plain here), its data at
// +0x84. Word 0 of the payload is the request:
//   1     the poll: the switches (word 11), the coins (words 5, 6), the
//         system status (word 7)
//   2     the lamps            3     the counters
//   8     the settings (word 1: 0 read, 1 write; 20 bytes)
//   0xe   the board's version (0x38 bytes)
//   0xf   the system status (word 1: 1 set, 2 next, 3 the fuses; word 4)
//   0x10  the RC4 keys         0x11  the password
//   0x12  the network registration      0x13  the coin switch
//   0x14  the output test
// The reply's status (the command port's high nibble) is 0x40; word 13
// is its error (0: none).

#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#ifdef _WIN32
#include "igsWin.h"
#else
#include <glob.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <SDL3/SDL_gamepad.h>

#include "igs.h"
#include "../common/desktopInput.h"
#include "../config/config.h"
#include "../hardware/lindbergh/jvs.h"
#include "../common/importHook.h"
#include "../patching/flowControl.h"
#include "../input/tcpInput.h"

// (the game's directory is the working one)
#define WEDO_REGISTRATION "online/wedo/registration"

static uint32_t *payload;
static int trace;

// hPCICardOpen (index): the card's handle.
__attribute__((force_align_arg_pointer)) static int wedoCardOpen(unsigned char index)
{
    (void)index;
    return 1;
}

static uint32_t lastRequest;
static uint32_t systemStatus; // the board's (request 0xf)
static double start; // the loader's start (IGS_WEDO_SEQ)

// The cabinet's switches as the board polls them (request 1, word 11; the
// game's table 0x08658060 turns them into keys): bit 0 OK (Space), 1-4
// up, down, right, left, 5 service, 6 test, the dance pad's panels 7-18
// (the keypad's 3, 6, 9, /, 2, 5, 8, 0, 1, 4, 7, *). Keys: the arrows,
// Return or Space OK, the keypad the panels, F1 service, F2 test; pads:
// the d-pad, A OK.
static uint32_t wedoSwitches(int *coins)
{
    static const unsigned long keypad[] = {0xffb3, 0xffb6, 0xffb9, 0xffaf, 0xffb2, 0xffb5, 0xffb8, 0xffb0,
                                           0xffb1, 0xffb4, 0xffb7, 0xffaa, 0x20};
    static int keysSet, lastCoins = -1;
    int jvs = inputFromBoard();
    JVSIO *io = jvs ? getJVSIO() : desktopKeyboardState();
    uint32_t bits = 0;

    if (!keysSet)
    {
        desktopKeyboardExtraKeys(keypad, sizeof(keypad) / sizeof(keypad[0]));
        keysSet = 1;
    }
    unsigned extra = jvs && !tcpInputEnabled() ? 0 : desktopKeyboardExtra();
    for (int i = 0; i < 12; i++)
        if (extra & (1u << i))
            bits |= 1u << (7 + i);
    unsigned player = io->state.inputSwitch[PLAYER_1];
    if ((player & (BUTTON_START | BUTTON_1)) || (extra & (1u << 12)) ||
        (!jvs && desktopPlayerGamepadButton(0, SDL_GAMEPAD_BUTTON_SOUTH)))
        bits |= 1u << 0;
    if (player & BUTTON_UP)
        bits |= 1u << 1;
    if (player & BUTTON_DOWN)
        bits |= 1u << 2;
    if (player & BUTTON_RIGHT)
        bits |= 1u << 3;
    if (player & BUTTON_LEFT)
        bits |= 1u << 4;
    if (player & BUTTON_SERVICE)
        bits |= 1u << 5;
    if (io->state.inputSwitch[SYSTEM] & BUTTON_TEST)
        bits |= 1u << 6;
    // IGS_WEDO_SEQ=seconds:bit,... (debugging): each switch tapped 100 ms
    // at its time from the loader's start (bit 31: a coin)
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double t = ts.tv_sec + ts.tv_nsec / 1e9;
    int seqCoin = 0;
    for (const char *seq = getenv("IGS_WEDO_SEQ"); seq && *seq;)
    {
        double at;
        int bit;
        if (sscanf(seq, "%lf:%d", &at, &bit) == 2 && t - start >= at && t - start < at + 0.1 && bit >= 0 && bit < 32)
        {
            if (bit == 31)
                seqCoin = 1;
            else
                bits |= 1u << bit;
        }
        seq = strchr(seq, ',');
        seq = seq ? seq + 1 : NULL;
    }
    // coins: those added since the last poll
    int now = io->state.coinCount[0];
    *coins = lastCoins >= 0 && now > lastCoins ? now - lastCoins : 0;
    lastCoins = now;
    static int seqCoinLast;
    if (seqCoin && !seqCoinLast)
        (*coins)++;
    seqCoinLast = seqCoin;
    return bits;
}

// pcicard_vPciCardWrite (port command, length): the request handed over.
__attribute__((force_align_arg_pointer)) static void wedoCardWrite(unsigned long command, unsigned long length)
{
    lastRequest = payload[0];
    if (trace)
        printf("IGS WEDO: request %#lx (%lu bytes): %08x %08x %08x %08x %08x\n", command, length, payload[0], payload[1],
               payload[2], payload[3], payload[4]);
    uint8_t *data = (uint8_t *)payload + 0x3c; // the package's +0x84
    if (command == 0x50)
    {
        // the first: the board ready (word 11), no error (word 12)
        payload[11] = 1;
        payload[12] = 0;
    }
    else if (payload[0] == 0xe)
    {
        // the board's version (0x38 bytes, in halves): its name, the area
        // (+8: 1, China, the dump's assets: dds.cn, the cn fonts), the
        // internal ROM's version (+0x14); the external ROM's (+0x1c); the
        // serial number (word 11)
        memset(data, 0, 0x38);
        memcpy(data, "IGS036", 6);
        data[8] = 1;
        memcpy(data + 0x14, "V100CN", 6);
        memcpy(data + 0x1c, "M208CN", 6);
        payload[3] = 0x38;
        payload[11] = 1;
    }
    else if (payload[0] == 0xf)
    {
        // the system status, the board's: set (word 1 = 1, to word 4), the
        // next after an event (2: from start-up, 0, the game: 1), read back
        // in word 11
        if (payload[1] == 1)
            systemStatus = payload[4];
        else if (payload[1] == 2)
            systemStatus++;
        payload[11] = systemStatus;
        if (trace)
            printf("IGS WEDO: system status %u\n", systemStatus);
    }
    else if (payload[0] == 0x12)
    {
        // the network registration (igs036_iNetRegCommunication 0x0807e540:
        // word 1 the operation, 1 read, 2 written; word 3 its length, 0x50):
        // u32 store id (0: none, the game registers), keycpu[16], keymac[6],
        // u16 net version, u16 program version. Kept beside the loader's
        // server's files (igsOnline.h): a new server, a new registration.
        size_t n = payload[3] < 0x80 ? payload[3] : 0x80;
        if (payload[1] == 1)
        {
            FILE *f = fopen(WEDO_REGISTRATION, "rb");
            memset(data, 0, n);
            if (f)
            {
                if (fread(data, 1, n, f) != n)
                    memset(data, 0, n);
                fclose(f);
            }
        }
        else if (payload[1] == 2)
        {
            mkdir("online", 0755);
            mkdir("online/wedo", 0755);
            FILE *f = fopen(WEDO_REGISTRATION, "wb");
            if (f)
            {
                fwrite(data, 1, n, f);
                fclose(f);
            }
        }
        if (trace)
            printf("IGS WEDO: registration %s, store %u\n", payload[1] == 1 ? "read" : "written",
                   data[0] | data[1] << 8 | data[2] << 16 | (uint32_t)data[3] << 24);
    }
    else if (payload[0] == 1)
    {
        // the poll: the switches (word 11), coins (5, 6), the status (7)
        int coins;
        payload[11] = wedoSwitches(&coins);
        payload[5] = (uint32_t)coins;
        payload[6] = 0;
        payload[7] = systemStatus;
    }
    payload[13] = 0;
}

// pcicard_vPciCardRead: the reply, in place in the package.
__attribute__((force_align_arg_pointer)) static void wedoCardRead(void)
{
    payload[13] = 0;
}

// main_iPrintf (format, ...): the game's own log, compiled out.
__attribute__((force_align_arg_pointer)) static int wedoPrintf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    printf("WEDO: ");
    vprintf(format, args);
    va_end(args);
    return 1;
}

// main_iSystemExit (format, ...): its reason printed.
__attribute__((force_align_arg_pointer)) static void wedoSystemExit(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    printf("WEDO: exit: ");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    fflush(stdout);
    exit(0);
}

// procect_pvRc4malloc (path): the file deciphered by the TDCR driver
// (/dev/tdcr: not there), in a buffer the game frees. Only system/CFVER
// goes through it, its version (the program's: 58) and version name.
static char **rc4Buffer;

__attribute__((force_align_arg_pointer)) static char *wedoRc4Malloc(const char *path)
{
    static const char version[] = "version 58\nversionname M208TW\n";
#ifdef _WIN32
    // (the game's heap, the loader's allocator: the game frees it)
    static void *(*gameMalloc)(size_t);
    static void (*gameFree)(void *);
    if (!gameMalloc)
    {
        *(void **)&gameMalloc = igsWinSymbol("malloc");
        *(void **)&gameFree = igsWinSymbol("free");
    }
#else
    void *(*gameMalloc)(size_t) = malloc;
    void (*gameFree)(void *) = free;
#endif
    char *buffer = gameMalloc(sizeof(version));
    if (!buffer)
        return NULL;
    memcpy(buffer, version, sizeof(version));
    if (trace)
        printf("IGS WEDO: %s deciphered as its version\n", path);
    if (*rc4Buffer)
        gameFree(*rc4Buffer);
    *rc4Buffer = buffer;
    return buffer;
}

// system (command): the game's shell commands, its /tmp staging (its
// sounds, fonts and loading picture copied there, and removed with
// rm /tmp/*): cp and rm run without a shell, /tmp/ the game directory's
// tmp/ (where the loader's file calls take the game's /tmp/ paths), rm
// only there; the mixer's (aumix) and anything else left out.
#define WEDO_TMP "tmp"
#ifdef _WIN32
// Windows: cp and rm done here (their options ignored): cp's last argument
// the destination (a directory: each source's name in it), rm's each file.
// A directory copied with its contents (cp -r: the game stages its sound
// folders, ./sound/effect/ into /tmp/effect).
static int copyTree(const char *source, const char *target)
{
    char pattern[MAX_PATH];
    WIN32_FIND_DATAA found;
    int result = 0;

    CreateDirectoryA(target, NULL);
    snprintf(pattern, sizeof(pattern), "%s/*", source);
    HANDLE h = FindFirstFileA(pattern, &found);
    if (h == INVALID_HANDLE_VALUE)
        return 1;
    do
    {
        char from[MAX_PATH], to[MAX_PATH];
        if (!strcmp(found.cFileName, ".") || !strcmp(found.cFileName, ".."))
            continue;
        snprintf(from, sizeof(from), "%s/%s", source, found.cFileName);
        snprintf(to, sizeof(to), "%s/%s", target, found.cFileName);
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            result |= copyTree(from, to);
        else if (!CopyFileA(from, to, FALSE))
            result = 1;
    } while (FindNextFileA(h, &found));
    FindClose(h);
    return result;
}

static int run(char *const all[])
{
    // (the options left out, wherever they are: the game's "cp a b -f")
    size_t total = 0, argc = 0, first = 1;
    int result = 0;

    while (all[total])
        total++;
    const char **argv = malloc((total + 1) * sizeof(*argv));
    if (!argv)
        return -1;
    for (size_t i = 0; i < total; i++)
        if (i == 0 || all[i][0] != '-')
            argv[argc++] = all[i];
    argv[argc] = NULL;
    if (!strcmp(argv[0], "rm"))
    {
        for (size_t i = first; i < argc; i++)
            if (!DeleteFileA(argv[i]))
                result = 1;
        free(argv);
        return result;
    }
    if (argc < first + 2)
    {
        free(argv);
        return 1;
    }
    const char *destination = argv[argc - 1];
    DWORD attributes = GetFileAttributesA(destination);
    int toDirectory = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
    for (size_t i = first; i < argc - 1; i++)
    {
        char target[MAX_PATH], source[MAX_PATH];
        snprintf(source, sizeof(source), "%s", argv[i]);
        size_t length = strlen(source);
        while (length > 1 && (source[length - 1] == '/' || source[length - 1] == '\\'))
            source[--length] = 0; // (./sound/effect/: its name effect)
        const char *name = source + length;
        while (name > source && name[-1] != '/' && name[-1] != '\\')
            name--;
        if (toDirectory)
            snprintf(target, sizeof(target), "%s/%s", destination, name);
        else
            snprintf(target, sizeof(target), "%s", destination);
        DWORD kind = GetFileAttributesA(source);
        if (kind != INVALID_FILE_ATTRIBUTES && (kind & FILE_ATTRIBUTE_DIRECTORY))
            result |= copyTree(source, target);
        else if (!CopyFileA(source, target, FALSE))
            result = 1;
    }
    free(argv);
    return result;
}
#else
static int run(char *const argv[])
{
    pid_t pid = fork();
    if (pid == 0)
    {
        execvp(argv[0], argv);
        _exit(127);
    }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) < 0)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}
#endif

__attribute__((force_align_arg_pointer)) static int wedoSystem(const char *command)
{
    char line[1024], *words[16];
    int count = 0;

    if (!command)
        return 1;
    snprintf(line, sizeof(line), "%s", command);
    for (char *word = strtok(line, " \t"); word && count < 16; word = strtok(NULL, " \t"))
        words[count++] = word;
    if (count < 2 || (strcmp(words[0], "cp") && strcmp(words[0], "rm")))
    {
        if (trace)
            printf("IGS WEDO: not run: %s\n", command);
        return 0;
    }
    int rm = !strcmp(words[0], "rm");
    // the arguments (wildcards expanded: rm /tmp/*, cp .../p*.ogg, hundreds)
    size_t argc = 0, cap = 64;
    char **argv = malloc(cap * sizeof(*argv));
    int result = 0;
    if (!argv)
        return -1;
#define ADD(s)                                                                                                        \
    do                                                                                                                \
    {                                                                                                                 \
        if (argc + 2 > cap)                                                                                           \
        {                                                                                                             \
            char **more = realloc(argv, (cap *= 2) * sizeof(*argv));                                                  \
            if (!more)                                                                                                \
                goto done;                                                                                            \
            argv = more;                                                                                              \
        }                                                                                                             \
        argv[argc++] = strdup(s);                                                                                     \
    } while (0)
    ADD(words[0]);
    for (int i = 1; i < count; i++)
    {
        const char *word = words[i];
        char path[512];
        if (word[0] == '-')
        {
            ADD(word);
            continue;
        }
        if (!strncmp(word, "/tmp/", 5))
            snprintf(path, sizeof(path), "%s/%s", WEDO_TMP, word + 5);
        else if (!strcmp(word, "/tmp"))
            snprintf(path, sizeof(path), "%s", WEDO_TMP);
        else if (rm)
            goto done; // (only its own /tmp files removed)
        else
            snprintf(path, sizeof(path), "%s", word);
        if (rm && (strncmp(path, WEDO_TMP "/", sizeof(WEDO_TMP)) || strstr(path, "..")))
            goto done;
        if (strpbrk(path, "*?["))
        {
#ifdef _WIN32
            // (the wildcards in the name only, as the game's)
            WIN32_FIND_DATAA found;
            HANDLE h = FindFirstFileA(path, &found);
            const char *slash = strrchr(path, '/');
            int directory = slash ? (int)(slash - path + 1) : 0;
            if (h != INVALID_HANDLE_VALUE)
            {
                do
                {
                    char match[512];
                    if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                        continue;
                    snprintf(match, sizeof(match), "%.*s%s", directory, path, found.cFileName);
                    ADD(match);
                } while (FindNextFileA(h, &found));
                FindClose(h);
            }
#else
            glob_t found;
            if (glob(path, 0, NULL, &found) == 0)
            {
                for (size_t k = 0; k < found.gl_pathc; k++)
                    ADD(found.gl_pathv[k]);
                globfree(&found);
            }
#endif
        }
        else
            ADD(path);
    }
#undef ADD
    argv[argc] = NULL;
    if (argc >= (rm ? 2u : 3u))
        result = run(argv);
    if (trace)
        printf("IGS WEDO: %s (%zu arguments, %d)\n", command, argc, result);
done:
    for (size_t k = 0; k < argc; k++)
        free(argv[k]);
    free(argv);
    return result;
}

// Its free memory check adds what its /tmp holds, from its cabinet's tool
// (./jlist /tmp | grep "Total Size": the fourth word, bytes): nothing here
// (its staged files are on disk, not in memory). No line read would hand
// strtol a null (see the meminfo below).
static FILE *(*realPopen)(const char *, const char *);

__attribute__((force_align_arg_pointer)) static FILE *wedoPopen(const char *command, const char *mode)
{
    if (command && !strncmp(command, "./jlist", 7))
        return realPopen("echo 'Total Size : 0'", mode);
    return realPopen(command, mode);
}

void igsWedoInstall(const IgsGame *game, const char *gameDir)
{
    (void)gameDir;
    trace = getenv("IGS_TRACE") ? atoi(getenv("IGS_TRACE")) : 0;
    {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        start = ts.tv_sec + ts.tv_nsec / 1e9;
    }
    payload = (uint32_t *)(uintptr_t)game->wedoBoard[3];
    if (mkdir(WEDO_TMP, 0700) != 0 && errno != EEXIST)
        printf("IGS WEDO: cannot make %s: %s\n", WEDO_TMP, strerror(errno));
    // its free memory read from /proc/meminfo's second line in the 2.4
    // kernel's layout (Mem: total used free shared buffers cached, bytes):
    // today's ("MemFree: n kB") hands strtol a null, its SIGSEGV handler
    // returns, the fault again forever (igs.c's igsRedirectPath)
    FILE *meminfo = fopen(WEDO_TMP "/.meminfo", "w");
    if (meminfo)
    {
        fprintf(meminfo, "        total:    used:    free:  shared: buffers:  cached:\n"
                         "Mem:  1073741824 536870912 536870912 0 67108864 134217728\n"
                         "Swap: 0 0 0\n"
                         "MemTotal:      1048576 kB\n"
                         "MemFree:        524288 kB\n");
        fclose(meminfo);
    }
    hookExecutableImport("system", (void *)wedoSystem);
    *(void **)&realPopen = hookExecutableImport("popen", (void *)wedoPopen);
    detourFunction(game->wedoBoard[0], (void *)wedoCardOpen);
    detourFunction(game->wedoBoard[1], (void *)wedoCardWrite);
    detourFunction(game->wedoBoard[2], (void *)wedoCardRead);
    if (game->wedoBoard[6])
    {
        rc4Buffer = (char **)(uintptr_t)game->wedoBoard[7];
        detourFunction(game->wedoBoard[6], (void *)wedoRc4Malloc);
    }
    if (trace)
    {
        if (game->wedoBoard[4])
            detourFunction(game->wedoBoard[4], (void *)wedoPrintf);
        if (game->wedoBoard[5])
            detourFunction(game->wedoBoard[5], (void *)wedoSystemExit);
    }
}
