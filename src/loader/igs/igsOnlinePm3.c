// Percussion Master 3's game server (IGS's, gone; pm3's NetManager), in
// the loader on 127.0.0.1 at the game's own ports (rewrite/netGame.cfg,
// netPatch.cfg: 19999, 9998 in the dump), its patch server pcli's (see
// igsOnline.h). The game resolves pm3.igs-game.com: here, by igs.c's
// gethostbyname.
//
// The protocol (MessageSend / MessageRecv): KoTCP frames of 4096 bytes at
// most, one message each: u16 cmd, u32 n, n bytes, u16 CRC-16/ARC of them;
// no cipher. Odd commands to the server, even ones back.
// - Registration (store id 0 on the board): 0x111 (generation, version,
//   edition, area: machine.cfg) -> 0x112 u32 a, b; 0x113 "%08X%08X" (a & b,
//   a | b), CPUID leaf 1 (16), MAC (6) -> 0x114 the store id. Login 0x121
//   (the store id and 0x111's) -> 0x122, 0x123 -> 0x124 s8 (0 in), then the
//   time (0x134), the hot songs (0x411 -> 0x412), the notice (0x413 ->
//   0x416).
// - Members (two players p on a cabinet, versus is local): ID check 0x211,
//   sign-up 0x213, login 0x215, the profile 0x21b (2748 bytes) both ways,
//   play logs 0x231; rankings (normal and nonstop per difficulty, three
//   contests per period); event boards 0x271 / tickers 0x273; dragons
//   (board 14) and the world dragon (board 22).
//
// After igs-online (github.com/Puyodead1/igs-online)'s notes and server, a
// protocol reference (no licence: nothing of it copied). Its invented
// parts (which events run, rewards, dragons) are this loader's own: below.
// The boards' texts are the game's own samples (BoardInfo::SetFakeData).
//
// The server's files, in the game's online/pm3/: stores/<id>,
// members/<mid> (key=value, the profile in hex), ranks, dragons, marks,
// baselines (records), logs and book (what the cabinets report).

#ifdef _WIN32
#define __USE_MINGW_ANSI_STDIO 1 // %zu, %lld
#endif
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "igsOnline.h"
#include "../log/log.h"

#define MAX_FRAME 4096
#define PROFILE 2748 // 0x21b, 256 songs per array
#define ENTRY 68     // a ranking entry
#define BOARD 460
#define TICKER 272

// the profile (GameInfo::vGetPlayerDataFromNet): offsets in the message
#define P_MID 4
#define P_NAME 8 // 16, Big5 (13 used)
#define P_ROLE 24
#define P_LEVEL 25
#define P_EXP 26
#define P_TITLES 1826 // s8[40]: per title field, the best won (-1 none)
#define P_SONGS 1314  // u8[256]: hidden songs unlocked
#define P_CURSORS 1869
#define P_HOLIDAY_CURSORS 1924 // u32: holiday cursors hit (all events)
#define P_CLASS 1933           // the difficulty chosen (0..4)
#define P_LAST_SONG 1934       // u8[5]
#define P_TITLE 1939
#define P_SKILL 1944

// the event boards' kinds
#define DRAGON 14
#define DRAGON2 22

static void localNow(struct tm *tm)
{
    time_t t = time(NULL);
#ifdef _WIN32
    localtime_s(tm, &t);
#else
    localtime_r(&t, tm);
#endif
}

#define LIST(T)                                                                                                \
    struct                                                                                                     \
    {                                                                                                          \
        T *items;                                                                                              \
        size_t count, capacity;                                                                                \
    }
#define PUSH(list, value)                                                                                      \
    do                                                                                                         \
    {                                                                                                          \
        if ((list).count == (list).capacity)                                                                   \
        {                                                                                                      \
            (list).capacity = (list).capacity ? (list).capacity * 2 : 64;                                     \
            (list).items = realloc((list).items, (list).capacity * sizeof(*(list).items));                     \
        }                                                                                                      \
        (list).items[(list).count++] = (value);                                                                \
    } while (0)

typedef struct
{
    int id;
    uint8_t cpuid[16], mac[6];
    int versions[4];
    int country, province, region, storeNo, coins;
    uint8_t name[24];
    int hasInfo;
} Store;

typedef struct
{
    int mid, store;
    char login[17], password[17];
    uint8_t profile[PROFILE];
} Member;

typedef struct
{
    int32_t kind, cls, mid, value, combo, stages, song, store;
    int32_t period; // the board's first day, yyyymmdd (0: all time)
    int32_t time;
} Rank;

typedef struct
{
    int32_t id, board, period, cls, kind, hp, maxHp, store, finder, catcher, caught;
    uint8_t name[16];
} Dragon;

typedef struct
{
    int32_t mid, board, period, cls, kind, state, dragon, time;
} Mark;

typedef struct
{
    int32_t mid, kind, period, value;
} Baseline;

typedef struct
{
    int32_t song, time;
} Played;

static LIST(Store) stores;
static LIST(Member *) members;
static LIST(Rank) ranks;
static LIST(Dragon) dragons;
static LIST(Mark) marks;
static LIST(Baseline) baselines;
static LIST(Played) played;

// ---------------------------------------------------------------------------
// The game's sample boards and tickers (its own texts).

static uint8_t boardTexts[25][256], tickerTexts[25][128], noEventTicker[128];
static int boardSongs[25][5];

// ---------------------------------------------------------------------------
// The events (this loader's own; igs-online's are invented too). Two boards
// run at a time, all month: a holiday on its days (New Year, Labour Day,
// ... as below), else the month's pair from a rotation through the game's
// other boards. The Knights' contest song: from the game's new-song list.

typedef struct
{
    int kind, fromMonth, fromDay, toMonth, toDay;
} Holiday;

static const Holiday holidays[] = {
    {1, 1, 1, 1, 15},   {2, 4, 28, 5, 7},   {3, 6, 1, 6, 15},  {4, 2, 7, 2, 21},   {5, 9, 10, 9, 25},
    {6, 10, 1, 10, 7},  {7, 11, 4, 11, 14}, {8, 12, 15, 12, 31}, {9, 5, 28, 6, 3}, {10, 3, 1, 3, 10},
};
static const int rotation[][2] = {{13, 14}, {11, 22}, {12, 15}, {18, 20}, {16, 19}, {17, 21}};

// "歡迎光臨" (Big5)
static const char notice[] = "\xc5\x77\xaa\xef\xa5\xfa\xc1\x7b";
static const char *const dragonNames[10] = {
    "\xa4\xf5\xc0\x73", "\xa6\x42\xc0\x73", "\xb9\x70\xc0\x73", "\xad\xb7\xc0\x73", "\xa9\xa5\xc0\x73",
    "\xbc\x76\xc0\x73", "\xa5\xfa\xc0\x73", "\xb2\x57\xc0\x73", "\xbb\x41\xc0\x73", "\xaa\xf7\xc0\x73"};
static const char *const dragon2Names[3] = {"\xbb\xb7\xa5\x6a\xa5\xa8\xc0\x73", "\xa4\xd1\xaa\xc5\xa4\xa7\xb3\x44",
                                            "\xaf\x50\xb5\x4b\xa4\xa7\xa4\xfd"};
#define DRAGON_HP 100
#define DRAGON_HP_SPECIAL 20 // kind 9: the game's 20-point dragon
#define DRAGON_DIVISOR 10000 // a stage's score / this: the damage
#define DRAGON2_HP 500
#define DRAGON2_DIVISOR 5000

// rewards: holiday titles (field 24 + kind) at these hits during the
// event, contest titles (fields 36..38) at these places, the Knight cursor
// (2) for taking part in its contest, the chick cursors (4, 5) for a sign-up
// while board 18 runs, the dragon title (field 35) at 7 and 10 caught in a
// difficulty, the dragon songs (150..158) a pair per full difficulty
static const int holidayCounts[2] = {30, 200};
static const int contestPlaces[3][4] = {{100, 50, 10, 1}, {100, 50, 10, 1}, {50, 10, 3, 1}};

static int today(void)
{
    struct tm tm;
    localNow(&tm);
    return (tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
}

static int holidayOn(int kind, int day)
{
    int md = day % 10000;
    for (size_t i = 0; i < sizeof(holidays) / sizeof(holidays[0]); i++)
        if (holidays[i].kind == kind)
        {
            int a = holidays[i].fromMonth * 100 + holidays[i].fromDay, b = holidays[i].toMonth * 100 + holidays[i].toDay;
            return a <= md && md <= b;
        }
    return 0;
}

// the boards running today (kinds; 0: none)
static void activeBoards(int out[2])
{
    int day = today(), month = day / 100 % 100;
    const int *pair = rotation[(month - 1) % (int)(sizeof(rotation) / sizeof(rotation[0]))];
    out[0] = pair[0];
    out[1] = pair[1];
    for (int k = 1; k <= 10; k++)
        if (holidayOn(k, day))
            out[1] = k;
}

static int running(int kind)
{
    int active[2];
    activeBoards(active);
    return kind && (active[0] == kind || active[1] == kind);
}

// a board's days: a holiday's, else this month
static void boardDates(int kind, int *from, int *to)
{
    int day = today(), year = day / 10000, month = day / 100 % 100;
    static const int lengths[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int last = lengths[month - 1] + (month == 2 && year % 4 == 0 && (year % 100 || year % 400 == 0));
    *from = year * 10000 + month * 100 + 1;
    *to = year * 10000 + month * 100 + last;
    for (size_t i = 0; i < sizeof(holidays) / sizeof(holidays[0]); i++)
        if (holidays[i].kind == kind)
        {
            *from = year * 10000 + holidays[i].fromMonth * 100 + holidays[i].fromDay;
            *to = year * 10000 + holidays[i].toMonth * 100 + holidays[i].toDay;
        }
}

static int period(int kind)
{
    int from, to;
    boardDates(kind, &from, &to);
    return from;
}

static int contestSong(void)
{
    int month = today() / 100 % 100, n = 0;
    for (int i = 0; i < 5; i++)
        n += boardSongs[19][i] > 0;
    return n ? boardSongs[19][(month - 1) % n] : 1;
}

// ---------------------------------------------------------------------------
// Files.

static void storeSave(const Store *s)
{
    IgsBuf b = {0};
    char name[64];
    kvPutHex(&b, "cpuid", s->cpuid, 16);
    kvPutHex(&b, "mac", s->mac, 6);
    for (int i = 0; i < 4; i++)
    {
        snprintf(name, sizeof(name), "version%d", i);
        kvPutInt(&b, name, s->versions[i]);
    }
    kvPutInt(&b, "info", s->hasInfo);
    kvPutInt(&b, "country", s->country);
    kvPutInt(&b, "province", s->province);
    kvPutInt(&b, "region", s->region);
    kvPutInt(&b, "store_no", s->storeNo);
    kvPutInt(&b, "coins", s->coins);
    kvPutHex(&b, "name", s->name, sizeof(s->name));
    snprintf(name, sizeof(name), "pm3/stores/%d", s->id);
    igsOnlineSave(name, b.data, b.length);
    bufFree(&b);
}

static Store *storeById(int id)
{
    for (size_t i = 0; i < stores.count; i++)
        if (stores.items[i].id == id)
            return &stores.items[i];
    return NULL;
}

static void memberSave(const Member *m)
{
    IgsBuf b = {0};
    char name[64];
    kvPutText(&b, "login", m->login);
    kvPutText(&b, "password", m->password);
    kvPutInt(&b, "store", m->store);
    kvPutHex(&b, "profile", m->profile, PROFILE);
    snprintf(name, sizeof(name), "pm3/members/%d", m->mid);
    igsOnlineSave(name, b.data, b.length);
    bufFree(&b);
}

static Member *memberById(int mid)
{
    for (size_t i = 0; i < members.count; i++)
        if (members.items[i]->mid == mid)
            return members.items[i];
    return NULL;
}

static Member *memberByLogin(const char *login)
{
    for (size_t i = 0; i < members.count; i++)
        if (!strcmp(members.items[i]->login, login))
            return members.items[i];
    return NULL;
}

#define SAVE_LIST(file, list) igsOnlineSave(file, (list).items, (list).count * sizeof(*(list).items))

// ---------------------------------------------------------------------------
// Rankings: kinds 0 normal, 1 nonstop (per difficulty, all time); 2 the
// Knights' contest (board 13, best score on its song), 3 the score contest
// (board 11, total), 4 the combo contest (board 12, best combo), per period.

static const int contestBoard[5] = {0, 0, 13, 11, 12};

static void rankKey(int kind, int cls, int *outClass, int *outPeriod)
{
    if (kind <= 1)
    {
        *outClass = cls % 5;
        *outPeriod = 0;
    }
    else
    {
        *outClass = 0;
        *outPeriod = period(contestBoard[kind]);
    }
}

static Rank *rankEntry(int kind, int cls, int per, int mid)
{
    for (size_t i = 0; i < ranks.count; i++)
    {
        Rank *r = &ranks.items[i];
        if (r->kind == kind && r->cls == cls && r->period == per && r->mid == mid)
            return r;
    }
    return NULL;
}

static int rankBefore(const Rank *a, const Rank *b)
{
    return a->value > b->value || (a->value == b->value && a->time < b->time);
}

static int place(int kind, int cls, int per, int mid)
{
    Rank *e = rankEntry(kind, cls, per, mid);
    if (!e)
        return 0;
    int n = 1;
    for (size_t i = 0; i < ranks.count; i++)
    {
        Rank *r = &ranks.items[i];
        n += r->kind == kind && r->cls == cls && r->period == per && rankBefore(r, e);
    }
    return n;
}

static int rankOrder(const void *a, const void *b)
{
    const Rank *x = *(Rank *const *)a, *y = *(Rank *const *)b;
    return rankBefore(x, y) ? -1 : rankBefore(y, x) ? 1 : 0;
}

// a board's entries from a place (the caller frees)
static Rank **board(int kind, int cls, int per, int start, int n, int *count)
{
    Rank **all = malloc((ranks.count + 1) * sizeof(*all));
    int m = 0;
    for (size_t i = 0; i < ranks.count; i++)
    {
        Rank *r = &ranks.items[i];
        if (r->kind == kind && r->cls == cls && r->period == per)
            all[m++] = r;
    }
    qsort(all, (size_t)m, sizeof(*all), rankOrder);
    *count = 0;
    for (int i = start; i < m && *count < n; i++)
        all[(*count)++] = all[i];
    return all;
}

// ---------------------------------------------------------------------------
// The profile's rewards (this loader's events).

static void grantTitle(uint8_t *b, int field, int index)
{
    if ((int8_t)b[P_TITLES + field] < index)
        b[P_TITLES + field] = (uint8_t)index;
}

static int baseline(int mid, int kind, int per, int value)
{
    for (size_t i = 0; i < baselines.count; i++)
    {
        Baseline *x = &baselines.items[i];
        if (x->mid == mid && x->kind == kind && x->period == per)
            return x->value;
    }
    Baseline x = {mid, kind, per, value};
    PUSH(baselines, x);
    SAVE_LIST("pm3/baselines", baselines);
    return value;
}

static void rewards(int mid, uint8_t *b)
{
    for (int k = 1; k <= 10; k++)
    {
        if (!running(k))
            continue;
        int total = (int)(b[P_HOLIDAY_CURSORS] | b[P_HOLIDAY_CURSORS + 1] << 8 | b[P_HOLIDAY_CURSORS + 2] << 16 |
                          (uint32_t)b[P_HOLIDAY_CURSORS + 3] << 24);
        int hits = total - baseline(mid, k, period(k), total);
        for (int i = 0; i < 2; i++)
            if (hits >= holidayCounts[i])
                grantTitle(b, 24 + k, i);
    }
    for (int kind = 2; kind <= 4; kind++)
    {
        int boardKind = contestBoard[kind];
        if (!running(boardKind))
            continue;
        int p = place(kind, 0, period(boardKind), mid);
        if (!p)
            continue;
        int field = kind == 2 ? 38 : kind == 3 ? 36 : 37;
        const int *places = contestPlaces[kind == 2 ? 2 : kind == 3 ? 0 : 1];
        for (int i = 0; i < 4; i++)
            if (places[i] && p <= places[i])
                grantTitle(b, field, i);
        if (kind == 2)
            b[P_CURSORS + 2] = 1; // the Knight cursor
    }
    if (running(DRAGON))
    {
        int caught[5] = {0}, per = period(DRAGON), full = 0, best = 0;
        for (size_t i = 0; i < marks.count; i++)
        {
            const Mark *m = &marks.items[i];
            if (m->mid == mid && m->board == DRAGON && m->period == per && m->state == 8)
                caught[m->cls % 5]++;
        }
        for (int c = 0; c < 5; c++)
        {
            best = caught[c] > best ? caught[c] : best;
            full += caught[c] >= 7;
        }
        if (best >= 7)
            grantTitle(b, 35, 0);
        if (best >= 10)
            grantTitle(b, 35, 1);
        for (int i = 0; i < (full ? full * 2 - 1 : 0) && i < 9; i++)
            b[P_SONGS + 150 + i] = 1;
    }
}

// ---------------------------------------------------------------------------
// The links.

typedef struct
{
    IgsLink *link;
    enum
    {
        S_NEW,
        S_REGISTER,
        S_LOGIN,
        S_ONLINE
    } state;
    int store, versions[4];
    uint32_t a, b;
    int slots[2];          // the members playing, per player
    char reserved[2][17];  // sign-up: the ID kept by 0x211 until 0x213
    int offered[2][3];     // the dragons shown (board 14), per player and index
    int dragon2;           // the world dragon shown (board 22)
    int patch;             // pcli's link (port 9998)
} Cabinet;

static LIST(Cabinet *) cabinets;

static void cabinetSend(Cabinet *c, int cmd, const uint8_t *data, size_t n)
{
    uint8_t frame[MAX_FRAME];
    if (n + 8 > sizeof(frame))
    {
        log_error("IGS online: PM3 %#05x: %u bytes", cmd, (unsigned)n);
        return;
    }
    uint16_t crc = igsCrc16(data, n);
    frame[0] = (uint8_t)cmd;
    frame[1] = (uint8_t)(cmd >> 8);
    frame[2] = (uint8_t)n;
    frame[3] = (uint8_t)(n >> 8);
    frame[4] = (uint8_t)(n >> 16);
    frame[5] = (uint8_t)(n >> 24);
    if (n)
        memcpy(frame + 6, data, n);
    frame[6 + n] = (uint8_t)crc;
    frame[7 + n] = (uint8_t)(crc >> 8);
    if (igsOnlineVerbose)
        igsOnlineLog("%s <- %#05x, %zu bytes", igsLinkName(c->link), cmd, n);
    igsLinkSend(c->link, frame, n + 8);
}

static void sendBuf(Cabinet *c, int cmd, IgsBuf *b)
{
    cabinetSend(c, cmd, b->data, b->length);
    bufFree(b);
}

static void sendBytes2(Cabinet *c, int cmd, int a, int b)
{
    uint8_t x[2] = {(uint8_t)a, (uint8_t)b};
    cabinetSend(c, cmd, x, 2);
}

static int playing(int mid, Cabinet *self, int player)
{
    for (size_t i = 0; i < cabinets.count; i++)
    {
        Cabinet *c = cabinets.items[i];
        if (c->state != S_ONLINE)
            continue;
        for (int p = 0; p < 2; p++)
            if (c->slots[p] == mid && (c != self || p != player))
                return 1;
    }
    return 0;
}

static int reservedElsewhere(Cabinet *self, const char *login)
{
    for (size_t i = 0; i < cabinets.count; i++)
    {
        Cabinet *c = cabinets.items[i];
        if (c != self && (!strcmp(c->reserved[0], login) || !strcmp(c->reserved[1], login)))
            return 1;
    }
    return 0;
}

static void challenge(Cabinet *c, int cmd)
{
    igsRandom(&c->a, 4);
    igsRandom(&c->b, 4);
    IgsBuf b = {0};
    bufU32(&b, c->a);
    bufU32(&b, c->b);
    sendBuf(c, cmd, &b);
}

static int challengeOk(Cabinet *c, const uint8_t *reply)
{
    char want[17];
    snprintf(want, sizeof(want), "%08X%08X", c->a & c->b, c->a | c->b);
    return !memcmp(reply, want, 16);
}

static void pushTime(Cabinet *c)
{
    IgsBuf b = {0};
    bufU32(&b, (uint32_t)igsNow());
    bufU32(&b, 0);
    sendBuf(c, 0x134, &b);
}

static void cstr(char *out, const uint8_t *in, size_t n)
{
    size_t k = 0;
    while (k < n && in[k])
        k++;
    memcpy(out, in, k);
    out[k] = 0;
}

static void sendProfile(Cabinet *c, int p, Member *m)
{
    rewards(m->mid, m->profile);
    m->profile[0] = (uint8_t)p;
    m->store = c->store;
    memberSave(m);
    c->slots[p] = m->mid;
    cabinetSend(c, 0x21b, m->profile, PROFILE);
    igsOnlineLog("%s: player %d is member %d (level %d)", igsLinkName(c->link), p + 1, m->mid, m->profile[P_LEVEL]);
}

// 0x211: is this ID free? (sign-up) -> 0x212 p, 0 free / -2 taken
static void onIdQuery(Cabinet *c, IgsRd *r)
{
    int p = (int)rdU8(r) & 1;
    char login[17];
    cstr(login, rdRaw(r, 16), 16);
    if (!login[0] || memberByLogin(login) || reservedElsewhere(c, login))
    {
        sendBytes2(c, 0x212, p, -2);
        return;
    }
    snprintf(c->reserved[p], sizeof(c->reserved[p]), "%s", login);
    sendBytes2(c, 0x212, p, 0);
}

// 0x213: the password, nickname, role -> the new member's profile
static void onSignUp(Cabinet *c, IgsRd *r)
{
    int p = (int)rdU8(r) & 1, role;
    char password[17];
    uint8_t nick[16];
    cstr(password, rdRaw(r, 16), 16);
    memcpy(nick, rdRaw(r, 16), 16);
    role = (int)rdU8(r);
    if (!c->reserved[p][0] || memberByLogin(c->reserved[p]))
    {
        sendBytes2(c, 0x214, p, -1);
        return;
    }
    Member *m = calloc(1, sizeof(*m));
    m->mid = 1;
    for (size_t i = 0; i < members.count; i++)
        if (members.items[i]->mid >= m->mid)
            m->mid = members.items[i]->mid + 1;
    snprintf(m->login, sizeof(m->login), "%s", c->reserved[p]);
    snprintf(m->password, sizeof(m->password), "%s", password);
    m->store = c->store;
    // a new member: level 1, nothing won
    uint8_t *b = m->profile;
    b[P_MID] = (uint8_t)m->mid;
    b[P_MID + 1] = (uint8_t)(m->mid >> 8);
    b[P_MID + 2] = (uint8_t)(m->mid >> 16);
    b[P_MID + 3] = (uint8_t)(m->mid >> 24);
    size_t nickLength = 0;
    while (nickLength < 13 && nick[nickLength])
        nickLength++;
    memcpy(b + P_NAME, nick, nickLength);
    b[P_ROLE] = (uint8_t)(role & 3);
    b[P_LEVEL] = 1;
    memset(b + P_TITLES, 0xff, 40);
    b[P_SKILL] = 0xff;
    b[P_CURSORS] = 1; // the default cursor
    if (running(18))
        b[P_CURSORS + 4] = b[P_CURSORS + 5] = 1; // the chicks
    c->reserved[p][0] = 0;
    PUSH(members, m);
    igsOnlineLog("%s: new member %d (%s)", igsLinkName(c->link), m->mid, m->login);
    sendProfile(c, p, m);
}

// 0x215: ID, password -> the profile, or 0x216 p, -2 / -4 wrong ID or
// password, -6 already logged in
static void onMemberLogin(Cabinet *c, IgsRd *r)
{
    int p = (int)rdU8(r) & 1;
    char login[17], password[17];
    cstr(login, rdRaw(r, 16), 16);
    cstr(password, rdRaw(r, 16), 16);
    Member *m = memberByLogin(login);
    int error = !m ? -2 : strcmp(m->password, password) ? -4 : playing(m->mid, c, p) ? -6 : 0;
    if (!error)
    {
        sendProfile(c, p, m);
        return;
    }
    igsOnlineLog("%s: player %d login %s refused (%d)", igsLinkName(c->link), p + 1, login, error);
    sendBytes2(c, 0x216, p, error);
}

// 0x21b: the profile saved (the game's copy, its member id the server's)
static void onProfile(Cabinet *c, IgsRd *r)
{
    int p = r->length ? r->data[0] & 1 : 0;
    Member *m = c->slots[p] ? memberById(c->slots[p]) : NULL;
    if (!m || r->length < 8)
        return;
    int mid = (int)(r->data[4] | r->data[5] << 8 | r->data[6] << 16 | (uint32_t)r->data[7] << 24);
    if (mid != m->mid)
        return;
    uint8_t b[PROFILE] = {0};
    memcpy(b, r->data, r->length < PROFILE ? r->length : PROFILE);
    b[0] = 0;
    memcpy(b + P_MID, m->profile + P_MID, 4);
    rewards(m->mid, b);
    memcpy(m->profile, b, PROFILE);
    m->store = c->store;
    memberSave(m);
}

// 0x221 mode, 0x222 difficulty, 0x223 the last song: into the profile
static void onProfileByte(Cabinet *c, int cmd, IgsRd *r)
{
    int p = (int)rdU8(r) & 1, v = (int)rdU8(r);
    Member *m = c->slots[p] ? memberById(c->slots[p]) : NULL;
    if (!m || cmd == 0x221)
        return;
    if (cmd == 0x222)
        m->profile[P_CLASS] = (uint8_t)v;
    else
        m->profile[P_LAST_SONG + m->profile[P_CLASS] % 5] = (uint8_t)v;
    memberSave(m);
}

static void keepRecord(const char *file, Cabinet *c, int cmd, const uint8_t *data, size_t n)
{
    IgsBuf b = {0};
    bufU32(&b, (uint32_t)igsNow());
    bufU32(&b, (uint32_t)c->store);
    bufU16(&b, (uint32_t)cmd);
    bufU32(&b, (uint32_t)n);
    bufRaw(&b, data, n);
    igsOnlineAppend(file, b.data, b.length);
    bufFree(&b);
}

// 0x231: a play log (144 bytes): kept, its songs counted (the hot songs)
static void onPlayLog(Cabinet *c, IgsRd *r)
{
    keepRecord("pm3/logs", c, 0x231, r->data, r->length);
    uint8_t d[144] = {0};
    memcpy(d, r->data, r->length < 144 ? r->length : 144);
    int stages = d[13] + 1;
    for (int i = 0; i < stages && i < 6; i++)
    {
        Played x = {d[16 + 20 * i + 1], (int32_t)igsNow()};
        if (x.song)
        {
            PUSH(played, x);
            igsOnlineAppend("pm3/played", &x, sizeof(x));
        }
    }
}

// 0x232 -> 0x233: a result for a board (20 bytes: p, kind, difficulty,
// title; kinds 0, 1, 3, 4: +12 u32 total, +16 u16 combo, +18 stages; kind
// 2: +5 song, +8 u32 score) -> the place and best before (the game shows
// "new record")
static void onRankUpload(Cabinet *c, IgsRd *r)
{
    uint8_t d[20] = {0};
    memcpy(d, r->data, r->length < 20 ? r->length : 20);
    int p = d[0] & 1, kind = d[1], mid = c->slots[p];
    int songScore = (int)(d[8] | d[9] << 8 | d[10] << 16 | (uint32_t)d[11] << 24);
    int total = (int)(d[12] | d[13] << 8 | d[14] << 16 | (uint32_t)d[15] << 24);
    int combo = d[16] | d[17] << 8, stages = d[18];
    int oldPlace = 0, prev = 0;
    if (mid && kind <= 4)
    {
        int cls, per;
        rankKey(kind, d[2], &cls, &per);
        Rank *old = rankEntry(kind, cls, per, mid);
        oldPlace = place(kind, cls, per, mid);
        prev = old ? old->value : 0;
        int value = kind == 2 ? songScore : kind == 4 ? combo : total;
        if (kind == 2 && d[5] != contestSong())
            value = 0;
        if (value && (!old || value > old->value))
        {
            Rank x = {kind, cls, mid, value, combo, stages, kind == 2 ? d[5] : 0, c->store, per, (int32_t)igsNow()};
            if (old)
                *old = x;
            else
                PUSH(ranks, x);
            SAVE_LIST("pm3/ranks", ranks);
        }
    }
    uint8_t w[14] = {(uint8_t)p, (uint8_t)kind, (uint8_t)oldPlace, (uint8_t)(oldPlace >> 8)};
    int at = kind == 2 ? 4 : kind == 4 ? 12 : 8;
    w[at] = (uint8_t)prev;
    w[at + 1] = (uint8_t)(prev >> 8);
    if (kind != 4)
    {
        w[at + 2] = (uint8_t)(prev >> 16);
        w[at + 3] = (uint8_t)(prev >> 24);
    }
    cabinetSend(c, 0x233, w, sizeof(w));
}

// 0x234 -> 0x235: the member's place now
static void onRankPlace(Cabinet *c, IgsRd *r)
{
    int p = (int)rdU8(r) & 1, kind = (int)rdU8(r), mid = c->slots[p], n = 0;
    Member *m = mid ? memberById(mid) : NULL;
    if (m && kind <= 4)
    {
        int cls, per;
        rankKey(kind, m->profile[P_CLASS], &cls, &per);
        n = place(kind, cls, per, mid);
    }
    uint8_t w[4] = {(uint8_t)p, (uint8_t)kind, (uint8_t)n, (uint8_t)(n >> 8)};
    cabinetSend(c, 0x235, w, 4);
}

static void putU32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// one ranking entry as the game's table holds it (72: 4 bytes, then the 68
// the 0x29x messages send): +4 member, place, country, province, u16
// level, +16 store name, +32 u16 combo, stages, +40 nickname, +56 title,
// +60 u32 value, u16 combo shown (kind 4: the value), +66 song
static void entry(uint8_t t[ENTRY + 4], const Rank *e, int placeNow, int kind)
{
    memset(t, 0, ENTRY + 4);
    Member *m = e ? memberById(e->mid) : NULL;
    if (!m)
        return;
    Store *s = storeById(e->store);
    putU32(t + 4, (uint32_t)e->mid);
    putU32(t + 8, (uint32_t)placeNow);
    t[12] = (uint8_t)(s && s->hasInfo ? s->country : 0);
    t[13] = (uint8_t)(s && s->hasInfo ? s->province : 0);
    t[14] = m->profile[P_LEVEL];
    if (s && s->hasInfo && s->name[0])
        memcpy(t + 16, s->name, 15);
    else
        memcpy(t + 16, "IGS Online", 10);
    t[32] = (uint8_t)e->combo;
    t[33] = (uint8_t)(e->combo >> 8);
    t[34] = (uint8_t)e->stages;
    memcpy(t + 40, m->profile + P_NAME, 15);
    t[56] = m->profile[P_TITLE];
    putU32(t + 60, (uint32_t)e->value);
    int shown = kind == 4 ? e->value : e->combo;
    shown = shown > 0xffff ? 0xffff : shown;
    t[64] = (uint8_t)shown;
    t[65] = (uint8_t)(shown >> 8);
    t[66] = (uint8_t)e->song;
}

// five entries from a place: layout 68 (the table's), 64 (0x29x: from +4),
// 60 (0x242 / 0x244, an older page)
static void page(IgsBuf *b, int kind, int cls, int start, int layout)
{
    int per, n;
    rankKey(kind, cls, &cls, &per);
    Rank **rows = board(kind, cls, per, start, 5, &n);
    for (int i = 0; i < 5; i++)
    {
        uint8_t t[ENTRY + 4];
        entry(t, i < n ? rows[i] : NULL, start + i + 1, kind);
        if (layout == 68)
            bufRaw(b, t, ENTRY);
        else if (layout == 64)
            bufRaw(b, t + 4, ENTRY);
        else
        {
            uint8_t w[60] = {0};
            memcpy(w + 4, t + 4, 8);
            w[12] = t[13];
            memcpy(w + 14, t + 14, 2);
            memcpy(w + 16, t + 16, 16);
            memcpy(w + 32, t + 40, 16);
            w[48] = t[56];
            memcpy(w + 52, t + 60, 4);
            w[56] = t[64];
            bufRaw(b, w, 60);
        }
    }
    free(rows);
}

// 0x291 / 0x293 (kinds 0, 1: difficulty, pad, u16 start) and 0x295 / 0x297
// / 0x299 (kinds 2..4: u16 start) -> +1: the request's head, 5 entries
static void onRankList(Cabinet *c, int cmd, IgsRd *r)
{
    int kind = (cmd - 0x291) / 2;
    uint8_t d[4] = {0};
    memcpy(d, r->data, r->length < 4 ? r->length : 4);
    IgsBuf b = {0};
    if (kind <= 1)
    {
        int start = d[2] | d[3] << 8;
        bufU8(&b, d[0]);
        bufU8(&b, 0);
        bufU16(&b, (uint32_t)start);
        page(&b, kind, d[0], start, 64);
    }
    else
    {
        int start = d[0] | d[1] << 8;
        bufU16(&b, (uint32_t)start);
        bufU16(&b, 0);
        page(&b, kind, 0, start, 64);
    }
    sendBuf(c, cmd + 1, &b);
}

// 0x241 / 0x243 (kinds 0, 1) and 0x245 / 0x247 / 0x249 (kinds 2..4): the
// older pages (no caller in the game), answered
static void onRankOld(Cabinet *c, int cmd, IgsRd *r)
{
    uint8_t d[4] = {0};
    memcpy(d, r->data, r->length < 4 ? r->length : 4);
    IgsBuf b = {0};
    if (cmd <= 0x243)
    {
        int start = d[2] | d[3] << 8;
        bufU8(&b, d[0]);
        bufU8(&b, 0);
        bufU16(&b, (uint32_t)start);
        page(&b, (cmd - 0x241) / 2, d[0], start, 60);
    }
    else
    {
        int start = d[0] | d[1] << 8;
        bufU16(&b, (uint32_t)start);
        bufU16(&b, 0);
        page(&b, 2 + (cmd - 0x245) / 2, 0, start, 68);
    }
    sendBuf(c, cmd + 1, &b);
}

// 0x251..0x259 -> +1: the nicknames of up to 50 places (the tower)
static void onRankNames(Cabinet *c, int cmd, IgsRd *r)
{
    int kind = (cmd - 0x251) / 2, cls = 0, start, n, per, count;
    uint8_t d[6] = {0};
    memcpy(d, r->data, r->length < 6 ? r->length : 6);
    if (kind <= 1)
    {
        cls = d[0];
        start = d[2] | d[3] << 8;
        n = d[4] | d[5] << 8;
    }
    else
    {
        start = d[0] | d[1] << 8;
        n = d[2] | d[3] << 8;
    }
    n = !n || n > 50 ? 50 : n;
    int c2;
    rankKey(kind, cls, &c2, &per);
    Rank **rows = board(kind, c2, per, start, n, &count);
    IgsBuf b = {0};
    if (kind <= 1)
    {
        bufU8(&b, (uint32_t)cls);
        bufU8(&b, 0);
    }
    bufU16(&b, (uint32_t)start);
    bufU16(&b, (uint32_t)count);
    for (int i = 0; i < count; i++)
    {
        Member *m = memberById(rows[i]->mid);
        bufStr(&b, m ? m->profile + P_NAME : NULL, m ? 15 : 0, 16);
    }
    free(rows);
    sendBuf(c, cmd + 1, &b);
}

// ---------------------------------------------------------------------------
// Boards (460 bytes) and tickers (272): +4 kind, +6 u16 / +8 / +9 the first
// day, +10 / +12 / +13 the last, +14 char[256] text, +270..272 1, 2, 0
// (the game's samples), +276 10 x {u8, u8, pad, u32 value}, +356 10 x {u32
// level, u32}, +436 u8[10] songs (0xff ends) or the contest's song.

static void boardMake(uint8_t b[BOARD], int kind)
{
    memset(b, 0, BOARD);
    if (!kind)
        return;
    int from, to;
    boardDates(kind, &from, &to);
    b[4] = (uint8_t)kind;
    b[6] = (uint8_t)(from / 10000);
    b[7] = (uint8_t)(from / 10000 >> 8);
    b[8] = (uint8_t)(from / 100 % 100);
    b[9] = (uint8_t)(from % 100);
    b[10] = (uint8_t)(to / 10000);
    b[11] = (uint8_t)(to / 10000 >> 8);
    b[12] = (uint8_t)(to / 100 % 100);
    b[13] = (uint8_t)(to % 100);
    char text[300];
    if (kind == 13)
        snprintf(text, sizeof(text), (const char *)boardTexts[13], contestSong());
    else
        snprintf(text, sizeof(text), "%s", (const char *)boardTexts[kind]);
    memcpy(b + 14, text, strlen(text) < 255 ? strlen(text) : 255);
    b[270] = 1;
    b[271] = 2;
    if (kind == 15 || kind == 16 || kind == 17 || kind == 21)
        putU32(b + 280, 150); // the EXP rate on the festival's songs
    else if (kind == 18)
        putU32(b + 280, 200); // a new member's EXP bonus
    else if (kind == 20)
    {
        static const int levels[5][2] = {{5, 100}, {10, 200}, {20, 400}, {30, 600}, {40, 800}};
        for (int i = 0; i < 5; i++)
        {
            putU32(b + 276 + 8 * i + 4, (uint32_t)levels[i][1]);
            putU32(b + 356 + 8 * i, (uint32_t)levels[i][0]);
        }
    }
    if (kind == 13)
        b[436] = (uint8_t)contestSong();
    else if (kind == 19 || kind == 21 || kind == 24)
    {
        int n = 0;
        for (int i = 0; i < 5; i++)
            if (boardSongs[kind][i] > 0)
                b[436 + n++] = (uint8_t)boardSongs[kind][i];
        memset(b + 436 + n, 0xff, (size_t)(10 - n));
    }
}

static void onBoards(Cabinet *c)
{
    int active[2];
    activeBoards(active);
    uint8_t b[2 * BOARD];
    boardMake(b, active[0]);
    boardMake(b + BOARD, active[1]);
    cabinetSend(c, 0x272, b, sizeof(b));
}

static void onTickers(Cabinet *c)
{
    int active[2];
    activeBoards(active);
    uint8_t t[4 * TICKER] = {0}, b[BOARD];
    int n = 0;
    for (int i = 0; i < 2; i++)
    {
        boardMake(b, active[i]);
        memcpy(t + TICKER * n, b, TICKER);
        const uint8_t *text = tickerTexts[active[i]];
        if (text[0])
        {
            memset(t + TICKER * n + 14, 0, 256);
            memcpy(t + TICKER * n + 14, text, strnlen((const char *)text, 127));
        }
        n++;
    }
    cabinetSend(c, 0x274, t, sizeof(t));
}

static void onHotSongs(Cabinet *c)
{
    // the most played of 30 days, else the game's new songs
    uint8_t b[257] = {0};
    int counts[256] = {0};
    int64_t since = igsNow() - 30 * 86400;
    for (size_t i = 0; i < played.count; i++)
        if (played.items[i].time >= since && played.items[i].song > 0 && played.items[i].song < 256)
            counts[played.items[i].song]++;
    int n = 0;
    while (n < 20)
    {
        int best = 0;
        for (int s = 1; s < 256; s++)
            if (counts[s] > counts[best])
                best = s;
        if (!counts[best])
            break;
        b[1 + n++] = (uint8_t)best;
        counts[best] = 0;
    }
    for (int k = 19; !n && k <= 24; k += 5)
        for (int i = 0; i < 5; i++)
            if (boardSongs[k][i] > 0 && boardSongs[k][i] < 256)
                b[1 + n++] = (uint8_t)boardSongs[k][i];
    b[0] = (uint8_t)n;
    cabinetSend(c, 0x412, b, sizeof(b));
}

static void onNotice(Cabinet *c)
{
    uint8_t b[256];
    size_t n = strlen(notice);
    b[0] = (uint8_t)n;
    memcpy(b + 1, notice, n);
    cabinetSend(c, 0x416, b, n + 1);
}

// ---------------------------------------------------------------------------
// Dragons (board 14): up to three in song select per difficulty, shared by
// every cabinet; kind 0..8 its song (141..149), 9 the 20-point dragon. A
// stage's score / DRAGON_DIVISOR is the damage. Grades: 1 seen, 5 fought,
// 8 caught, 9 lost (caught by another).

static Dragon *dragonById(int id)
{
    for (size_t i = 0; i < dragons.count; i++)
        if (dragons.items[i].id == id)
            return &dragons.items[i];
    return NULL;
}

static int dragonsAlive(int boardKind, int per, int cls, Dragon **out, int max)
{
    int n = 0;
    for (size_t i = 0; i < dragons.count && n < max; i++)
    {
        Dragon *d = &dragons.items[i];
        if (d->board == boardKind && d->period == per && (cls < 0 || d->cls == cls) && !d->catcher)
            out[n++] = d;
    }
    return n;
}

static Dragon *dragonAdd(int boardKind, int per, int cls, int kind, int hp, const char *name, int store, int finder)
{
    Dragon d = {0};
    d.id = 1;
    for (size_t i = 0; i < dragons.count; i++)
        if (dragons.items[i].id >= d.id)
            d.id = dragons.items[i].id + 1;
    d.board = boardKind;
    d.period = per;
    d.cls = cls;
    d.kind = kind;
    d.hp = d.maxHp = hp;
    d.store = store;
    d.finder = finder;
    snprintf((char *)d.name, sizeof(d.name), "%s", name);
    PUSH(dragons, d);
    SAVE_LIST("pm3/dragons", dragons);
    return &dragons.items[dragons.count - 1];
}

// a member's grade for a dragon: the higher kept (8 caught over all; 9
// lost only over 1..7)
static void mark(int mid, int boardKind, int per, int cls, int kind, int state, int dragon)
{
    Mark *m = NULL;
    for (size_t i = 0; i < marks.count && !m; i++)
    {
        Mark *x = &marks.items[i];
        if (x->mid == mid && x->board == boardKind && x->period == per && x->cls == cls && x->kind == kind)
            m = x;
    }
    if (m && (m->state == 8 || (state != 8 && m->state >= state)))
        return;
    Mark x = {mid, boardKind, per, cls, kind, state, dragon, (int32_t)igsNow()};
    if (m)
        *m = x;
    else
        PUSH(marks, x);
    SAVE_LIST("pm3/marks", marks);
}

static void caught(Dragon *d, int mid, int boardKind)
{
    d->catcher = mid ? mid : -1;
    d->caught = (int32_t)igsNow();
    SAVE_LIST("pm3/dragons", dragons);
    if (mid)
        mark(mid, boardKind, d->period, d->cls, d->kind, 8, d->id);
    for (size_t i = 0; i < marks.count; i++)
        if (marks.items[i].dragon == d->id && marks.items[i].mid != mid)
            mark(marks.items[i].mid, boardKind, d->period, d->cls, d->kind, 9, d->id);
    igsOnlineLog("dragon %d caught by member %d", d->id, mid);
}

static int playerClass(Cabinet *c, int p)
{
    Member *m = c->slots[p] ? memberById(c->slots[p]) : NULL;
    return m ? m->profile[P_CLASS] % 5 : 0;
}

static Dragon *offerDragon(Cabinet *c, int p, int index)
{
    if (!running(DRAGON))
        return NULL;
    int per = period(DRAGON), cls = playerClass(c, p);
    Dragon *alive[3];
    int n = dragonsAlive(DRAGON, per, cls, alive, 3);
    while (n <= index && n < 3)
    {
        int kind = rand() % 10;
        dragonAdd(DRAGON, per, cls, kind, kind == 9 ? DRAGON_HP_SPECIAL : DRAGON_HP, dragonNames[kind], c->store,
                  c->slots[p]);
        n = dragonsAlive(DRAGON, per, cls, alive, 3);
    }
    if (index >= n)
        return NULL;
    c->offered[p][index] = alive[index]->id;
    if (c->slots[p])
        mark(c->slots[p], DRAGON, per, cls, alive[index]->kind, 1, alive[index]->id);
    return alive[index];
}

// a dragon (80 bytes): +0 u32 present, +5 kind, +8 u32 points left, +24
// province, +44 name, +60 its finder
static void dragonRecord(uint8_t r[80], const Dragon *d)
{
    memset(r, 0, 80);
    if (!d)
        return;
    Store *s = storeById(d->store);
    Member *finder = d->finder ? memberById(d->finder) : NULL;
    putU32(r, 1);
    r[5] = (uint8_t)d->kind;
    putU32(r + 8, (uint32_t)d->hp);
    r[24] = (uint8_t)(s && s->hasInfo ? s->province : 0);
    memcpy(r + 44, d->name, 15);
    if (finder)
        memcpy(r + 60, finder->profile + P_NAME, 15);
}

// 0x283 (p, index) / 0x286 (index) / 0x289 (p, index) -> +1
static void onDragon(Cabinet *c, int cmd, IgsRd *r)
{
    int p = 0, index;
    if (cmd == 0x286)
        index = (int)rdU8(r);
    else
    {
        p = (int)rdU8(r) & 1;
        index = (int)rdU8(r);
    }
    uint8_t b[84] = {(uint8_t)(cmd == 0x286 ? index : p), (uint8_t)(cmd == 0x286 ? 0 : index)};
    dragonRecord(b + 4, offerDragon(c, p, index % 3));
    cabinetSend(c, cmd + 1, b, sizeof(b));
}

// 0x285 / 0x28b (p, index, pad, u32 score), 0x288 (index, pad, u32)
static void onDragonDamage(Cabinet *c, int cmd, IgsRd *r)
{
    uint8_t d[8] = {0};
    memcpy(d, r->data, r->length < 8 ? r->length : 8);
    int p = cmd == 0x288 ? 0 : d[0] & 1, index = (cmd == 0x288 ? d[0] : d[1]) % 3;
    int value = (int)(d[4] | d[5] << 8 | d[6] << 16 | (uint32_t)d[7] << 24);
    Dragon *dragon = c->offered[p][index] ? dragonById(c->offered[p][index]) : NULL;
    c->offered[p][index] = 0;
    if (!dragon || dragon->catcher)
        return;
    int damage = value ? (value + DRAGON_DIVISOR - 1) / DRAGON_DIVISOR : 0;
    dragon->hp = dragon->hp > damage ? dragon->hp - damage : 0;
    SAVE_LIST("pm3/dragons", dragons);
    int mid = c->slots[p];
    if (mid)
        mark(mid, DRAGON, dragon->period, dragon->cls, dragon->kind, 5, dragon->id);
    if (!dragon->hp)
        caught(dragon, mid, DRAGON);
}

static void onDragonDrop(Cabinet *c, int cmd, IgsRd *r)
{
    int index = r->length ? r->data[0] % 3 : 0;
    if (cmd == 0x2a6)
        c->dragon2 = 0;
    else
        c->offered[0][index] = c->offered[1][index] = 0;
}

// 0x281 -> 0x282: the player's dragons (5 difficulties x 10 kinds x {u32
// present, u8 grade, pad, u32 time})
static void onDragonList(Cabinet *c, IgsRd *r)
{
    int p = (int)rdU8(r) & 1, mid = c->slots[p], per = period(DRAGON);
    uint8_t w[604] = {(uint8_t)p};
    for (size_t i = 0; mid && i < marks.count; i++)
    {
        const Mark *m = &marks.items[i];
        if (m->mid != mid || m->board != DRAGON || m->period != per)
            continue;
        int o = 4 + 120 * (m->cls % 5) + 12 * (m->kind % 10);
        putU32(w + o, 1);
        w[o + 4] = (uint8_t)m->state;
        putU32(w + o + 8, (uint32_t)m->time);
    }
    cabinetSend(c, 0x282, w, sizeof(w));
}

// the world dragon (board 22): one at a time, groups 2..4 of three
static Dragon *worldDragon(Cabinet *c)
{
    if (!running(DRAGON2))
        return NULL;
    int per = period(DRAGON2);
    Dragon *alive[1];
    if (dragonsAlive(DRAGON2, per, -1, alive, 1))
        return alive[0];
    int n = 0;
    for (size_t i = 0; i < dragons.count; i++)
        n += dragons.items[i].board == DRAGON2 && dragons.items[i].period == per;
    return dragonAdd(DRAGON2, per, 2 + n / 10 % 3, n % 10, DRAGON2_HP, dragon2Names[n % 3], c->store, 0);
}

// 0x2a3 (p, 2) -> 0x2a4: p, pad, 68 {+0 present, +5 kind, +8 points, +20
// country, +48 name}
static void onDragon2(Cabinet *c, IgsRd *r)
{
    int p = (int)rdU8(r) & 1;
    Dragon *d = worldDragon(c);
    uint8_t b[72] = {(uint8_t)p};
    if (d)
    {
        Store *s = storeById(d->store);
        putU32(b + 4, 1);
        b[9] = (uint8_t)d->kind;
        putU32(b + 12, (uint32_t)d->hp);
        b[24] = (uint8_t)(s && s->hasInfo ? s->country : 0);
        memcpy(b + 52, d->name, 15);
        c->dragon2 = d->id;
        if (c->slots[p])
            mark(c->slots[p], DRAGON2, d->period, d->cls, d->kind, 1, d->id);
    }
    cabinetSend(c, 0x2a4, b, sizeof(b));
}

// 0x2a5 (p, pad, u32 score)
static void onDragon2Damage(Cabinet *c, IgsRd *r)
{
    uint8_t d[8] = {0};
    memcpy(d, r->data, r->length < 8 ? r->length : 8);
    int p = d[0] & 1, value = (int)(d[4] | d[5] << 8 | d[6] << 16 | (uint32_t)d[7] << 24);
    Dragon *dragon = c->dragon2 ? dragonById(c->dragon2) : NULL;
    c->dragon2 = 0;
    if (!dragon || dragon->catcher)
        return;
    int damage = value ? (value + DRAGON2_DIVISOR - 1) / DRAGON2_DIVISOR : 0;
    dragon->hp = dragon->hp > damage ? dragon->hp - damage : 0;
    SAVE_LIST("pm3/dragons", dragons);
    int mid = c->slots[p];
    if (mid)
        mark(mid, DRAGON2, dragon->period, dragon->cls, dragon->kind, 5, dragon->id);
    if (!dragon->hp)
        caught(dragon, mid, DRAGON2);
}

// 0x2a1 (p, page 2..4) -> 0x2a2: p, page, pad, the group's three caught
// dragons {+0 present, +5 slot, +6 grade, +20 country, +48 catcher, +64
// u32 time}
static void onDragon2Page(Cabinet *c, IgsRd *r)
{
    int p = (int)rdU8(r) & 1, pageNo = (int)rdU8(r), mid = c->slots[p], per = period(DRAGON2);
    uint8_t w[208] = {(uint8_t)p, (uint8_t)pageNo};
    Dragon *done[3];
    int n = 0;
    for (size_t i = dragons.count; i-- > 0 && n < 3;)
    {
        Dragon *d = &dragons.items[i];
        if (d->board == DRAGON2 && d->period == per && d->cls == pageNo && d->catcher)
            done[n++] = d;
    }
    for (int i = 0; i < n; i++)
    {
        int o = 4 + 68 * i;
        Member *catcher = done[i]->catcher > 0 ? memberById(done[i]->catcher) : NULL;
        Store *s = catcher ? storeById(catcher->store) : NULL;
        putU32(w + o, 1);
        w[o + 5] = (uint8_t)(done[i]->kind % 10);
        w[o + 6] = done[i]->catcher == mid ? 8 : 9;
        w[o + 20] = (uint8_t)(s && s->hasInfo ? s->country : 0);
        if (catcher)
            memcpy(w + o + 48, catcher->profile + P_NAME, 15);
        putU32(w + o + 64, (uint32_t)done[i]->caught);
    }
    cabinetSend(c, 0x2a2, w, sizeof(w));
}

// 0x139: the operator's store choice (36 bytes: country, province, u16
// region, u32 store, char[24] name, coins)
static void onStoreInfo(Cabinet *c, IgsRd *r)
{
    Store *s = storeById(c->store);
    if (!s)
        return;
    uint8_t d[36] = {0};
    memcpy(d, r->data, r->length < 36 ? r->length : 36);
    s->country = d[0];
    s->province = d[1];
    s->region = d[2] | d[3] << 8;
    s->storeNo = (int)(d[4] | d[5] << 8 | d[6] << 16 | (uint32_t)d[7] << 24);
    memcpy(s->name, d + 8, 24);
    s->coins = d[32];
    s->hasInfo = 1;
    storeSave(s);
}

// ---------------------------------------------------------------------------

static int onMessage(Cabinet *c, int cmd, IgsRd *r)
{
    if (igsOnlineVerbose)
        igsOnlineLog("%s -> %#05x, %zu bytes", igsLinkName(c->link), cmd, r->length);
    if (c->patch)
    {
        // pcli: "nothing newer"
        if (cmd == 0x311)
            challenge(c, 0x312);
        else if (cmd == 0x313)
        {
            uint8_t none[4] = {0};
            cabinetSend(c, 0x331, none, 4);
        }
        else if (cmd == 0x332)
        {
            uint8_t no = 0xff;
            cabinetSend(c, 0x333, &no, 1);
        }
        return 1;
    }
    if (c->state == S_NEW)
    {
        if (cmd == 0x111)
        {
            for (int i = 0; i < 4; i++)
                c->versions[i] = (int)rdU16(r);
            challenge(c, 0x112);
            c->state = S_REGISTER;
            return 1;
        }
        if (cmd == 0x121)
        {
            c->store = (int)rdU32(r);
            for (int i = 0; i < 4; i++)
                c->versions[i] = (int)rdU16(r);
            challenge(c, 0x122);
            c->state = S_LOGIN;
            return 1;
        }
        return 0;
    }
    if (c->state == S_REGISTER || c->state == S_LOGIN)
    {
        int want = c->state == S_REGISTER ? 0x113 : 0x123;
        if (cmd != want || r->length < 38)
            return 0;
        int ok = challengeOk(c, r->data);
        const uint8_t *cpuid = r->data + 16, *mac = r->data + 32;
        if (c->state == S_REGISTER)
        {
            int id = 0;
            if (ok)
            {
                for (size_t i = 0; i < stores.count && !id; i++)
                    if (!memcmp(stores.items[i].cpuid, cpuid, 16) && !memcmp(stores.items[i].mac, mac, 6))
                        id = stores.items[i].id;
                if (!id)
                {
                    Store s = {0};
                    s.id = 1;
                    for (size_t i = 0; i < stores.count; i++)
                        if (stores.items[i].id >= s.id)
                            s.id = stores.items[i].id + 1;
                    memcpy(s.cpuid, cpuid, 16);
                    memcpy(s.mac, mac, 6);
                    memcpy(s.versions, c->versions, sizeof(s.versions));
                    PUSH(stores, s);
                    storeSave(&s);
                    id = s.id;
                }
            }
            igsOnlineLog("%s: registered as store %d", igsLinkName(c->link), id);
            IgsBuf b = {0};
            bufU32(&b, (uint32_t)id);
            sendBuf(c, 0x114, &b);
            c->state = S_NEW; // the cabinet logs in next
            return 1;
        }
        if (!ok)
        {
            uint8_t no = 0xff;
            cabinetSend(c, 0x124, &no, 1);
            c->state = S_NEW;
            return 1;
        }
        if (!storeById(c->store))
        {
            // a store id this server never gave (a new server): taken on
            Store s = {0};
            s.id = c->store;
            memcpy(s.cpuid, cpuid, 16);
            memcpy(s.mac, mac, 6);
            memcpy(s.versions, c->versions, sizeof(s.versions));
            PUSH(stores, s);
            storeSave(&s);
        }
        uint8_t in = 0;
        cabinetSend(c, 0x124, &in, 1);
        c->state = S_ONLINE;
        pushTime(c); // the game applies it only in its first 6 s
        igsOnlineLog("%s: store %d online", igsLinkName(c->link), c->store);
        return 1;
    }
    switch (cmd)
    {
    case 0x411:
        onHotSongs(c);
        break;
    case 0x413:
        onNotice(c);
        break;
    case 0x132:
    case 0x133:
    case 0x135:
    case 0x136:
        keepRecord("pm3/book", c, cmd, r->data, r->length);
        break;
    case 0x139:
        onStoreInfo(c, r);
        break;
    case 0x211:
        onIdQuery(c, r);
        break;
    case 0x213:
        onSignUp(c, r);
        break;
    case 0x215:
        onMemberLogin(c, r);
        break;
    case 0x218:
        c->slots[r->length ? r->data[0] & 1 : 0] = 0;
        break;
    case 0x219:
        c->reserved[r->length ? r->data[0] & 1 : 0][0] = 0;
        break;
    case 0x21a:
        break; // a continue
    case 0x21b:
        onProfile(c, r);
        break;
    case 0x221:
    case 0x222:
    case 0x223:
        onProfileByte(c, cmd, r);
        break;
    case 0x231:
        onPlayLog(c, r);
        break;
    case 0x232:
        onRankUpload(c, r);
        break;
    case 0x234:
        onRankPlace(c, r);
        break;
    case 0x291:
    case 0x293:
    case 0x295:
    case 0x297:
    case 0x299:
        onRankList(c, cmd, r);
        break;
    case 0x241:
    case 0x243:
    case 0x245:
    case 0x247:
    case 0x249:
        onRankOld(c, cmd, r);
        break;
    case 0x251:
    case 0x253:
    case 0x255:
    case 0x257:
    case 0x259:
        onRankNames(c, cmd, r);
        break;
    case 0x271:
        onBoards(c);
        break;
    case 0x273:
        onTickers(c);
        break;
    case 0x281:
        onDragonList(c, r);
        break;
    case 0x283:
    case 0x286:
    case 0x289:
        onDragon(c, cmd, r);
        break;
    case 0x285:
    case 0x288:
    case 0x28b:
        onDragonDamage(c, cmd, r);
        break;
    case 0x28c:
    case 0x2a6:
        onDragonDrop(c, cmd, r);
        break;
    case 0x2a1:
        onDragon2Page(c, r);
        break;
    case 0x2a3:
        onDragon2(c, r);
        break;
    case 0x2a5:
        onDragon2Damage(c, r);
        break;
    case 0x2a7:
        break; // the world dragon taken on
    default:
        igsOnlineLog("%s: %#05x (%zu bytes) not handled", igsLinkName(c->link), cmd, r->length);
        break;
    }
    return 1;
}

static void *open_(IgsLink *link, int patch)
{
    Cabinet *c = calloc(1, sizeof(*c));
    c->link = link;
    c->patch = patch;
    PUSH(cabinets, c);
    return c;
}

static void *pm3Open(IgsLink *link)
{
    return open_(link, 0);
}

static void *patchOpen(IgsLink *link)
{
    return open_(link, 1);
}

static int pm3Frame(void *state, const uint8_t *frame, size_t n)
{
    Cabinet *c = state;
    if (n < 8)
        return 1;
    uint32_t length = (uint32_t)(frame[2] | frame[3] << 8 | frame[4] << 16 | (uint32_t)frame[5] << 24);
    if (length + 8 != n || (frame[6 + length] | frame[7 + length] << 8) != igsCrc16(frame + 6, length))
    {
        igsOnlineLog("%s: a bad message (%zu bytes)", igsLinkName(c->link), n);
        return 1;
    }
    IgsRd r = {frame + 6, length, 0, 0};
    return onMessage(c, frame[0] | frame[1] << 8, &r);
}

static void pm3Close(void *state)
{
    Cabinet *c = state;
    for (size_t i = 0; i < cabinets.count; i++)
        if (cabinets.items[i] == c)
        {
            cabinets.items[i] = cabinets.items[--cabinets.count];
            break;
        }
    free(c);
}

// ---------------------------------------------------------------------------

#define LOAD_RECORDS(file, list, T)                                                                            \
    do                                                                                                         \
    {                                                                                                          \
        size_t n;                                                                                              \
        uint8_t *data = igsOnlineLoad(file, &n);                                                               \
        for (size_t at = 0; data && at + sizeof(T) <= n; at += sizeof(T))                                     \
        {                                                                                                      \
            T x;                                                                                               \
            memcpy(&x, data + at, sizeof(T));                                                                  \
            PUSH(list, x);                                                                                     \
        }                                                                                                      \
        free(data);                                                                                            \
    } while (0)

static void loadFiles(void)
{
    DIR *d = opendir(igsOnlinePath("pm3/stores"));
    struct dirent *e;
    char name[64];
    while (d && (e = readdir(d)))
    {
        int id = atoi(e->d_name);
        if (id <= 0 || strchr(e->d_name, '.'))
            continue;
        snprintf(name, sizeof(name), "pm3/stores/%d", id);
        char *text = (char *)igsOnlineLoad(name, NULL);
        IgsKv kv;
        kvParse(&kv, text);
        free(text);
        Store s = {0};
        s.id = id;
        kvHex(&kv, "cpuid", s.cpuid, 16);
        kvHex(&kv, "mac", s.mac, 6);
        for (int i = 0; i < 4; i++)
        {
            snprintf(name, sizeof(name), "version%d", i);
            s.versions[i] = (int)kvInt(&kv, name, 0);
        }
        s.hasInfo = (int)kvInt(&kv, "info", 0);
        s.country = (int)kvInt(&kv, "country", 0);
        s.province = (int)kvInt(&kv, "province", 0);
        s.region = (int)kvInt(&kv, "region", 0);
        s.storeNo = (int)kvInt(&kv, "store_no", 0);
        s.coins = (int)kvInt(&kv, "coins", 0);
        kvHex(&kv, "name", s.name, sizeof(s.name));
        kvFree(&kv);
        PUSH(stores, s);
    }
    if (d)
        closedir(d);
    d = opendir(igsOnlinePath("pm3/members"));
    while (d && (e = readdir(d)))
    {
        int mid = atoi(e->d_name);
        if (mid <= 0 || strchr(e->d_name, '.'))
            continue;
        snprintf(name, sizeof(name), "pm3/members/%d", mid);
        char *text = (char *)igsOnlineLoad(name, NULL);
        IgsKv kv;
        kvParse(&kv, text);
        free(text);
        Member *m = calloc(1, sizeof(*m));
        m->mid = mid;
        snprintf(m->login, sizeof(m->login), "%s", kvGet(&kv, "login") ? kvGet(&kv, "login") : "");
        snprintf(m->password, sizeof(m->password), "%s", kvGet(&kv, "password") ? kvGet(&kv, "password") : "");
        m->store = (int)kvInt(&kv, "store", 0);
        kvHex(&kv, "profile", m->profile, PROFILE);
        kvFree(&kv);
        PUSH(members, m);
    }
    if (d)
        closedir(d);
    LOAD_RECORDS("pm3/ranks", ranks, Rank);
    LOAD_RECORDS("pm3/dragons", dragons, Dragon);
    LOAD_RECORDS("pm3/marks", marks, Mark);
    LOAD_RECORDS("pm3/baselines", baselines, Baseline);
    LOAD_RECORDS("pm3/played", played, Played);
}

static void loadTexts(const uint32_t *api)
{
    const uint8_t *kinds = (const uint8_t *)(uintptr_t)api[PM3_BOARD_KINDS];
    const char *texts = (const char *)(uintptr_t)api[PM3_BOARD_TEXTS];
    for (int i = 0; i < 19; i++)
        if (kinds[i] < 25)
            snprintf((char *)boardTexts[kinds[i]], 256, "%s", texts + 256 * i);
    static const int contest[5] = {11, 12, 13, 14, 22};
    for (int i = 0; i < 5; i++)
        snprintf((char *)boardTexts[contest[i]], 256, "%s", (const char *)(uintptr_t)api[PM3_CONTEST_TEXT_11 + i]);
    static const int songKinds[3] = {24, 21, 19};
    for (int i = 0; i < 3; i++)
    {
        const uint32_t *songs = (const uint32_t *)(uintptr_t)api[PM3_BOARD_SONGS_24 + i];
        for (int k = 0; k < 5; k++)
            boardSongs[songKinds[i]][k] = (int)songs[k];
    }
    const char *tickers = (const char *)(uintptr_t)api[PM3_TICKERS];
    for (int k = 1; k < 24; k++)
        snprintf((char *)tickerTexts[k], 128, "%s", tickers + 128 * (k + 2));
    snprintf((char *)noEventTicker, sizeof(noEventTicker), "%s", tickers + 256);
}

static IgsServer gameServer = {"Percussion Master 3", 9999, MAX_FRAME, pm3Open, pm3Frame, pm3Close};
static IgsServer patchServer = {"Percussion Master 3 patch", 9998, MAX_FRAME, patchOpen, pm3Frame, pm3Close};

// a port of the game's own configuration (rewrite/netGame.cfg: "ID,
// Address, Port" lines), relative to its directory (game/exe)
static int configPort(const char *file, const char *id, int fallback)
{
    char path[256], line[256];
    snprintf(path, sizeof(path), "../rewrite/%s", file);
    FILE *f = fopen(path, "r");
    int port = fallback;
    while (f && fgets(line, sizeof(line), f))
    {
        char *comma = strrchr(line, ',');
        if (!strncmp(line, id, strlen(id)) && line[strlen(id)] == ',' && comma && atoi(comma + 1) > 0)
            port = atoi(comma + 1);
    }
    if (f)
        fclose(f);
    return port;
}

void igsOnlinePm3Start(const IgsGame *game, const char *gameDir)
{
    (void)gameDir;
    gameServer.port = (uint16_t)configPort("netGame.cfg", "NetGame", 19999);
    patchServer.port = (uint16_t)configPort("netPatch.cfg", "NetPatch", 9998);
    if (game->onlineApi)
        loadTexts(game->onlineApi);
    loadFiles();
    igsOnlineLog("Percussion Master 3: %zu stores, %zu members, %zu ranking entries", stores.count, members.count,
                 ranks.count);
    igsOnlineServe(&gameServer);
    igsOnlineServe(&patchServer);
}
