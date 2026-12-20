// We Dancing Online 2's game server (IGS's KoNet server, gone), in the
// loader on 127.0.0.1:10000 (see igsOnline.h). The game connects to
// 210.5.22.168:10000 (or ./info/ip's), sent here by igs.c's connect.
//
// The protocol, from the executable (wedo, its symbols kept):
// - KoTCP frames (KoTCP_SendMsg 0x0809a300), each a KoNetAP message
//   (KoNetAP_MakeSend 0x08077210): u16 cmd & 0xfff | mode << 12, 0x4000 more
//   fragments to come (17998 bytes each); mode 0 plain, 1 AES-ECB (u32 n,
//   AES(data, u16 crc, zeros to 16)), 2 zlib (u32 n, compress(data), u16
//   crc), 3 the mode-2 body as mode 1; crc = CRC-16/ARC of the data ^ n's
//   halves.
// - The keys: AES-256 "KONETv0.1IGS2008" b0dfbb52bf57b44c "ARCADE10" for the
//   registration and the login, then the cabinet's keycpu (16 bytes: CPUID
//   leaf 1 with eth0's MAC in bytes 0, 3, 4, 8, 12, 15; net_iInit
//   0x0817f3e0). HMAC-MD5 with keymac || keycpu over the challenge's bytes
//   0 2 4 6 1 3 5 7.
// - The registration (store id 0 on the board, request 0x12: igsWedo.c):
//   0x21 -> 0x22 the challenge, 0x23 the HMAC and keys -> 0x24 the store id,
//   which the game writes to the board. The login 0x11 -> 0x12 (challenge,
//   time, g_wFeature, the world tour's seed and table), 0x13 -> 0x14.
// - Then the players, their results, the market, rankings, versus (below).
//
// After igs-online (github.com/Puyodead1/igs-online)'s notes and server,
// a protocol reference (no licence: nothing of it copied). Its invented
// parts (missions, world settings) are this loader's own, below.
//
// The server's files, in the game's online/wedo/: stores/<id>,
// players/<uid>, groups/<id> (key=value), scores, plays, coop (records),
// book and results (what the cabinets report, kept as sent). Groups are made
// by hand: a groups/<id> file with name=<hex GBK name>, leader=<uid>,
// members=<uid,uid,...> (optional: song, max).

#ifdef _WIN32
#define __USE_MINGW_ANSI_STDIO 1 // %zu, %lld
#endif
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "igsOnline.h"
#include "../log/log.h"

#define FIRST_UID 10001 // the game: uid > 10000 is a member
#define DEFAULT_STORE 10000000
#define MAX_FRAME 18000
#define FRAGMENT (MAX_FRAME - 2)

enum
{
    PLAIN,
    AES,
    ZLIB,
    ZLIB_AES
};

static const uint8_t staticKey[32] = {'K', 'O', 'N', 'E', 'T', 'v', '0', '.', '1', 'I', 'G',
                                      'S', '2', '0', '0', '8', 0xb0, 0xdf, 0xbb, 0x52, 0xbf, 0x57,
                                      0xb4, 0x4c, 'A', 'R', 'C', 'A', 'D', 'E', '1', '0'};
// net_iInit's, when the board's registration cannot be read
static const uint8_t defaultKeycpu[16] = {0x4a, 0x0f, 0x00, 0x00, 0x00, 0x08, 0x02, 0x06,
                                          0x9d, 0x64, 0x00, 0x00, 0xff, 0xfb, 0xeb, 0xbf};
static const uint8_t defaultKeymac[6] = {0x00, 0x14, 0x5e, 0x7e, 0xa8, 0x24};

// ---------------------------------------------------------------------------
// The profile (0x212 / 0x21e, RecvPlayerLoginAck 0x081c3f00): named fields,
// the game's range-check names where it has them, vXXXXXXX its globals of
// unknown meaning (kept and returned).

typedef struct
{
    const char *name;
    char type; // b u8, c i8, w u16, d i32, u u32, q u64, s string (n bytes)
    int n;
} Field;

#define F(name, type) {name, type, 0}
static const Field headFields[] = {
    F("uid", 'd'), F("sex", 'b'), F("skin", 'b'), F("face", 'b'), {"name", 's', 14}, F("level", 'w'),
    F("title", 'w'), F("exp", 'd'), F("logins", 'w'), F("won_combo", 'w'), F("won", 'w'), F("lost", 'w'),
    F("coop_won_combo", 'w'), F("coop_won", 'w'), F("coop_lost", 'w'), F("world_rank", 'w'),
    F("hard_combo", 'w'), F("special_combo", 'w'), F("cont_combo", 'w'), F("max_cont_combo", 'w'),
    F("npc", 'w'), // NPC number | its level << 10
    F("ext_info", 'd'),
};
static const Field midFields[] = {
    F("hide_songs", 'u'), F("crystal", 'u'), F("v87903BC", 'b'), F("strength", 'w'), F("coop_rank", 'w'),
    F("extreme_combo", 'w'), F("v87903C3", 'q'), F("feature", 'w'), F("v8790466", 'w'), F("v8790468", 'w'),
    F("v879046A", 'w'), F("v879046C", 'w'), F("v879046E", 'w'), F("v8790470", 'w'), F("v8790472", 'w'),
    F("v8790474", 'd'), F("v8790478", 'w'), F("v879047A", 'w'), F("v879047C", 'w'), F("v879047E", 'w'),
    F("v8790480", 'w'), F("v8790484", 'd'), F("v8790488", 'd'), F("v879048C", 'w'), F("v8790490", 'd'),
    F("v8790494", 'd'), F("plus_item0", 'b'), F("plus_value0", 'w'), F("plus_item1", 'b'),
    F("plus_value1", 'w'), F("plus_item2", 'b'), F("plus_value2", 'w'), F("plus_item3", 'b'),
    F("plus_value3", 'w'), F("plus_item4", 'b'), F("plus_value4", 'w'), F("v8790498", 'b'), F("v8790499", 'b'),
    F("v879049C", 'd'), F("v87904A0", 'c'), F("v87904A1", 'b'), F("v87904A2", 'b'),
};
static const Field tailFields[] = {
    F("pet0", 'w'), F("pet1", 'w'), F("pet2", 'w'), F("pet3", 'w'), F("pet4", 'w'), F("pet_current", 'b'),
    F("fight_score", 'd'), F("v87903AC", 'd'), F("coop_score", 'd'), F("v87903B4", 'd'), {"card_id", 's', 20},
    F("account", 'q'), F("user_feature", 'w'), F("weticket", 'd'),
    F("vip_until", 'd'), // VIP's end (unix time; > 0: VIP prices)
    F("cap_head", 'b'), F("cap_upbody", 'b'), F("cap_downbody", 'b'), F("cap_feet", 'b'), F("cap_back", 'b'),
    F("cap_title", 'b'), F("cap_luckybag", 'b'), F("v_unused", 'd'), F("v8790580", 'd'),
    F("login_dialog", 'b'),  // > 0: a login dialog (35 or 41)
    F("activity_rate", 'w'), // the EXP rate in percent, 100..1000
    F("v_8F275E0", 'w'),
};
// the group block (68 bytes, PDTDancerGroup)
static const Field groupFields[] = {
    {"name", 's', 16}, F("level", 'w'), {"leader", 's', 14}, F("members", 'w'), F("max_members", 'w'),
    F("song", 'w'), F("song_level", 'b'), F("fight_won", 'd'), F("fight_lost", 'd'), F("coop_won", 'd'),
    F("coop_lost", 'd'), F("single_won", 'd'), F("single_lost", 'd'), F("v8790536", 'b'), F("v8790538", 'd'),
};
// the mission block (36 bytes, PDTResultMission)
static const Field missionFields[] = {
    F("song", 'w'), F("cond_a", 'b'), F("cond_b", 'b'), F("target_a", 'd'), F("target_b", 'd'),
    F("progress_a", 'd'), F("progress_b", 'd'), F("bonus_crystal", 'd'), F("bonus_coin", 'd'), F("start", 'd'),
    F("end", 'd'),
};
#undef F
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

// the numeric fields of a profile, in one array (head, mid, tail)
#define NFIELDS (COUNT(headFields) + COUNT(midFields) + COUNT(tailFields))

static const Field *fieldAt(size_t i)
{
    if (i < COUNT(headFields))
        return &headFields[i];
    i -= COUNT(headFields);
    if (i < COUNT(midFields))
        return &midFields[i];
    return &tailFields[i - COUNT(midFields)];
}

static int fieldIndex(const char *name)
{
    for (size_t i = 0; i < NFIELDS; i++)
        if (!strcmp(fieldAt(i)->name, name))
            return (int)i;
    log_error("IGS online: no profile field %s", name);
    return 0;
}

// the wardrobe blocks, in the login reply's order
enum
{
    B_HEAD,
    B_UPBODY,
    B_DOWNBODY,
    B_FEET,
    B_BACK,
    B_TITLE,
    B_TALKS,
    B_PROPS,
    B_ELEMENT,
    NBLOCKS
};
static const char *const blockNames[NBLOCKS] = {"head",  "upbody", "downbody", "feet",   "back",
                                                "title", "talks",  "props",    "element"};
// card_iMakeNoCardPlayer's: one item each, title 33
static const char *const defaultBlocks[NBLOCKS] = {"[0,0,0]",      "[1,0,0]",   "[1,0,0]", "[1,0,0]", "[0,0,0]",
                                                   "[33,55555,0]", "[1][2][3]", "",        ""};

// user features (word_879057A)
#define UF_FROM_OTHERS 0x02
#define UF_TRANSFER 0x80

#define MAX_SONGS 1024
#define MAX_PASSED 256

typedef struct
{
    int64_t v[NFIELDS];
    uint8_t name[14], cardId[20];
    char *blocks[NBLOCKS];
    uint16_t songs[MAX_SONGS];
    int songCount;
    uint64_t password;
    // this month's board values (yyyymm): fight, co-op (added), suite total
    // and best combo (best)
    int monthKey;
    int64_t month[4];
    // the open mission
    int mission;
    int64_t missionA, missionB, missionStart, missionEnd;
    int passed[MAX_PASSED], passedCount;
    uint16_t worn[7];
    int hasWorn;
    int credits;
    int store; // where it last played
    int transferPending; // pending=transfer in its file: asked at the next login
} Player;

enum
{
    M_FIGHT,
    M_COOP,
    M_COMBO_TOTAL,
    M_COMBO_BEST
};

#define V(p, name) ((p)->v[fieldIndex(name)])

// ---------------------------------------------------------------------------
// The server's state.

typedef struct
{
    int id;
    uint8_t keycpu[16], keymac[6];
    uint8_t name1[10], name2[16]; // its area and name (the login's)
    int province, coins, credits;
    int64_t created, seen;
} Store;

typedef struct
{
    int id;
    uint8_t name[16];
    int leader, song, maxMembers;
    int counters[6]; // fight, co-op, single: won, lost
    int members[64], memberCount;
} Group;

static const char *const groupCounters[6] = {"fight_won", "fight_lost", "coop_won",
                                             "coop_lost", "single_won", "single_lost"};

typedef struct
{
    int32_t uid, store, time;
    uint16_t song;
    uint8_t diff, fullCombo, mode, pad;
    int32_t score;
} Score; // 20 bytes, as kept in the scores file

typedef struct
{
    int32_t uid, store, time;
    uint16_t song, pad;
} Play;

typedef struct
{
    int32_t uid1, uid2, score, time;
    uint16_t song;
    uint8_t diff, pad;
} Coop;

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

static LIST(Store) stores;
static LIST(Player *) players;
static LIST(Group) groups;
static LIST(Score) scores;
static LIST(Play) plays;
static LIST(Coop) coops;

// the last co-op result of each uid (its partner's makes the pair's row)
typedef struct
{
    int uid, song, score;
} LastScore;
static LIST(LastScore) lastScores;

// ---------------------------------------------------------------------------
// The game's own data: the market's catalogue (script/market.db3) and the
// lucky bags (script/luckybag.lua.out), read at the start with its SQLite
// and Lua.

typedef struct
{
    char code[16];
    int cls, currency, crystal, credit, weticket, vip;
    char name[64];
} Item;
static LIST(Item) items;

typedef struct
{
    int id, weight, week, from[2], to[2], id2, amount, kind, part;
    char key[8];
} Entry;

typedef LIST(Entry) Entries;
static Entries bagTypes, songTypes, weekSongs, monthSongs, limitSongs, normalSongs, cloth[5], attributeTypes,
    crystals;
static int attributeCount = 5, usesLow = 1, usesHigh = 10;
static const int clothParts[5] = {0, 1, 3, 4, 6}; // back, hair, upper, lower, shoes
#define LUCKYBAG_CAP 30                           // PDTMarket::WritePlayerData's limit

// ---------------------------------------------------------------------------
// The world settings (this loader's own; igs-online's are invented too):
// g_wFeature 0 (every online feature open), the world tour's map a new seed
// each week on its normal table, the EXP rate 100% but 200% on weekend
// evenings (20:00-23:00), no ping test, no sign-up reminder.

static void localNow(struct tm *tm)
{
    time_t t = time(NULL);
#ifdef _WIN32
    localtime_s(tm, &t);
#else
    localtime_r(&t, tm);
#endif
}

#define WORLD_FEATURE 0
#define WORLD_LEVEL 1
// "欢迎光临 IGS 舞动 在线" (GBK): the ticker and the notice
static const char ticker[] = "\xbb\xb6\xd3\xad\xb9\xe2\xc1\xd9 IGS Online";
static const char notice[] = "\xbb\xb6\xd3\xad\xb9\xe2\xc1\xd9";

static int worldSeed(void)
{
    struct tm tm;
    localNow(&tm);
    // the ISO week of the year, as a number that changes each Monday
    int days = tm.tm_yday - (tm.tm_wday + 6) % 7;
    return (tm.tm_year * 53 + (days + 7) / 7) & 0xffff;
}

static int activityRate(void)
{
    struct tm tm;
    localNow(&tm);
    int weekend = tm.tm_wday == 0 || tm.tm_wday == 6;
    return weekend && tm.tm_hour >= 20 && tm.tm_hour < 23 ? 200 : 100;
}

static int monthKey(void)
{
    struct tm tm;
    localNow(&tm);
    return (tm.tm_year + 1900) * 100 + tm.tm_mon + 1;
}

static int64_t monthStart(void)
{
    struct tm tm;
    localNow(&tm);
    tm.tm_mday = 1;
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm);
}

static int64_t weekStart(int weeksAgo)
{
    struct tm tm;
    localNow(&tm);
    tm.tm_mday -= (tm.tm_wday + 6) % 7 + 7 * weeksAgo;
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm);
}

// ---------------------------------------------------------------------------
// Missions (this loader's own: igs-online's are invented). One open
// mission per member in its profile's mission block, played with a
// mission ticket from the market, its progress reported by 0x26e. The set:
// six missions on the lucky bags' limited songs (the game's hidden ones),
// each played three times with a growing best combo; passing one unlocks its
// song, after the last they start over (the bonus crystals again).

typedef struct
{
    int id, song, condA, targetA, condB, targetB, crystal, coin, days;
} Mission;
static Mission missions[6];
static int missionCount;

static void missionsMake(void)
{
    const Entries *songs = limitSongs.count ? &limitSongs : &normalSongs;
    for (int i = 0; i < 6 && songs->count; i++)
    {
        Mission *m = &missions[missionCount++];
        m->id = i + 1;
        m->song = songs->items[(size_t)i * 3 % songs->count].id;
        m->condA = 3; // plays
        m->targetA = 3;
        m->condB = 4; // best combo
        m->targetB = 100 + 50 * i;
        m->crystal = 100 * (i + 1);
        m->coin = 0;
        m->days = 30;
    }
}

static const Mission *missionById(int id)
{
    for (int i = 0; i < missionCount; i++)
        if (missions[i].id == id)
            return &missions[i];
    return NULL;
}

static int missionPassed(const Player *p, int id)
{
    for (int i = 0; i < p->passedCount; i++)
        if (p->passed[i] == id)
            return 1;
    return 0;
}

// the member's open mission, a new one when it has none or it ran out
static const Mission *missionCurrent(Player *p)
{
    int64_t now = igsNow();
    const Mission *m = missionById(p->mission);
    if (m && p->missionEnd > now)
        return m;
    m = NULL;
    for (int i = 0; i < missionCount && !m; i++)
        if (!missionPassed(p, missions[i].id))
            m = &missions[i];
    if (!m && missionCount)
        m = &missions[0];
    if (!m)
    {
        p->mission = 0;
        return NULL;
    }
    p->mission = m->id;
    p->missionA = p->missionB = 0;
    p->missionStart = now;
    p->missionEnd = now + (int64_t)m->days * 86400;
    return m;
}

static void addSong(Player *p, int song)
{
    for (int i = 0; i < p->songCount; i++)
        if (p->songs[i] == song)
            return;
    if (p->songCount < MAX_SONGS)
        p->songs[p->songCount++] = (uint16_t)song;
}

// ---------------------------------------------------------------------------
// Players: their files.

static Player *playerNew(int uid, uint64_t account)
{
    Player *p = calloc(1, sizeof(*p));
    V(p, "uid") = uid;
    V(p, "account") = (int64_t)account;
    V(p, "level") = 1;
    V(p, "title") = 33;
    V(p, "weticket") = 25;
    V(p, "activity_rate") = 100;
    static const char *const caps[] = {"cap_head", "cap_upbody", "cap_downbody", "cap_feet", "cap_back",
                                       "cap_title"};
    for (size_t i = 0; i < COUNT(caps); i++)
        V(p, caps[i]) = 5;
    for (int i = 0; i < NBLOCKS; i++)
        p->blocks[i] = strdup(defaultBlocks[i]);
    return p;
}

static void playerFree(Player *p)
{
    for (int i = 0; i < NBLOCKS; i++)
        free(p->blocks[i]);
    free(p);
}

static void setBlock(Player *p, int block, const char *text, size_t n)
{
    free(p->blocks[block]);
    p->blocks[block] = malloc(n + 1);
    memcpy(p->blocks[block], text, n);
    p->blocks[block][n] = 0;
    // (kept on one line in the file)
    for (size_t i = 0; i < n; i++)
        if (p->blocks[block][i] == '\n' || p->blocks[block][i] == '\r')
            p->blocks[block][i] = ' ';
}

static void playerSave(Player *p)
{
    IgsBuf b = {0};
    char name[64];
    kvPutInt(&b, "password", (int64_t)p->password);
    for (size_t i = 0; i < NFIELDS; i++)
        if (fieldAt(i)->type != 's')
            kvPutInt(&b, fieldAt(i)->name, p->v[i]);
    kvPutHex(&b, "name", p->name, sizeof(p->name));
    kvPutHex(&b, "card_id", p->cardId, sizeof(p->cardId));
    for (int i = 0; i < NBLOCKS; i++)
    {
        snprintf(name, sizeof(name), "block_%s", blockNames[i]);
        kvPutText(&b, name, p->blocks[i]);
    }
    IgsBuf list = {0};
    for (int i = 0; i < p->songCount; i++)
    {
        char x[16];
        bufRaw(&list, x, (size_t)snprintf(x, sizeof(x), i ? ",%u" : "%u", p->songs[i]));
    }
    bufU8(&list, 0);
    kvPutText(&b, "songs", (char *)list.data);
    bufFree(&list);
    kvPutInt(&b, "month_key", p->monthKey);
    static const char *const monthNames[4] = {"month_fight", "month_coop", "month_combo_total", "month_combo_best"};
    for (int i = 0; i < 4; i++)
        kvPutInt(&b, monthNames[i], p->month[i]);
    kvPutInt(&b, "mission", p->mission);
    kvPutInt(&b, "mission_a", p->missionA);
    kvPutInt(&b, "mission_b", p->missionB);
    kvPutInt(&b, "mission_start", p->missionStart);
    kvPutInt(&b, "mission_end", p->missionEnd);
    for (int i = 0; i < p->passedCount; i++)
    {
        char x[16];
        bufRaw(&list, x, (size_t)snprintf(x, sizeof(x), i ? ",%d" : "%d", p->passed[i]));
    }
    bufU8(&list, 0);
    kvPutText(&b, "missions_passed", (char *)list.data);
    bufFree(&list);
    if (p->hasWorn)
    {
        for (int i = 0; i < 7; i++)
        {
            char x[16];
            bufRaw(&list, x, (size_t)snprintf(x, sizeof(x), i ? ",%u" : "%u", p->worn[i]));
        }
        bufU8(&list, 0);
        kvPutText(&b, "worn", (char *)list.data);
        bufFree(&list);
    }
    kvPutInt(&b, "credits", p->credits);
    kvPutInt(&b, "store", p->store);
    if (p->transferPending)
        kvPutText(&b, "pending", "transfer");
    snprintf(name, sizeof(name), "wedo/players/%d", (int)V(p, "uid"));
    igsOnlineSave(name, b.data, b.length);
    bufFree(&b);
}

static int parseList(const char *text, int *out, int max)
{
    int n = 0;
    while (text && *text && n < max)
    {
        out[n++] = atoi(text);
        text = strchr(text, ',');
        if (text)
            text++;
    }
    return n;
}

static Player *playerLoad(int uid)
{
    char name[64];
    snprintf(name, sizeof(name), "wedo/players/%d", uid);
    char *text = (char *)igsOnlineLoad(name, NULL);
    if (!text)
        return NULL;
    IgsKv kv;
    kvParse(&kv, text);
    free(text);
    Player *p = playerNew(uid, 0);
    p->password = (uint64_t)kvInt(&kv, "password", 0);
    for (size_t i = 0; i < NFIELDS; i++)
        if (fieldAt(i)->type != 's')
            p->v[i] = kvInt(&kv, fieldAt(i)->name, p->v[i]);
    V(p, "uid") = uid;
    kvHex(&kv, "name", p->name, sizeof(p->name));
    kvHex(&kv, "card_id", p->cardId, sizeof(p->cardId));
    for (int i = 0; i < NBLOCKS; i++)
    {
        snprintf(name, sizeof(name), "block_%s", blockNames[i]);
        const char *t = kvGet(&kv, name);
        if (t)
            setBlock(p, i, t, strlen(t));
    }
    int list[MAX_SONGS];
    int n = parseList(kvGet(&kv, "songs"), list, MAX_SONGS);
    for (int i = 0; i < n; i++)
        p->songs[p->songCount++] = (uint16_t)list[i];
    p->monthKey = (int)kvInt(&kv, "month_key", 0);
    static const char *const monthNames[4] = {"month_fight", "month_coop", "month_combo_total", "month_combo_best"};
    for (int i = 0; i < 4; i++)
        p->month[i] = kvInt(&kv, monthNames[i], 0);
    p->mission = (int)kvInt(&kv, "mission", 0);
    p->missionA = kvInt(&kv, "mission_a", 0);
    p->missionB = kvInt(&kv, "mission_b", 0);
    p->missionStart = kvInt(&kv, "mission_start", 0);
    p->missionEnd = kvInt(&kv, "mission_end", 0);
    p->passedCount = parseList(kvGet(&kv, "missions_passed"), p->passed, MAX_PASSED);
    if (kvGet(&kv, "worn"))
    {
        int w[7] = {0};
        parseList(kvGet(&kv, "worn"), w, 7);
        for (int i = 0; i < 7; i++)
            p->worn[i] = (uint16_t)w[i];
        p->hasWorn = 1;
    }
    p->credits = (int)kvInt(&kv, "credits", 0);
    p->store = (int)kvInt(&kv, "store", 0);
    p->transferPending = kvGet(&kv, "pending") && strstr(kvGet(&kv, "pending"), "transfer");
    kvFree(&kv);
    return p;
}

static Player *playerByUid(int uid)
{
    for (size_t i = 0; i < players.count; i++)
        if (V(players.items[i], "uid") == uid)
            return players.items[i];
    return NULL;
}

static Player *playerByAccount(uint64_t account)
{
    for (size_t i = 0; i < players.count; i++)
        if ((uint64_t)V(players.items[i], "account") == account)
            return players.items[i];
    return NULL;
}

static void playerDelete(Player *p)
{
    char name[64];
    snprintf(name, sizeof(name), "wedo/players/%d", (int)V(p, "uid"));
    remove(igsOnlinePath(name));
    for (size_t i = 0; i < players.count; i++)
        if (players.items[i] == p)
        {
            players.items[i] = players.items[--players.count];
            break;
        }
    for (size_t g = 0; g < groups.count; g++)
        for (int i = 0; i < groups.items[g].memberCount; i++)
            if (groups.items[g].members[i] == V(p, "uid"))
                groups.items[g].members[i] = groups.items[g].members[--groups.items[g].memberCount];
    playerFree(p);
}

static void monthAdd(Player *p, int which, int64_t value, int best)
{
    int key = monthKey();
    if (p->monthKey != key)
    {
        p->monthKey = key;
        memset(p->month, 0, sizeof(p->month));
    }
    p->month[which] = best ? (value > p->month[which] ? value : p->month[which]) : p->month[which] + value;
}

static int64_t monthValue(const Player *p, int which)
{
    return p->monthKey == monthKey() ? p->month[which] : 0;
}

// ---------------------------------------------------------------------------
// Stores.

static void storeSave(const Store *s)
{
    IgsBuf b = {0};
    char name[64];
    kvPutHex(&b, "keycpu", s->keycpu, 16);
    kvPutHex(&b, "keymac", s->keymac, 6);
    kvPutHex(&b, "name1", s->name1, sizeof(s->name1));
    kvPutHex(&b, "name2", s->name2, sizeof(s->name2));
    kvPutInt(&b, "province", s->province);
    kvPutInt(&b, "coins", s->coins);
    kvPutInt(&b, "credits", s->credits);
    kvPutInt(&b, "created", s->created);
    kvPutInt(&b, "seen", s->seen);
    snprintf(name, sizeof(name), "wedo/stores/%d", s->id);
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

static Store *storeAdd(int id, const uint8_t *keycpu, const uint8_t *keymac)
{
    Store s = {0};
    s.id = id;
    memcpy(s.keycpu, keycpu, 16);
    memcpy(s.keymac, keymac, 6);
    s.created = igsNow();
    PUSH(stores, s);
    storeSave(&stores.items[stores.count - 1]);
    return &stores.items[stores.count - 1];
}

// the store id of these keys: theirs, or a new one
static int storeRegister(const uint8_t *keycpu, const uint8_t *keymac)
{
    int last = 0;
    for (size_t i = 0; i < stores.count; i++)
    {
        Store *s = &stores.items[i];
        if (s->id == DEFAULT_STORE)
            continue;
        if (!memcmp(s->keycpu, keycpu, 16) && !memcmp(s->keymac, keymac, 6))
            return s->id;
        if (s->id > last)
            last = s->id;
    }
    return storeAdd(last + 1, keycpu, keymac)->id;
}

// a store's area and name, or the server's
static void storeNames(int id, uint8_t name1[10], uint8_t name2[16])
{
    Store *s = storeById(id);
    memset(name1, 0, 10);
    memset(name2, 0, 16);
    if (s && (s->name1[0] || s->name2[0]))
    {
        memcpy(name1, s->name1, 10);
        memcpy(name2, s->name2, 16);
        return;
    }
    memcpy(name1, "IGS", 3);
    memcpy(name2, "Online", 6);
}

// ---------------------------------------------------------------------------
// Groups (made by hand, see the top).

static Group *groupById(int id)
{
    for (size_t i = 0; i < groups.count; i++)
        if (groups.items[i].id == id)
            return &groups.items[i];
    return NULL;
}

static int groupOf(int uid)
{
    for (size_t g = 0; g < groups.count; g++)
        for (int i = 0; i < groups.items[g].memberCount; i++)
            if (groups.items[g].members[i] == uid)
                return groups.items[g].id;
    return 0;
}

static void groupSave(const Group *g)
{
    IgsBuf b = {0}, list = {0};
    char name[64];
    kvPutHex(&b, "name", g->name, sizeof(g->name));
    kvPutInt(&b, "leader", g->leader);
    kvPutInt(&b, "song", g->song);
    kvPutInt(&b, "max", g->maxMembers);
    for (int i = 0; i < 6; i++)
        kvPutInt(&b, groupCounters[i], g->counters[i]);
    for (int i = 0; i < g->memberCount; i++)
    {
        char x[16];
        bufRaw(&list, x, (size_t)snprintf(x, sizeof(x), i ? ",%d" : "%d", g->members[i]));
    }
    bufU8(&list, 0);
    kvPutText(&b, "members", (char *)list.data);
    bufFree(&list);
    snprintf(name, sizeof(name), "wedo/groups/%d", g->id);
    igsOnlineSave(name, b.data, b.length);
    bufFree(&b);
}

// ---------------------------------------------------------------------------
// Rankings.

static int64_t boardValue(const Player *p, const char *key, int month)
{
    if (!month)
        return p->v[fieldIndex(key)];
    if (!strcmp(key, "fight_score"))
        return monthValue(p, M_FIGHT);
    if (!strcmp(key, "coop_score"))
        return monthValue(p, M_COOP);
    if (!strcmp(key, "combo_total"))
        return monthValue(p, M_COMBO_TOTAL);
    return monthValue(p, M_COMBO_BEST);
}

typedef struct
{
    Player *p;
    int64_t value;
} Ranked;

static int rankedOrder(const void *a, const void *b)
{
    int64_t x = ((const Ranked *)a)->value, y = ((const Ranked *)b)->value;
    return x < y ? 1 : x > y ? -1 : 0;
}

// members with a value on a board, best first (the caller frees)
static Ranked *ranked(const char *key, int month, size_t *n)
{
    Ranked *r = malloc((players.count + 1) * sizeof(*r));
    *n = 0;
    for (size_t i = 0; i < players.count; i++)
    {
        int64_t v = boardValue(players.items[i], key, month);
        if (v > 0)
            r[(*n)++] = (Ranked){players.items[i], v};
    }
    qsort(r, *n, sizeof(*r), rankedOrder);
    return r;
}

static int rankOf(int uid, const char *key, int month)
{
    size_t n;
    Ranked *r = ranked(key, month, &n);
    int place = 0;
    for (size_t i = 0; i < n && !place; i++)
        if (V(r[i].p, "uid") == uid)
            place = (int)i + 1;
    free(r);
    return place;
}

typedef struct
{
    int uid;
    int32_t score;
} Best;

static int bestOrder(const void *a, const void *b)
{
    return ((const Best *)b)->score - ((const Best *)a)->score > 0 ? 1
           : ((const Best *)b)->score < ((const Best *)a)->score  ? -1
                                                                   : 0;
}

// the best score of each member on a song since a time, best first
static Best *songTop(int song, int64_t since, size_t *n)
{
    Best *b = malloc((players.count + 1) * sizeof(*b));
    *n = 0;
    for (size_t i = 0; i < scores.count; i++)
    {
        const Score *s = &scores.items[i];
        if (s->song != song || s->uid < FIRST_UID || s->time < since)
            continue;
        size_t k = 0;
        while (k < *n && b[k].uid != s->uid)
            k++;
        if (k == *n)
        {
            if (*n >= players.count + 1)
                continue;
            b[(*n)++] = (Best){s->uid, s->score};
        }
        else if (s->score > b[k].score)
            b[k].score = s->score;
    }
    qsort(b, *n, sizeof(*b), bestOrder);
    return b;
}

static int songRank(int song, int uid, int64_t since)
{
    size_t n;
    Best *b = songTop(song, since, &n);
    int place = 0;
    for (size_t i = 0; i < n && !place; i++)
        if (b[i].uid == uid)
            place = (int)i + 1;
    free(b);
    return place;
}

// ---------------------------------------------------------------------------
// The KoNet messages.

typedef struct Cabinet Cabinet;
struct Cabinet
{
    IgsLink *link;
    IgsBuf pending; // a message's fragments
    const uint8_t *rxKey, *txKey;
    int rxKeyBytes, txKeyBytes;
    enum
    {
        S_NEW,
        S_REGISTER,
        S_LOGIN,
        S_ONLINE
    } state;
    int store;
    uint8_t keycpu[16], keymac[6];
    uint8_t challenge[16];
    Player *player;    // the member playing (or NULL)
    Player *guest;     // a guest's profile
    int lastUid;
    // versus
    int contest, contestDiff, contestMode;
    Cabinet *peer, *pendingChallenger;
    int vsMode; // 1 co-op, 2 fight: the contest's, once paired
    Cabinet *next;
};
static Cabinet *cabinets;

static uint16_t blobCrc(const uint8_t *data, size_t n)
{
    return (uint16_t)(igsCrc16(data, n) ^ (n & 0xffff) ^ (n >> 16 & 0xffff));
}

static void aesBlob(IgsBuf *out, const uint8_t *data, size_t n, const uint8_t *key, int keyBytes)
{
    size_t padded = (n + 2 + 15) / 16 * 16;
    uint8_t *plain = calloc(1, padded);
    memcpy(plain, data, n);
    uint16_t crc = blobCrc(data, n);
    plain[n] = (uint8_t)crc;
    plain[n + 1] = (uint8_t)(crc >> 8);
    igsAesEcb(key, keyBytes, plain, padded, 0);
    bufU32(out, (uint32_t)n);
    bufRaw(out, plain, padded);
    free(plain);
}

static int zlibBlob(IgsBuf *out, const uint8_t *data, size_t n)
{
    unsigned long length = n + n / 1000 + 64;
    uint8_t *z = malloc(length);
    if (igsCompress(z, &length, data, n) != 0)
    {
        free(z);
        return -1;
    }
    uint16_t crc = blobCrc(data, n);
    bufU32(out, (uint32_t)n);
    bufRaw(out, z, length);
    bufU16(out, crc);
    free(z);
    return 0;
}

static void cabinetSend(Cabinet *c, int cmd, int mode, const uint8_t *data, size_t n)
{
    static const uint8_t one = 0;
    IgsBuf body = {0}, z = {0};
    if (!n)
    {
        data = &one; // KoNetAP_Recv drops an empty message
        n = 1;
    }
    if (mode == ZLIB || mode == ZLIB_AES)
    {
        if (zlibBlob(&z, data, n) != 0)
        {
            mode = mode == ZLIB ? PLAIN : AES;
            bufRaw(&z, data, n);
        }
    }
    else
        bufRaw(&z, data, n);
    if (mode == AES || mode == ZLIB_AES)
        aesBlob(&body, z.data, z.length, c->txKey, c->txKeyBytes);
    else
        bufRaw(&body, z.data, z.length);
    if (igsOnlineVerbose)
        igsOnlineLog("%s <- %#05x mode %d, %zu bytes", igsLinkName(c->link), cmd, mode, n);
    uint8_t *frame = malloc(FRAGMENT + 2);
    for (size_t at = 0; at < body.length || at == 0;)
    {
        size_t k = body.length - at < FRAGMENT ? body.length - at : FRAGMENT;
        uint16_t head = (uint16_t)((cmd & 0xfff) | mode << 12 | (at + k < body.length ? 0x4000 : 0));
        frame[0] = (uint8_t)head;
        frame[1] = (uint8_t)(head >> 8);
        memcpy(frame + 2, body.data + at, k);
        igsLinkSend(c->link, frame, k + 2);
        at += k;
        if (!k)
            break;
    }
    free(frame);
    bufFree(&body);
    bufFree(&z);
}

static void sendBuf(Cabinet *c, int cmd, int mode, IgsBuf *b)
{
    cabinetSend(c, cmd, mode, b->data, b->length);
    bufFree(b);
}

static void sendByte(Cabinet *c, int cmd, int mode, int v)
{
    uint8_t x = (uint8_t)v;
    cabinetSend(c, cmd, mode, &x, 1);
}

// a message's data, its body decoded; NULL: refused
static uint8_t *decodeBody(Cabinet *c, int mode, const uint8_t *body, size_t n, size_t *length)
{
    uint8_t *data = NULL;
    if (mode == PLAIN)
    {
        data = malloc(n + 1);
        memcpy(data, body, n);
        *length = n;
        return data;
    }
    uint8_t *blob = NULL;
    size_t blobLength = n;
    if (mode == AES || mode == ZLIB_AES)
    {
        if (n < 20 || (n - 4) % 16)
            return NULL;
        uint32_t m = (uint32_t)(body[0] | body[1] << 8 | body[2] << 16 | (uint32_t)body[3] << 24);
        blob = malloc(n - 4);
        memcpy(blob, body + 4, n - 4);
        igsAesEcb(c->rxKey, c->rxKeyBytes, blob, n - 4, 1);
        if (m + 2 > n - 4 || (blob[m] | blob[m + 1] << 8) != blobCrc(blob, m))
        {
            free(blob);
            return NULL;
        }
        blobLength = m;
        if (mode == AES)
        {
            *length = m;
            return blob;
        }
        body = blob;
    }
    // zlib: u32 n, the stream, u16 crc
    if (blobLength < 6)
    {
        free(blob);
        return NULL;
    }
    uint32_t m = (uint32_t)(body[0] | body[1] << 8 | body[2] << 16 | (uint32_t)body[3] << 24);
    unsigned long out = m;
    data = malloc(m + 1);
    if (m > 6000000 || igsUncompress(data, &out, body + 4, blobLength - 6) != 0 || out != m ||
        (body[blobLength - 2] | body[blobLength - 1] << 8) != blobCrc(data, m))
    {
        free(data);
        free(blob);
        return NULL;
    }
    free(blob);
    *length = m;
    return data;
}

// ---------------------------------------------------------------------------
// The profile as sent.

static void putField(IgsBuf *b, const Field *f, int64_t v, const uint8_t *s)
{
    switch (f->type)
    {
    case 'b':
    case 'c':
        bufU8(b, (uint32_t)v);
        break;
    case 'w':
        bufU16(b, (uint32_t)v);
        break;
    case 'd':
    case 'u':
        bufU32(b, (uint32_t)v);
        break;
    case 'q':
        bufU64(b, (uint64_t)v);
        break;
    case 's':
        bufStr(b, s, s ? (size_t)f->n : 0, (size_t)f->n);
        break;
    }
}

static int64_t getField(IgsRd *r, const Field *f)
{
    switch (f->type)
    {
    case 'b':
        return rdU8(r);
    case 'c':
        return (int8_t)rdU8(r);
    case 'w':
        return rdU16(r);
    case 'd':
        return (int32_t)rdU32(r);
    case 'u':
        return rdU32(r);
    case 'q':
        return (int64_t)rdU64(r);
    }
    rdRaw(r, (size_t)f->n);
    return 0;
}

static int blockEntries(const char *text)
{
    int n = 0;
    for (; *text; text++)
        n += *text == '[';
    return n;
}

typedef struct
{
    int64_t v[COUNT(groupFields)];
    uint8_t name[16], leader[14];
} GroupBlock;

static int groupBlock(int gid, GroupBlock *out)
{
    Group *g = gid ? groupById(gid) : NULL;
    if (!g)
        return 0;
    memset(out, 0, sizeof(*out));
    int plays = 0;
    for (int i = 0; i < 6; i++)
        plays += g->counters[i];
    // this loader's level rule (igs-online's invented too): 1 + 20 credits a level
    int level = 1 + plays / 20;
    level = level > 400 ? 400 : level;
    memcpy(out->name, g->name, 16);
    Player *leader = g->leader ? playerByUid(g->leader) : NULL;
    if (leader)
        memcpy(out->leader, leader->name, 14);
    for (size_t i = 0; i < COUNT(groupFields); i++)
    {
        const char *n = groupFields[i].name;
        int64_t v = 0;
        if (!strcmp(n, "level"))
            v = level;
        else if (!strcmp(n, "members"))
            v = g->memberCount;
        else if (!strcmp(n, "max_members"))
            v = g->maxMembers ? g->maxMembers : 30;
        else if (!strcmp(n, "song"))
            v = g->song ? g->song : 1;
        else if (!strcmp(n, "song_level"))
            v = level / 10 > 4 ? 4 : level / 10;
        for (int k = 0; k < 6; k++)
            if (!strcmp(n, groupCounters[k]))
                v = g->counters[k];
        out->v[i] = v;
    }
    return 1;
}

static void putGroupBlock(IgsBuf *b, const GroupBlock *g)
{
    for (size_t i = 0; i < COUNT(groupFields); i++)
    {
        const Field *f = &groupFields[i];
        putField(b, f, g->v[i], !strcmp(f->name, "name") ? g->name : g->leader);
    }
}

// 0x212's payload: the profile with this server's world values, ranks,
// group and mission blocks
static void profileBuild(IgsBuf *b, Player *p, int member)
{
    int64_t saved[NFIELDS];
    memcpy(saved, p->v, sizeof(saved));
    V(p, "activity_rate") = activityRate();
    V(p, "feature") = WORLD_FEATURE;
    int uid = (int)V(p, "uid");
    if (member)
    {
        V(p, "world_rank") = rankOf(uid, "fight_score", 0);
        V(p, "coop_rank") = rankOf(uid, "coop_score", 0);
    }
    size_t i = 0;
    for (size_t k = 0; k < COUNT(headFields); k++, i++)
        putField(b, fieldAt(i), p->v[i], p->name);
    for (int k = 0; k < NBLOCKS; k++)
    {
        size_t n = strlen(p->blocks[k]);
        int e = blockEntries(p->blocks[k]);
        bufU8(b, (uint32_t)(e > 80 ? 80 : e));
        bufU16(b, (uint32_t)n);
        bufRaw(b, p->blocks[k], n);
    }
    for (size_t k = 0; k < COUNT(midFields) + COUNT(tailFields); k++, i++)
        putField(b, fieldAt(i), p->v[i], p->cardId);
    bufU16(b, (uint32_t)p->songCount);
    for (int k = 0; k < p->songCount; k++)
        bufU16(b, p->songs[k]);
    GroupBlock g;
    int gid = member ? groupOf(uid) : 0;
    if (gid && groupBlock(gid, &g))
    {
        bufU32(b, (uint32_t)gid);
        putGroupBlock(b, &g);
    }
    else
        bufU32(b, 0);
    const Mission *m = member ? missionCurrent(p) : NULL;
    if (m)
    {
        bufU32(b, (uint32_t)m->id);
        int64_t v[COUNT(missionFields)] = {m->song,    m->condA,      m->condB,       m->targetA,
                                           m->targetB, p->missionA,   p->missionB,    m->crystal,
                                           m->coin,    p->missionStart, p->missionEnd};
        for (size_t k = 0; k < COUNT(missionFields); k++)
            putField(b, &missionFields[k], v[k], NULL);
    }
    else
        bufU32(b, 0);
    memcpy(p->v, saved, sizeof(saved));
}

// the [..] entries of a block, the one with this id first (the login
// reply's first entry is the item worn)
static void putFirst(Player *p, int block, int id)
{
    char *text = p->blocks[block], *s = text;
    char want[24];
    int n = snprintf(want, sizeof(want), "[%d", id);
    while ((s = strstr(s, want)))
    {
        char c = s[n];
        if (c == ',' || c == ']')
            break;
        s++;
    }
    if (!s || s == text)
        return;
    char *end = strchr(s, ']');
    if (!end)
        return;
    size_t entry = (size_t)(end + 1 - s), before = (size_t)(s - text);
    char *moved = malloc(strlen(text) + 1);
    memcpy(moved, s, entry);
    memcpy(moved + entry, text, before);
    strcpy(moved + entry + before, end + 1);
    free(p->blocks[block]);
    p->blocks[block] = moved;
}

static void wear(Player *p)
{
    static const int order[7] = {B_HEAD, B_UPBODY, B_DOWNBODY, B_FEET, B_BACK, B_TITLE, B_ELEMENT};
    if (!p->hasWorn)
        return;
    for (int i = 0; i < 7; i++)
        putFirst(p, order[i], p->worn[i]);
}

// the element block comes back with colour digits 5 higher than sent
static void recolor(Player *p, int block, int delta)
{
    char *s = p->blocks[block];
    while ((s = strchr(s, '[')))
    {
        char *comma = strchr(s, ','), *end = strchr(s, ']');
        if (!end)
            break;
        if (comma && comma < end)
        {
            char *second = strchr(comma + 1, ',');
            if (second && second < end)
                for (char *d = comma + 1; d < second; d++)
                    if (isdigit((unsigned char)*d))
                    {
                        int v = *d - '0' + delta;
                        *d = (char)('0' + (v < 0 ? 0 : v > 9 ? 9 : v));
                    }
        }
        s = end + 1;
    }
}

// the worn item's id and five colour bytes, from its block
static int wornItem(const Player *p, int block, uint8_t colours[5])
{
    memset(colours, 0, 5);
    const char *s = strchr(p->blocks[block], '[');
    if (!s)
        return 0;
    int id = atoi(s + 1);
    const char *comma = strchr(s, ','), *end = strchr(s, ']');
    if (comma && end && comma < end)
    {
        char digits[6] = "00000";
        const char *d = comma + 1;
        size_t n = 0;
        while (isdigit((unsigned char)d[n]))
            n++;
        for (size_t i = 0; i < 5; i++)
            digits[5 - 1 - i] = i < n ? d[n - 1 - i] : '0';
        for (int i = 0; i < 5; i++)
        {
            int v = digits[i] - '0' - (block == B_TITLE ? 5 : 0);
            colours[i] = (uint8_t)(v < 0 ? 0 : v);
        }
    }
    return id;
}

// ---------------------------------------------------------------------------
// Handlers.

static Player *current(Cabinet *c)
{
    if (c->player)
        return c->player;
    return c->lastUid ? playerByUid(c->lastUid) : NULL;
}

static Cabinet *cabinetOf(int uid)
{
    for (Cabinet *c = cabinets; c; c = c->next)
        if (c->state == S_ONLINE && c->player && V(c->player, "uid") == uid)
            return c;
    return NULL;
}

static void pushPopular(Cabinet *c)
{
    // 0x13b: the songs most played in 30 days (u16 id, bit 15 falling;
    // i8 change); the game takes it when n is its entries' count
    int64_t since = igsNow() - 30 * 86400;
    typedef struct
    {
        int song, n;
    } Count;
    Count *counts = calloc(plays.count + 1, sizeof(*counts));
    size_t n = 0;
    for (size_t i = 0; i < plays.count; i++)
    {
        if (plays.items[i].time < since)
            continue;
        size_t k = 0;
        while (k < n && counts[k].song != plays.items[i].song)
            k++;
        if (k == n)
            counts[n++] = (Count){plays.items[i].song, 0};
        counts[k].n++;
    }
    for (size_t i = 0; i < n; i++)
        for (size_t k = i + 1; k < n; k++)
            if (counts[k].n > counts[i].n || (counts[k].n == counts[i].n && counts[k].song < counts[i].song))
            {
                Count t = counts[i];
                counts[i] = counts[k];
                counts[k] = t;
            }
    n = n > 200 ? 200 : n;
    IgsBuf b = {0};
    bufU8(&b, (uint32_t)n);
    for (size_t i = 0; i < n; i++)
    {
        bufU16(&b, (uint32_t)counts[i].song);
        bufU8(&b, 0);
    }
    free(counts);
    sendBuf(c, 0x13b, ZLIB, &b);
}

static void useStaticKeys(Cabinet *c)
{
    c->rxKey = c->txKey = staticKey;
    c->rxKeyBytes = c->txKeyBytes = 32;
}

static void useCabinetKeys(Cabinet *c)
{
    c->rxKey = c->txKey = c->keycpu;
    c->rxKeyBytes = c->txKeyBytes = 16;
}

static void loginHmac(const uint8_t *challenge, const uint8_t *keycpu, const uint8_t *keymac, uint8_t out[16])
{
    uint8_t key[22], order[8] = {challenge[0], challenge[2], challenge[4], challenge[6],
                                 challenge[1], challenge[3], challenge[5], challenge[7]};
    memcpy(key, keymac, 6);
    memcpy(key + 6, keycpu, 16);
    igsHmacMd5(key, sizeof(key), order, 8, out);
}

static void doLogin(Cabinet *c, Player *p, int cmd, int feature)
{
    V(p, "logins") = (V(p, "logins") + 1) & 0xffff;
    if (p->transferPending)
        feature |= UF_TRANSFER;
    V(p, "user_feature") = feature;
    p->store = c->store;
    missionCurrent(p);
    playerSave(p);
    c->player = p;
    c->lastUid = (int)V(p, "uid");
    IgsBuf b = {0};
    profileBuild(&b, p, 1);
    sendBuf(c, cmd, AES, &b);
    igsOnlineLog("%s: member %d logged in (level %d)", igsLinkName(c->link), c->lastUid, (int)V(p, "level"));
}

static void onPlayerLogin(Cabinet *c, IgsRd *r)
{
    if (r->length == 1)
    {
        // a guest
        if (c->guest)
            playerFree(c->guest);
        c->guest = playerNew(0, 0);
        setBlock(c->guest, B_TALKS, "", 0);
        c->player = NULL;
        c->lastUid = 0;
        IgsBuf b = {0};
        profileBuild(&b, c->guest, 0);
        sendBuf(c, 0x212, AES, &b);
        igsOnlineLog("%s: a guest", igsLinkName(c->link));
        return;
    }
    rdRaw(r, 20);
    uint64_t account = rdU64(r), password = rdU64(r);
    Player *p = playerByAccount(account);
    if (!p)
        sendByte(c, 0x212, AES, 0xff); // no account
    else if (p->password != password)
        sendByte(c, 0x212, AES, 0xfe); // wrong password
    else if (cabinetOf((int)V(p, "uid")) && cabinetOf((int)V(p, "uid")) != c)
        sendByte(c, 0x212, AES, 0xfd); // already in
    else
        doLogin(c, p, 0x212, 0);
}

static void onCreateAccount(Cabinet *c, IgsRd *r)
{
    uint64_t account = rdU64(r);
    sendByte(c, 0x216, AES, playerByAccount(account) ? 0xff : 0);
}

static void applyInfo(Player *p, IgsRd *r)
{
    V(p, "sex") = rdU8(r);
    V(p, "skin") = rdU8(r);
    V(p, "face") = rdU8(r);
    memcpy(p->name, rdRaw(r, 14), 14);
}

static void onCreateInfo(Cabinet *c, IgsRd *r)
{
    uint64_t account = rdU64(r), password = rdU64(r);
    if (playerByAccount(account))
    {
        sendByte(c, 0x218, AES, 0xff);
        return;
    }
    int uid = FIRST_UID;
    for (size_t i = 0; i < players.count; i++)
        if (V(players.items[i], "uid") >= uid)
            uid = (int)V(players.items[i], "uid") + 1;
    Player *p = playerNew(uid, account);
    p->password = password;
    snprintf((char *)p->cardId, sizeof(p->cardId), "%d", uid);
    applyInfo(p, r);
    p->store = c->store;
    PUSH(players, p);
    playerSave(p);
    c->player = p;
    c->lastUid = uid;
    IgsBuf b = {0};
    bufU32(&b, (uint32_t)uid);
    bufStr(&b, p->cardId, sizeof(p->cardId), 20);
    sendBuf(c, 0x218, AES, &b);
    igsOnlineLog("%s: new member %d", igsLinkName(c->link), uid);
}

static void onUpdateInfo(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
    {
        sendByte(c, 0x21a, AES, 0xfd);
        return;
    }
    applyInfo(p, r);
    playerSave(p);
    IgsBuf b = {0};
    bufU16(&b, (uint32_t)V(p, "user_feature"));
    bufU32(&b, (uint32_t)V(p, "uid"));
    bufU32(&b, (uint32_t)V(p, "weticket"));
    sendBuf(c, 0x21a, AES, &b);
}

static void onPassword(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (p)
    {
        p->password = rdU64(r);
        playerSave(p);
    }
}

// 0x21c (PDTLogin::login_iArkopaze, after a login with user feature 0x80):
// to a new account number (0) or onto an existing account (1)
static void onTransfer(Cabinet *c, IgsRd *r)
{
    int kind = (int)rdU8(r);
    uint64_t account = rdU64(r), password = rdU64(r);
    Player *p = current(c);
    if (!p)
    {
        sendByte(c, 0x21d, AES, 0xfd);
        return;
    }
    if (kind == 0)
    {
        if (playerByAccount(account))
        {
            sendByte(c, 0x21d, AES, 0xff);
            return;
        }
    }
    else
    {
        Player *old = playerByAccount(account);
        if (!old || old == p)
        {
            sendByte(c, 0x21d, AES, 0xff);
            return;
        }
        if (old->password != password)
        {
            sendByte(c, 0x21d, AES, 0xfe);
            return;
        }
        // the old account's balances and songs move over
        V(p, "weticket") += V(old, "weticket");
        V(p, "crystal") += V(old, "crystal");
        for (int i = 0; i < old->songCount; i++)
            addSong(p, old->songs[i]);
        playerDelete(old);
    }
    V(p, "account") = (int64_t)account;
    p->password = password;
    V(p, "user_feature") = (V(p, "user_feature") & ~UF_TRANSFER) | UF_FROM_OTHERS;
    p->transferPending = 0;
    playerSave(p);
    IgsBuf b = {0};
    bufStr(&b, p->cardId, sizeof(p->cardId), 20);
    bufU32(&b, (uint32_t)V(p, "weticket"));
    bufU16(&b, (uint32_t)V(p, "user_feature"));
    sendBuf(c, 0x21d, AES, &b);
    igsOnlineLog("%s: member %d moved to %s account", igsLinkName(c->link), (int)V(p, "uid"),
                 kind ? "an existing" : "a new");
}

// 0x263 SendResultCount (124 bytes)
static void onCount(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
        return;
    static const char *const order[] = {
        "level",     "title",     "exp",       "cont_combo", "max_cont_combo", "npc",       "ext_info",
        "hide_songs", "crystal",   "v87903BC",  "strength",   "v87903C3",       "v8790466",  "v8790468",
        "v879046A",  "v879046C",  "v879046E",  "v8790470",   "v8790472",       "v8790478",  "v879047A",
        "v879047C",  "v879047E",  "v8790480",  "v8790484",   "v8790488",       "v879048C",  "v8790490",
        "v8790494",  "plus_item0", "plus_value0", "plus_item1", "plus_value1",  "plus_item2", "plus_value2",
        "plus_item3", "plus_value3", "plus_item4", "plus_value4", "v8790498",   "v8790499",  "v879049C",
        "v87904A0",  "v87904A1",  "v87904A2",  NULL};
    for (int i = 0; order[i]; i++)
    {
        int k = fieldIndex(order[i]);
        Field f = *fieldAt((size_t)k);
        if (!strcmp(order[i], "title"))
        {
            int64_t t = rdU8(r);
            if (t)
                p->v[k] = t;
            continue;
        }
        p->v[k] = getField(r, &f);
    }
    rdU16(r); // the province's level bonus
    V(p, "fight_score") = (int32_t)rdU32(r);
    V(p, "v87903AC") = (int32_t)rdU32(r);
    V(p, "coop_score") = (int32_t)rdU32(r);
    V(p, "v87903B4") = (int32_t)rdU32(r);
    V(p, "weticket") = (int32_t)rdU32(r);
    playerSave(p);
}

static void readBlock(IgsRd *r, Player *p, int block)
{
    rdU8(r);
    size_t n = rdU16(r);
    const uint8_t *text = rdRaw(r, n);
    if (text)
        setBlock(p, block, (const char *)text, n);
}

// 0x265 SendResultClothes: 6 capacities, head..element blocks, props
static void onClothes(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
        return;
    static const char *const caps[6] = {"cap_head", "cap_upbody", "cap_downbody", "cap_feet", "cap_back",
                                        "cap_title"};
    for (int i = 0; i < 6; i++)
        V(p, caps[i]) = rdU8(r);
    for (int b = B_HEAD; b <= B_TITLE; b++)
        readBlock(r, p, b);
    readBlock(r, p, B_ELEMENT);
    recolor(p, B_ELEMENT, -5);
    readBlock(r, p, B_PROPS);
    wear(p);
    playerSave(p);
}

// 0x214 SendPlayerClothes: 7 worn ids
static void onWorn(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
        return;
    for (int i = 0; i < 7; i++)
        p->worn[i] = (uint16_t)rdU16(r);
    p->hasWorn = 1;
    wear(p);
    playerSave(p);
}

// 0x26d SendResultPet: u8 0 chosen / 1 after a song, the pet (0 none,
// 1..5), its value
static void onPet(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
        return;
    rdU8(r);
    int slot = (int)rdU8(r), value = (int)rdU16(r);
    V(p, "pet_current") = slot <= 5 ? slot : 0;
    if (slot >= 1 && slot <= 5)
    {
        char name[16];
        snprintf(name, sizeof(name), "pet%d", slot - 1);
        V(p, name) = value > 17999 ? 17999 : value;
    }
    playerSave(p);
}

// 0x268 SendResultFight -> 0x264 the world rank (co-op's in co-op)
static void onFight(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
        return;
    int64_t fight = V(p, "fight_score"), coop = V(p, "coop_score");
    static const char *const order[] = {"won_combo", "won", "lost", "coop_won_combo", "coop_won", "coop_lost"};
    for (size_t i = 0; i < COUNT(order); i++)
        V(p, order[i]) = rdU16(r);
    V(p, "fight_score") = (int32_t)rdU32(r);
    V(p, "v87903AC") = (int32_t)rdU32(r);
    V(p, "coop_score") = (int32_t)rdU32(r);
    V(p, "v87903B4") = (int32_t)rdU32(r);
    if (V(p, "fight_score") > fight)
        monthAdd(p, M_FIGHT, V(p, "fight_score") - fight, 0);
    if (V(p, "coop_score") > coop)
        monthAdd(p, M_COOP, V(p, "coop_score") - coop, 0);
    playerSave(p);
    IgsBuf b = {0};
    int rank = rankOf((int)V(p, "uid"), c->vsMode == 1 ? "coop_score" : "fight_score", 0);
    bufU32(&b, (uint32_t)V(p, "uid"));
    bufU16(&b, (uint32_t)(rank > 999 ? 999 : rank));
    sendBuf(c, 0x264, PLAIN, &b);
}

static void onItems(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
        return;
    readBlock(r, p, B_PROPS);
    playerSave(p);
}

// 0x261: a song's result -> 0x262 the member's place on it this month
static void onSongResult(Cabinet *c, IgsRd *r)
{
    Score s = {0};
    s.song = (uint16_t)rdU16(r);
    s.score = (int32_t)rdU32(r);
    s.diff = (uint8_t)rdU8(r);
    s.fullCombo = (uint8_t)rdU8(r);
    s.mode = (uint8_t)rdU8(r);
    Player *p = current(c);
    s.uid = p ? (int32_t)V(p, "uid") : 0;
    s.store = c->store;
    s.time = (int32_t)igsNow();
    PUSH(scores, s);
    igsOnlineAppend("wedo/scores", &s, sizeof(s));
    if (s.mode == 1 && c->peer && c->peer->player && s.uid >= FIRST_UID)
    {
        // co-op: the second of the pair's results makes the pair's row
        int peer = (int)V(c->peer->player, "uid");
        size_t k = 0;
        while (k < lastScores.count && lastScores.items[k].uid != peer)
            k++;
        if (k < lastScores.count && lastScores.items[k].song == s.song)
        {
            Coop row = {0};
            row.uid1 = s.uid < peer ? s.uid : peer;
            row.uid2 = s.uid < peer ? peer : s.uid;
            row.score = s.score + lastScores.items[k].score;
            row.song = s.song;
            row.diff = s.diff;
            row.time = (int32_t)igsNow();
            PUSH(coops, row);
            igsOnlineAppend("wedo/coop", &row, sizeof(row));
            lastScores.items[k] = lastScores.items[--lastScores.count];
        }
        else
        {
            LastScore l = {s.uid, s.song, s.score};
            for (k = 0; k < lastScores.count && lastScores.items[k].uid != s.uid; k++)
                ;
            if (k < lastScores.count)
                lastScores.items[k] = l;
            else
                PUSH(lastScores, l);
        }
    }
    if (s.uid >= FIRST_UID)
    {
        int rank = songRank(s.song, s.uid, monthStart());
        IgsBuf b = {0};
        bufU32(&b, (uint32_t)s.uid);
        bufU16(&b, s.song);
        bufU8(&b, (uint32_t)(rank > 255 ? 255 : rank));
        sendBuf(c, 0x262, PLAIN, &b);
    }
}

static void onSongPlayed(Cabinet *c, IgsRd *r)
{
    Play x = {0};
    Player *p = current(c);
    x.song = (uint16_t)rdU16(r);
    x.uid = p ? (int32_t)V(p, "uid") : 0;
    x.store = c->store;
    x.time = (int32_t)igsNow();
    PUSH(plays, x);
    igsOnlineAppend("wedo/plays", &x, sizeof(x));
}

// 0x26a: the suite's total and best combo -> 0x26c their places
static void onCombo(Cabinet *c, IgsRd *r)
{
    int32_t total = (int32_t)rdU32(r), best = (int32_t)rdU32(r);
    Player *p = current(c);
    if (!p)
        return;
    // (kept in the extra fields "combo_total" / "combo_best" of the month)
    monthAdd(p, M_COMBO_TOTAL, total, 1);
    monthAdd(p, M_COMBO_BEST, best, 1);
    playerSave(p);
    int placeTotal = 1, placeBest = 1;
    for (size_t i = 0; i < players.count; i++)
    {
        placeTotal += monthValue(players.items[i], M_COMBO_TOTAL) > monthValue(p, M_COMBO_TOTAL);
        placeBest += monthValue(players.items[i], M_COMBO_BEST) > monthValue(p, M_COMBO_BEST);
    }
    IgsBuf b = {0};
    bufU32(&b, (uint32_t)V(p, "uid"));
    bufU16(&b, (uint32_t)(placeTotal > 999 ? 999 : placeTotal));
    bufU16(&b, (uint32_t)(placeBest > 999 ? 999 : placeBest));
    sendBuf(c, 0x26c, PLAIN, &b);
}

static void keepRecord(const char *file, Cabinet *c, int cmd, const uint8_t *data, size_t n)
{
    // u32 time, u32 store, u16 cmd, u32 n, the data
    IgsBuf b = {0};
    bufU32(&b, (uint32_t)igsNow());
    bufU32(&b, (uint32_t)c->store);
    bufU16(&b, (uint32_t)cmd);
    bufU32(&b, (uint32_t)n);
    bufRaw(&b, data, n);
    igsOnlineAppend(file, b.data, b.length);
    bufFree(&b);
}

static const char *rdText(IgsRd *r, size_t n)
{
    rdRaw(r, n);
    return NULL;
}

// 0x269: a credit's play log (NetworkManager::SendResultLog 0x080d7e20):
// kept; its group counter (groupGradeUpdate 0x080d7d80) and the member's
// credits counted
static void onPlayLog(Cabinet *c, IgsRd *r)
{
    keepRecord("wedo/results", c, 0x269, r->data, r->length);
    int uid = (int)rdU32(r);
    rdU8(r);
    int mode = (int)rdU8(r);
    rdU8(r);
    rdU32(r);
    rdU32(r);
    int fighter = (int)rdU32(r);
    rdU8(r);
    rdU8(r);
    int won = (int)rdU8(r);
    rdU32(r);
    rdU8(r);
    int flags = (int)rdU16(r);
    rdText(r, rdU16(r));
    if (fighter > 0)
        rdText(r, rdU8(r));
    if (uid <= 10000 || r->bad)
        return;
    Player *p = playerByUid(uid);
    if (p)
    {
        p->credits++;
        playerSave(p);
    }
    int gid = groupOf(uid);
    if (!gid || flags & 0x1f || mode > 2)
        return;
    if (!fighter)
        mode = 0;
    // fight, co-op, single: won, lost
    int counter = (mode == 2 ? 0 : mode == 1 ? 2 : 4) + (won ? 0 : 1);
    Group *g = groupById(gid);
    g->counters[counter]++;
    groupSave(g);
}

// 0x26e: a mission's result (i32 id, u8 passed, u16 song, i32 progress a, b)
static void onMission(Cabinet *c, IgsRd *r)
{
    int id = (int)rdU32(r), passed = (int)rdU8(r), song = (int)rdU16(r);
    int32_t a = (int32_t)rdU32(r), b = (int32_t)rdU32(r);
    Player *p = current(c);
    if (!p || p->mission != id)
        return;
    if (passed)
    {
        if (!missionPassed(p, id) && p->passedCount < MAX_PASSED)
            p->passed[p->passedCount++] = id;
        if (song)
            addSong(p, song);
        p->mission = 0;
        if (p->passedCount >= missionCount)
            p->passedCount = 0; // the list starts over
        igsOnlineLog("%s: member %d passed mission %d", igsLinkName(c->link), (int)V(p, "uid"), id);
    }
    else
    {
        p->missionA = a;
        p->missionB = b;
    }
    playerSave(p);
}

// 0x161 (PDTContinue): u8 0, i32 mission -> 0x162 the EXP rate, the
// mission still open
static void onGameValue(Cabinet *c, IgsRd *r)
{
    rdU8(r);
    int id = (int)rdU32(r);
    Player *p = current(c);
    int open = p && id > 0 && p->mission == id && p->missionEnd > igsNow();
    IgsBuf b = {0};
    bufU16(&b, (uint32_t)activityRate());
    bufU8(&b, (uint32_t)open);
    sendBuf(c, 0x162, AES, &b);
}

static const Item *itemByCode(const char *code)
{
    for (size_t i = 0; i < items.count; i++)
        if (!strcmp(items.items[i].code, code))
            return &items.items[i];
    return NULL;
}

// 0x271: a trade the game priced and paid (PDTMarket::WritePlayerData): u8
// op, i32 WeTickets, i32 crystals after it, i8 L (negative for op 8),
// code[L], then what changed -> 0x272 0 kept, else undone on the cabinet
static void onMarket(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
    {
        sendByte(c, 0x272, AES, 0xff);
        return;
    }
    int op = (int)rdU8(r);
    int32_t weticket = (int32_t)rdU32(r), crystal = (int32_t)rdU32(r);
    int n = (int8_t)rdU8(r);
    n = n < 0 ? -n : n;
    char code[16] = "";
    const uint8_t *s = rdRaw(r, (size_t)n);
    if (s)
        memcpy(code, s, (size_t)(n < 15 ? n : 15));
    static const int ops[] = {0, 1, 2, 3, 4, 8, 11, 12, 13, 14, 15};
    int known = 0;
    for (size_t i = 0; i < COUNT(ops); i++)
        known |= ops[i] == op;
    const Item *item = itemByCode(code);
    if (weticket < 0 || crystal < 0 || !known || (items.count && !item))
    {
        igsOnlineLog("%s: member %d market op %d %s refused", igsLinkName(c->link), (int)V(p, "uid"), op, code);
        sendByte(c, 0x272, AES, 0xfe);
        return;
    }
    if (item && op != 8)
    {
        int vip = V(p, "vip_until") > 0;
        const char *currency = item->currency == 0 ? "credits" : item->currency == 1 ? "crystals" : "WeTickets";
        int price = item->currency == 0   ? item->credit
                    : item->currency == 1 ? (vip && item->vip ? item->vip : item->crystal)
                                          : item->weticket;
        igsOnlineLog("%s: member %d buys %s (%d %s; spent %lld crystals, %lld WeTickets)", igsLinkName(c->link),
                     (int)V(p, "uid"), code, price, currency, (long long)(V(p, "crystal") - crystal),
                     (long long)(V(p, "weticket") - weticket));
    }
    V(p, "weticket") = weticket;
    V(p, "crystal") = crystal;
    if (op == 0 || op == 8)
        readBlock(r, p, B_PROPS);
    else if (op == 1)
    {
        V(p, "skin") = rdU8(r);
        V(p, "face") = rdU8(r);
    }
    else if (op == 2)
        readBlock(r, p, B_TALKS);
    else if (op == 4 || op == 12)
        for (int b = B_HEAD; b <= B_BACK; b++)
            readBlock(r, p, b);
    else if (op == 11)
    {
        static const char *const caps[7] = {"cap_head", "cap_upbody", "cap_downbody", "cap_feet",
                                            "cap_back", "cap_title",  "cap_luckybag"};
        for (int i = 0; i < 7; i++)
            V(p, caps[i]) = rdU8(r);
    }
    else if (op == 13)
        V(p, "cap_luckybag") = rdU8(r);
    else if (op == 14)
        addSong(p, (int)rdU16(r));
    playerSave(p);
    sendByte(c, 0x272, AES, 0);
}

// a weighted pick (entries of weight 0 never come up)
static const Entry *pick(const Entries *e, int (*keep)(const Entry *, void *), void *arg)
{
    int total = 0;
    for (size_t i = 0; i < e->count; i++)
        if (e->items[i].weight > 0 && (!keep || keep(&e->items[i], arg)))
            total += e->items[i].weight;
    if (total <= 0)
        return NULL;
    int x = rand() % total;
    for (size_t i = 0; i < e->count; i++)
        if (e->items[i].weight > 0 && (!keep || keep(&e->items[i], arg)))
        {
            x -= e->items[i].weight;
            if (x < 0)
                return &e->items[i];
        }
    return NULL;
}

static const Entry *weekSong(void)
{
    struct tm tm;
    localNow(&tm);
    int week = (tm.tm_yday - (tm.tm_wday + 6) % 7 + 10) / 7;
    week = week < 1 ? 1 : week > 52 ? 52 : week;
    for (size_t i = 0; i < weekSongs.count; i++)
        if (weekSongs.items[i].week == week)
            return &weekSongs.items[i];
    return NULL;
}

static const Entry *monthSong(void)
{
    struct tm tm;
    localNow(&tm);
    int md = (tm.tm_mon + 1) * 100 + tm.tm_mday;
    for (size_t i = 0; i < monthSongs.count; i++)
    {
        const Entry *e = &monthSongs.items[i];
        int a = e->from[0] * 100 + e->from[1], b = e->to[0] * 100 + e->to[1];
        if (a <= b ? a <= md && md <= b : md >= a || md <= b)
            return e;
    }
    return NULL;
}

static int songKindKept(const Entry *e, void *arg)
{
    int flags = *(int *)arg;
    if (!strcmp(e->key, "AA"))
        return !(flags & 1) && weekSong();
    if (!strcmp(e->key, "AB"))
        return !(flags & 2) && monthSong();
    return 1;
}

static int noBox(const Entry *e, void *arg)
{
    (void)arg;
    return e->kind != 2;
}

// 0x273 -> 0x274: a lucky bag drawn with the game's own tables
// (script/luckybag.lua.out, IGS's RandomLuckyBag): a text the game splits
// at commas (W2LuckyBag::DataDecode): 1,song / 2,slots / 3,part,id,id2,five
// attribute flags,uses / 4,crystals. Attributes and uses: one attribute
// ("single"), two ("double") or a special one without a use limit.
static void onLuckyBag(Cabinet *c, IgsRd *r)
{
    rdU8(r);
    int flags = (int)rdU16(r);
    Player *p = current(c);
    char text[96] = "";
    const Entry *t = p ? pick(&bagTypes, V(p, "cap_luckybag") >= LUCKYBAG_CAP ? noBox : NULL, NULL) : NULL;
    if (!t)
    {
        sendByte(c, 0x274, AES, 0xff);
        return;
    }
    if (t->kind == 1)
    {
        const Entry *k = pick(&songTypes, songKindKept, &flags), *s = NULL;
        if (k && !strcmp(k->key, "AA"))
            s = weekSong();
        else if (k && !strcmp(k->key, "AB"))
            s = monthSong();
        else if (k && !strcmp(k->key, "AC"))
            s = pick(&limitSongs, NULL, NULL);
        else
            s = pick(&normalSongs, NULL, NULL);
        snprintf(text, sizeof(text), "1,%d", s ? s->id : 1);
    }
    else if (t->kind == 2)
        snprintf(text, sizeof(text), "2,1");
    else if (t->kind == 4)
    {
        const Entry *e = pick(&crystals, NULL, NULL);
        snprintf(text, sizeof(text), "4,%d", e ? e->amount : 10);
    }
    else
    {
        int part = 0;
        while (part < 5 && clothParts[part] != t->part)
            part++;
        const Entry *e = part < 5 ? pick(&cloth[part], NULL, NULL) : NULL;
        const Entry *kind = pick(&attributeTypes, NULL, NULL);
        int attributes[8] = {0}, n = attributeCount > 8 ? 8 : attributeCount;
        int count = kind && kind->key[1] == 'B' ? 2 : 1;
        for (int i = 0; i < count && n;)
        {
            int k = rand() % n;
            if (!attributes[k])
            {
                attributes[k] = 1;
                i++;
            }
        }
        int uses = kind && kind->key[1] == 'A' ? 0 : usesLow + rand() % (usesHigh - usesLow + 1);
        int at = snprintf(text, sizeof(text), "3,%d,%d,%d", t->part, e ? e->id : 1, e ? e->id2 : 1);
        for (int i = 0; i < n; i++)
            at += snprintf(text + at, sizeof(text) - (size_t)at, ",%d", attributes[i]);
        snprintf(text + at, sizeof(text) - (size_t)at, ",%d", uses);
    }
    IgsBuf b = {0};
    bufU8(&b, 0);
    bufU16(&b, (uint32_t)strlen(text));
    bufRaw(&b, text, strlen(text));
    sendBuf(c, 0x274, AES, &b);
    igsOnlineLog("%s: member %d lucky bag %s", igsLinkName(c->link), (int)V(p, "uid"), text);
}

static void onWeticket(Cabinet *c, IgsRd *r)
{
    Player *p = current(c);
    if (!p)
        return;
    V(p, "weticket") = (int32_t)rdU32(r);
    playerSave(p);
}

static void onStoreCoin(Cabinet *c, IgsRd *r)
{
    Store *s = storeById(c->store);
    if (!s)
        return;
    s->coins = (int)rdU8(r);
    s->credits = (int)rdU8(r);
    storeSave(s);
}

static void sendText(Cabinet *c, int cmd, const char *text, size_t max)
{
    size_t n = strlen(text);
    cabinetSend(c, cmd, AES, (const uint8_t *)text, n < max ? n : max);
}

static void onConditions(Cabinet *c)
{
    // 0x16a: none (u8 0: the game shows none of them)
    sendByte(c, 0x16a, AES, 0);
}

static void onCsvList(Cabinet *c)
{
    sendByte(c, 0x16c, AES, 0); // the cabinet's own list kept
    sendByte(c, 0x163, AES, 0); // and its songs' flags asked (0x164)
}

static void putStoreNames(IgsBuf *b, int store)
{
    uint8_t name1[10], name2[16];
    storeNames(store, name1, name2);
    bufRaw(b, name1, 10);
    bufRaw(b, name2, 16);
}

// 0x137 -> 0x138: this month's best members on a song (7 at most)
static void onRankSong(Cabinet *c, IgsRd *r)
{
    int song = (int)rdU16(r);
    size_t n;
    Best *best = songTop(song, monthStart(), &n);
    IgsBuf b = {0};
    bufU16(&b, (uint32_t)song);
    bufU8(&b, 0);
    bufU16(&b, 0);
    bufU16(&b, 0);
    for (size_t i = 0; i < n && i < 7; i++)
    {
        Player *p = playerByUid(best[i].uid);
        bufRaw(&b, p ? p->name : NULL, 14);
        bufU32(&b, (uint32_t)best[i].score);
        putStoreNames(&b, p ? (int)p->store : c->store);
    }
    free(best);
    sendBuf(c, 0x138, ZLIB, &b);
}

// 0x145 -> 0x146: this month's best pairs on a song
static void onRankSongCoop(Cabinet *c, IgsRd *r)
{
    int song = (int)rdU16(r);
    int64_t since = monthStart();
    IgsBuf b = {0};
    bufU16(&b, (uint32_t)song);
    bufU16(&b, 0);
    bufU16(&b, 0);
    bufZero(&b, 32);
    // the best of each pair, best first
    Coop *best = malloc((coops.count + 1) * sizeof(*best));
    size_t n = 0;
    for (size_t i = 0; i < coops.count; i++)
    {
        const Coop *x = &coops.items[i];
        if (x->song != song || x->time < since)
            continue;
        size_t k = 0;
        while (k < n && !(best[k].uid1 == x->uid1 && best[k].uid2 == x->uid2))
            k++;
        if (k == n)
            best[n++] = *x;
        else if (x->score > best[k].score)
            best[k] = *x;
    }
    for (size_t i = 0; i < n; i++)
        for (size_t k = i + 1; k < n; k++)
            if (best[k].score > best[i].score)
            {
                Coop t = best[i];
                best[i] = best[k];
                best[k] = t;
            }
    for (size_t i = 0; i < n && i < 7; i++)
    {
        Player *a = playerByUid(best[i].uid1), *z = playerByUid(best[i].uid2);
        bufRaw(&b, a ? a->name : NULL, 14);
        bufRaw(&b, z ? z->name : NULL, 14);
        bufU32(&b, (uint32_t)best[i].score);
        bufU8(&b, best[i].diff);
        bufU8(&b, 0);
    }
    free(best);
    sendBuf(c, 0x146, ZLIB, &b);
}

// the 13-byte avatar of a board's first: u8 present, skin, face, 5 items worn
static void putAvatar(IgsBuf *b, Player *p)
{
    if (!p)
    {
        bufZero(b, 13);
        return;
    }
    bufU8(b, 1);
    bufU8(b, (uint32_t)V(p, "skin"));
    bufU8(b, (uint32_t)V(p, "face"));
    for (int k = B_HEAD; k <= B_BACK; k++)
    {
        uint8_t colours[5];
        bufU16(b, (uint32_t)wornItem(p, k, colours));
    }
}

// the player boards (PDTShowRanking): 0x131 fight all time, 0x13d fight
// this month, 0x141 co-op all time, 0x143 co-op this month (52-byte
// entries), 0x147 suite score and 0x149 suite best combo this month (49)
static void onRankPlayers(Cabinet *c, int cmd)
{
    const char *key = cmd == 0x131 || cmd == 0x13d ? "fight_score"
                      : cmd == 0x141 || cmd == 0x143 ? "coop_score"
                      : cmd == 0x147                 ? "combo_total"
                                                     : "combo_best";
    int month = cmd != 0x131 && cmd != 0x141, size = cmd >= 0x147 ? 49 : 52;
    size_t n;
    Ranked *r = ranked(key, month, &n);
    n = n > 30 ? 30 : n;
    IgsBuf b = {0};
    putAvatar(&b, n ? r[0].p : NULL);
    for (size_t i = 0; i < n; i++)
    {
        Player *p = r[i].p;
        bufU8(&b, (uint32_t)V(p, "sex"));
        bufU16(&b, (uint32_t)V(p, "level"));
        bufU16(&b, (uint32_t)V(p, "title"));
        bufRaw(&b, p->name, 14);
        if (size == 52)
        {
            bufU16(&b, 0);
            bufU8(&b, 0);
            putStoreNames(&b, (int)p->store);
            bufU32(&b, (uint32_t)r[i].value);
        }
        else
        {
            bufU32(&b, (uint32_t)r[i].value);
            putStoreNames(&b, (int)p->store);
        }
    }
    free(r);
    sendBuf(c, cmd + 1, ZLIB, &b);
}

// 0x134 -> 0x135: this store's plays (all time), its place last week and
// this week; the stores by this week's plays (province, names, plays,
// places gained since last week)
static void onRankStore(Cabinet *c)
{
    typedef struct
    {
        int store, n;
    } Count;
    int64_t weeks[2] = {weekStart(0), weekStart(1)};
    Count *lists[2];
    size_t counts[2];
    for (int w = 0; w < 2; w++)
    {
        lists[w] = calloc(stores.count + 1, sizeof(Count));
        counts[w] = 0;
        for (size_t i = 0; i < plays.count; i++)
        {
            const Play *x = &plays.items[i];
            if (!x->store || x->time < weeks[w] || (w == 1 && x->time >= weeks[0]))
                continue;
            size_t k = 0;
            while (k < counts[w] && lists[w][k].store != x->store)
                k++;
            if (k == counts[w])
            {
                if (counts[w] > stores.count)
                    continue;
                lists[w][counts[w]++] = (Count){x->store, 0};
            }
            lists[w][k].n++;
        }
        for (size_t i = 0; i < counts[w]; i++)
            for (size_t k = i + 1; k < counts[w]; k++)
                if (lists[w][k].n > lists[w][i].n)
                {
                    Count t = lists[w][i];
                    lists[w][i] = lists[w][k];
                    lists[w][k] = t;
                }
    }
    int total = 0;
    for (size_t i = 0; i < plays.count; i++)
        total += plays.items[i].store == c->store;
    int placeLast = 0, placeNow = 0;
    for (size_t i = 0; i < counts[1]; i++)
        if (lists[1][i].store == c->store)
            placeLast = (int)i + 1;
    for (size_t i = 0; i < counts[0]; i++)
        if (lists[0][i].store == c->store)
            placeNow = (int)i + 1;
    IgsBuf b = {0};
    bufU32(&b, (uint32_t)total);
    bufU8(&b, (uint32_t)(placeLast > 255 ? 255 : placeLast));
    bufU8(&b, (uint32_t)(placeNow > 255 ? 255 : placeNow));
    for (size_t i = 0; i < counts[0] && i < 30; i++)
    {
        Store *s = storeById(lists[0][i].store);
        int before = 0;
        for (size_t k = 0; k < counts[1]; k++)
            if (lists[1][k].store == lists[0][i].store)
                before = (int)k + 1;
        int gained = before ? before - (int)(i + 1) : 0;
        bufU8(&b, (uint32_t)((s ? s->province : 0) % 36));
        putStoreNames(&b, lists[0][i].store);
        bufU16(&b, (uint32_t)(lists[0][i].n > 0xffff ? 0xffff : lists[0][i].n));
        bufU8(&b, (uint32_t)(gained < -99 ? -99 : gained > 99 ? 99 : gained));
    }
    free(lists[0]);
    free(lists[1]);
    sendBuf(c, 0x135, ZLIB, &b);
}

// ---------------------------------------------------------------------------
// Versus (two cabinets on this server).

// a fighter list entry (15 bytes, 0x221 / 0x224)
static void putFighter(IgsBuf *b, Cabinet *c)
{
    Player *p = c->player;
    Store *s = storeById(c->store);
    bufU32(b, (uint32_t)V(p, "uid"));
    bufU16(b, (uint32_t)V(p, "level"));
    bufU8(b, 0);
    bufU8(b, (uint32_t)((s ? s->province : 0) % 36));
    bufU8(b, (uint32_t)(c->contest && c->contestMode == 1 ? 1 : 2));
    bufU16(b, (uint32_t)V(p, "won_combo"));
    bufU16(b, (uint32_t)V(p, "strength"));
    bufU8(b, 0);
    bufU8(b, 0);
}

// a fighter's profile (144 bytes, 0x226, 0x237)
static void putVsInfo(IgsBuf *b, Cabinet *c, Player *p)
{
    Store *s = storeById(c->store);
    bufU32(b, (uint32_t)V(p, "uid"));
    bufU8(b, (uint32_t)V(p, "sex"));
    bufU8(b, (uint32_t)V(p, "skin"));
    bufU8(b, (uint32_t)V(p, "face"));
    bufRaw(b, p->name, 14);
    static const char *const counts[] = {"level", "title", "won_combo", "won", "lost"};
    for (size_t i = 0; i < COUNT(counts); i++)
        bufU16(b, (uint32_t)V(p, counts[i]));
    int rank = rankOf((int)V(p, "uid"), "fight_score", 0);
    bufU16(b, (uint32_t)(rank > 999 ? 999 : rank));
    for (int k = B_HEAD; k <= B_BACK; k++)
    {
        uint8_t colours[5];
        bufU16(b, (uint32_t)wornItem(p, k, colours));
        bufRaw(b, colours, 5);
    }
    uint8_t colours[5];
    int element = wornItem(p, B_ELEMENT, colours);
    bufRaw(b, colours, 5);
    bufU16(b, (uint32_t)element);
    bufU8(b, (uint32_t)((s ? s->province : 0) % 36));
    putStoreNames(b, c->store);
    bufU16(b, (uint32_t)(c->store & 0xffff));
    bufU16(b, (uint32_t)V(p, "strength"));
    bufU8(b, (uint32_t)V(p, "v87903BC"));
    bufU8(b, (uint32_t)V(p, "v87904A0"));
    bufU8(b, 0);
    int pet = (int)V(p, "pet_current") - 1;
    pet = pet < 0 ? 0 : pet;
    char petName[16];
    snprintf(petName, sizeof(petName), "pet%d", pet);
    bufU8(b, (uint32_t)pet);
    bufU16(b, (uint32_t)V(p, petName));
    bufU32(b, (uint32_t)V(p, "fight_score"));
    bufU32(b, (uint32_t)V(p, "coop_score"));
    bufU8(b, V(p, "vip_until") > igsNow());
    bufU8(b, (uint32_t)(V(p, "user_feature") & 1));
    GroupBlock g;
    int gid = groupOf((int)V(p, "uid"));
    if (gid && groupBlock(gid, &g))
    {
        bufU32(b, (uint32_t)gid);
        bufRaw(b, g.name, 16);
        bufU16(b, (uint32_t)g.v[1]);
    }
    else
        bufZero(b, 22);
}

static void unlink_(Cabinet *c)
{
    if (c->peer)
    {
        c->peer->peer = NULL;
        c->peer = NULL;
    }
}

// 0x223 (all) / 0x222 (this store): the cabinets waiting with a contest
// open -> 0x221 / 0x224
static void onSearch(Cabinet *c, int cmd)
{
    IgsBuf b = {0};
    int n = 0;
    for (Cabinet *o = cabinets; o && n < 8; o = o->next)
        if (o != c && o->state == S_ONLINE && o->contest && o->player && !o->peer &&
            (cmd == 0x223 || o->store == c->store))
        {
            putFighter(&b, o);
            n++;
        }
    sendBuf(c, cmd == 0x223 ? 0x221 : 0x224, PLAIN, &b);
}

static void onVsInfo(Cabinet *c, IgsRd *r)
{
    Cabinet *o = cabinetOf((int)rdU32(r));
    IgsBuf b = {0};
    if (o)
        putVsInfo(&b, o, o->player);
    sendBuf(c, 0x226, ZLIB, &b);
}

static void onContestOpen(Cabinet *c, IgsRd *r)
{
    c->contestDiff = (int)rdU8(r);
    c->contestMode = (int)rdU8(r);
    c->contest = 1;
}

static void onContestClose(Cabinet *c, IgsRd *r)
{
    Cabinet *peer = c->peer;
    c->contest = 0;
    unlink_(c);
    if (peer)
        cabinetSend(peer, 0x232, PLAIN, r->data, r->length);
}

// 0x233: a challenge -> the other cabinet's 0x237 (the challenger's profile)
static void onChallenge(Cabinet *c, IgsRd *r)
{
    int uid = (int)rdU32(r);
    Cabinet *o = cabinetOf(uid);
    if (!o || !o->contest || o->peer || !c->player)
    {
        IgsBuf b = {0};
        bufU32(&b, (uint32_t)uid);
        bufU8(&b, 0);
        sendBuf(c, 0x235, PLAIN, &b);
        return;
    }
    o->pendingChallenger = c;
    IgsBuf b = {0};
    putVsInfo(&b, c, c->player);
    sendBuf(o, 0x237, PLAIN, &b);
}

// 0x234 accepted / 0x235 refused: to the challenger
static void onContestAnswer(Cabinet *c, int cmd, IgsRd *r)
{
    Cabinet *a = c->pendingChallenger;
    c->pendingChallenger = NULL;
    if (!a)
        return;
    cabinetSend(a, cmd, PLAIN, r->data, r->length);
    if (cmd == 0x234)
    {
        unlink_(c);
        unlink_(a);
        c->peer = a;
        a->peer = c;
        c->vsMode = a->vsMode = c->contest ? c->contestMode : 2;
        igsOnlineLog("%s: versus with %s", igsLinkName(c->link), igsLinkName(a->link));
    }
}

static void onRelay(Cabinet *c, int cmd, int mode, IgsRd *r)
{
    if (c->peer)
        cabinetSend(c->peer, cmd, mode, r->data, r->length);
    else if (cmd == 0x253)
        sendByte(c, 0x253, PLAIN, 0);
}

static void onStart(Cabinet *c, IgsRd *r)
{
    cabinetSend(c, 0x252, PLAIN, r->data, r->length);
    if (c->peer)
        cabinetSend(c->peer, 0x252, PLAIN, r->data, r->length);
}

// ---------------------------------------------------------------------------
// The link's messages.

static int onMessage(Cabinet *c, int cmd, int mode, IgsRd *r)
{
    if (igsOnlineVerbose)
        igsOnlineLog("%s -> %#05x mode %d, %zu bytes", igsLinkName(c->link), cmd, mode, r->length);
    if (c->state == S_NEW)
    {
        if (cmd == 0x21)
        {
            // the registration: 0x22 the challenge
            igsRandom(c->challenge, 16);
            cabinetSend(c, 0x22, AES, c->challenge, 16);
            c->state = S_REGISTER;
            return 1;
        }
        if (cmd == 0x11)
        {
            c->store = (int)rdU32(r);
            Store *s = storeById(c->store);
            if (!s)
            {
                igsOnlineLog("%s: store %d unknown here (a new server): its registration is cleared, it "
                             "registers again at its next start",
                             igsLinkName(c->link), c->store);
                return 0;
            }
            memcpy(c->keycpu, s->keycpu, 16);
            memcpy(c->keymac, s->keymac, 6);
            if (r->length >= 42)
            {
                // province, area, store name, versions, coins, credits, channel
                s->province = r->data[4];
                memcpy(s->name1, r->data + 5, 10);
                memcpy(s->name2, r->data + 15, 16);
            }
            s->seen = igsNow();
            storeSave(s);
            igsRandom(c->challenge, 8);
            int64_t now = igsNow();
            IgsBuf b = {0};
            bufRaw(&b, c->challenge, 8);
            // the time: the game sets its clock from it only between
            // 2008-07-07 and 2023-07-04
            bufU32(&b, (uint32_t)now);
            bufU32(&b, 0);
            bufU16(&b, 0);
            bufU16(&b, WORLD_FEATURE);
            bufU16(&b, (uint32_t)worldSeed());
            bufU8(&b, WORLD_LEVEL);
            bufU8(&b, 0); // ping test
            bufU8(&b, 0); // sign-up reminder
            sendBuf(c, 0x12, AES, &b);
            c->state = S_LOGIN;
            return 1;
        }
        igsOnlineLog("%s: %#05x before the login", igsLinkName(c->link), cmd);
        return 0;
    }
    if (c->state == S_REGISTER)
    {
        if (cmd != 0x23 || r->length != 38)
            return 0;
        uint8_t mac[16];
        loginHmac(c->challenge, r->data + 16, r->data + 32, mac);
        if (memcmp(mac, r->data, 16))
        {
            igsOnlineLog("%s: registration: bad HMAC", igsLinkName(c->link));
            return 0;
        }
        memcpy(c->keycpu, r->data + 16, 16);
        memcpy(c->keymac, r->data + 32, 6);
        c->store = storeRegister(c->keycpu, c->keymac);
        useCabinetKeys(c);
        IgsBuf b = {0};
        bufU32(&b, (uint32_t)c->store);
        sendBuf(c, 0x24, AES, &b);
        igsOnlineLog("%s: registered as store %d", igsLinkName(c->link), c->store);
        return 1; // the cabinet closes the link and logs in
    }
    if (c->state == S_LOGIN)
    {
        uint8_t mac[16];
        if (cmd != 0x13 || r->length != 16)
            return 0;
        loginHmac(c->challenge, c->keycpu, c->keymac, mac);
        if (memcmp(mac, r->data, 16))
        {
            igsOnlineLog("%s: login: bad HMAC (the store's keys differ)", igsLinkName(c->link));
            return 0;
        }
        useCabinetKeys(c);
        c->state = S_ONLINE;
        sendByte(c, 0x14, AES, 0);
        pushPopular(c);
        igsOnlineLog("%s: store %d online", igsLinkName(c->link), c->store);
        return 1;
    }
    switch (cmd)
    {
    case 0x211:
        onPlayerLogin(c, r);
        break;
    case 0x213:
        c->player = NULL;
        break;
    case 0x214:
        onWorn(c, r);
        break;
    case 0x215:
        onCreateAccount(c, r);
        break;
    case 0x217:
        onCreateInfo(c, r);
        break;
    case 0x219:
        onUpdateInfo(c, r);
        break;
    case 0x21b:
        onPassword(c, r);
        break;
    case 0x21c:
        onTransfer(c, r);
        break;
    case 0x261:
        onSongResult(c, r);
        break;
    case 0x263:
        onCount(c, r);
        break;
    case 0x265:
        onClothes(c, r);
        break;
    case 0x267:
        onSongPlayed(c, r);
        break;
    case 0x268:
        onFight(c, r);
        break;
    case 0x269:
        onPlayLog(c, r);
        break;
    case 0x26a:
        onCombo(c, r);
        break;
    case 0x26b:
        onItems(c, r);
        break;
    case 0x26d:
        onPet(c, r);
        break;
    case 0x26e:
        onMission(c, r);
        break;
    case 0x271:
        onMarket(c, r);
        break;
    case 0x273:
        onLuckyBag(c, r);
        break;
    case 0x275:
        onWeticket(c, r);
        break;
    case 0x161:
        onGameValue(c, r);
        break;
    case 0x165:
        sendText(c, 0x166, ticker, 511);
        break;
    case 0x167:
        sendText(c, 0x168, notice, 1023);
        break;
    case 0x169:
        onConditions(c);
        break;
    case 0x16b:
        onCsvList(c);
        break;
    case 0x16e:
        sendByte(c, 0x16d, AES, 0); // no update (0x16f would write a file)
        break;
    case 0x151:
        onStoreCoin(c, r);
        break;
    case 0x153:
    case 0x152:
    case 0x154:
    case 0x164:
    case 0x16d:
    case 0x172:
        keepRecord("wedo/book", c, cmd, r->data, r->length);
        break;
    case 0x137:
        onRankSong(c, r);
        break;
    case 0x145:
        onRankSongCoop(c, r);
        break;
    case 0x134:
        onRankStore(c);
        break;
    case 0x131:
    case 0x13d:
    case 0x141:
    case 0x143:
    case 0x147:
    case 0x149:
        onRankPlayers(c, cmd);
        break;
    case 0x222:
    case 0x223:
        onSearch(c, cmd);
        break;
    case 0x225:
        onVsInfo(c, r);
        break;
    case 0x231:
        onContestOpen(c, r);
        break;
    case 0x232:
        onContestClose(c, r);
        break;
    case 0x233:
        onChallenge(c, r);
        break;
    case 0x234:
    case 0x235:
        onContestAnswer(c, cmd, r);
        break;
    case 0x252:
        onStart(c, r);
        break;
    case 0x236:
    case 0x241:
    case 0x242:
    case 0x243:
    case 0x250:
    case 0x251:
    case 0x253:
    case 0x255:
        onRelay(c, cmd, mode, r);
        break;
    default:
        igsOnlineLog("%s: %#05x (%zu bytes) not handled", igsLinkName(c->link), cmd, r->length);
        break;
    }
    return 1;
}

static void *wedoOpen(IgsLink *link)
{
    Cabinet *c = calloc(1, sizeof(*c));
    c->link = link;
    useStaticKeys(c);
    c->vsMode = 2;
    c->next = cabinets;
    cabinets = c;
    return c;
}

static int wedoFrame(void *state, const uint8_t *frame, size_t n)
{
    Cabinet *c = state;
    if (n < 2)
        return 0;
    uint16_t head = (uint16_t)(frame[0] | frame[1] << 8);
    bufRaw(&c->pending, frame + 2, n - 2);
    if (head & 0xc000)
        return c->pending.length < 6000000;
    size_t length;
    uint8_t *data = decodeBody(c, head >> 12 & 3, c->pending.data, c->pending.length, &length);
    c->pending.length = 0;
    if (!data)
    {
        igsOnlineLog("%s: %#05x mode %d: not decoded", igsLinkName(c->link), head & 0xfff, head >> 12 & 3);
        return 1;
    }
    IgsRd r = {data, length, 0, 0};
    int keep = onMessage(c, head & 0xfff, head >> 12 & 3, &r);
    free(data);
    return keep;
}

static void wedoClose(void *state)
{
    Cabinet *c = state;
    if (c->peer)
    {
        Cabinet *peer = c->peer;
        unlink_(c);
        sendByte(peer, 0x232, PLAIN, 0);
    }
    for (Cabinet *o = cabinets; o; o = o->next)
        if (o->pendingChallenger == c)
            o->pendingChallenger = NULL;
    for (Cabinet **p = &cabinets; *p; p = &(*p)->next)
        if (*p == c)
        {
            *p = c->next;
            break;
        }
    if (c->guest)
        playerFree(c->guest);
    bufFree(&c->pending);
    free(c);
}

// ---------------------------------------------------------------------------
// The start: the files, the game's data.

static void loadPlayers(void)
{
    DIR *d = opendir(igsOnlinePath("wedo/players"));
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        int uid = atoi(e->d_name);
        if (uid <= 0 || strchr(e->d_name, '.'))
            continue;
        Player *p = playerLoad(uid);
        if (p)
            PUSH(players, p);
    }
    if (d)
        closedir(d);
}

static void loadStores(void)
{
    DIR *d = opendir(igsOnlinePath("wedo/stores"));
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        int id = atoi(e->d_name);
        char name[64];
        if (id <= 0 || strchr(e->d_name, '.'))
            continue;
        snprintf(name, sizeof(name), "wedo/stores/%d", id);
        char *text = (char *)igsOnlineLoad(name, NULL);
        IgsKv kv;
        kvParse(&kv, text);
        free(text);
        Store s = {0};
        s.id = id;
        kvHex(&kv, "keycpu", s.keycpu, 16);
        kvHex(&kv, "keymac", s.keymac, 6);
        kvHex(&kv, "name1", s.name1, 10);
        kvHex(&kv, "name2", s.name2, 16);
        s.province = (int)kvInt(&kv, "province", 0);
        s.coins = (int)kvInt(&kv, "coins", 0);
        s.credits = (int)kvInt(&kv, "credits", 0);
        s.created = kvInt(&kv, "created", 0);
        s.seen = kvInt(&kv, "seen", 0);
        kvFree(&kv);
        PUSH(stores, s);
    }
    if (d)
        closedir(d);
    if (!storeById(DEFAULT_STORE))
        storeAdd(DEFAULT_STORE, defaultKeycpu, defaultKeymac);
}

static void loadGroups(void)
{
    DIR *d = opendir(igsOnlinePath("wedo/groups"));
    struct dirent *e;
    while (d && (e = readdir(d)))
    {
        int id = atoi(e->d_name);
        char name[64];
        if (id <= 0 || strchr(e->d_name, '.'))
            continue;
        snprintf(name, sizeof(name), "wedo/groups/%d", id);
        char *text = (char *)igsOnlineLoad(name, NULL);
        IgsKv kv;
        kvParse(&kv, text);
        free(text);
        Group g = {0};
        g.id = id;
        kvHex(&kv, "name", g.name, 16);
        g.leader = (int)kvInt(&kv, "leader", 0);
        g.song = (int)kvInt(&kv, "song", 0);
        g.maxMembers = (int)kvInt(&kv, "max", 30);
        for (int i = 0; i < 6; i++)
            g.counters[i] = (int)kvInt(&kv, groupCounters[i], 0);
        g.memberCount = parseList(kvGet(&kv, "members"), g.members, 64);
        kvFree(&kv);
        PUSH(groups, g);
    }
    if (d)
        closedir(d);
}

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

// --- the game's Lua: the lucky bag tables -----------------------------------

typedef struct
{
    void *(*newState)(void);
    void (*openLibs)(void *);
    int (*loadBuffer)(void *, const char *, size_t, const char *);
    int (*pcall)(void *, int, int, int);
    void (*getField)(void *, int, const char *);
    void (*rawGetI)(void *, int, int);
    double (*toNumber)(void *, int);
    const char *(*toLString)(void *, int, size_t *);
    size_t (*objLen)(void *, int);
    void (*setTop)(void *, int);
    int (*type)(void *, int);
    void (*close)(void *);
} Lua;

#define LUA_GLOBALSINDEX (-10002)
#define LUA_TTABLE 5

static double luaNumberAt(const Lua *lua, void *L, int index)
{
    lua->rawGetI(L, -1, index);
    double v = lua->toNumber(L, -1);
    lua->setTop(L, -2);
    return v;
}

static void luaStringAt(const Lua *lua, void *L, int index, char *out, size_t max)
{
    lua->rawGetI(L, -1, index);
    size_t n = 0;
    const char *s = lua->toLString(L, -1, &n);
    snprintf(out, max, "%.*s", (int)(s ? n : 0), s ? s : "");
    lua->setTop(L, -2);
}

// a global table's entries: what each kind of row holds
enum
{
    ROW_ITEM_TYPE,  // kind, name, weight, -, part
    ROW_SONG_TYPE,  // key, name, weight
    ROW_WEEK,       // id, name, weight, week
    ROW_MONTH,      // id, name, weight, {from month, day, to month, day}
    ROW_SONG,       // id, name, weight
    ROW_CLOTH,      // id, name, weight, id2
    ROW_ATTRIBUTE,  // key, name, weight
    ROW_CRYSTAL,    // [3] weight, [5] amount
};

static void luaRows(const Lua *lua, void *L, const char *global, int row, Entries *out)
{
    lua->getField(L, LUA_GLOBALSINDEX, global);
    if (lua->type(L, -1) != LUA_TTABLE)
    {
        lua->setTop(L, -2);
        igsOnlineLog("We Dancing: the lucky bags' %s is missing", global);
        return;
    }
    size_t n = lua->objLen(L, -1);
    for (size_t i = 1; i <= n; i++)
    {
        lua->rawGetI(L, -1, (int)i);
        if (lua->type(L, -1) == LUA_TTABLE)
        {
            Entry e = {0};
            switch (row)
            {
            case ROW_ITEM_TYPE:
                e.kind = (int)luaNumberAt(lua, L, 1);
                e.weight = (int)luaNumberAt(lua, L, 3);
                e.part = (int)luaNumberAt(lua, L, 5);
                break;
            case ROW_SONG_TYPE:
            case ROW_ATTRIBUTE:
                luaStringAt(lua, L, 1, e.key, sizeof(e.key));
                e.weight = (int)luaNumberAt(lua, L, 3);
                break;
            case ROW_CRYSTAL:
                e.weight = (int)luaNumberAt(lua, L, 3);
                e.amount = (int)luaNumberAt(lua, L, 5);
                break;
            default:
                e.id = (int)luaNumberAt(lua, L, 1);
                e.weight = (int)luaNumberAt(lua, L, 3);
                if (row == ROW_WEEK)
                    e.week = (int)luaNumberAt(lua, L, 4);
                if (row == ROW_CLOTH)
                    e.id2 = (int)luaNumberAt(lua, L, 4);
                if (row == ROW_MONTH)
                {
                    lua->rawGetI(L, -1, 4);
                    if (lua->type(L, -1) == LUA_TTABLE)
                    {
                        e.from[0] = (int)luaNumberAt(lua, L, 1);
                        e.from[1] = (int)luaNumberAt(lua, L, 2);
                        e.to[0] = (int)luaNumberAt(lua, L, 3);
                        e.to[1] = (int)luaNumberAt(lua, L, 4);
                    }
                    lua->setTop(L, -2);
                }
                break;
            }
            PUSH(*out, e);
        }
        lua->setTop(L, -2);
    }
    lua->setTop(L, -2);
}

static double luaGlobalNumber(const Lua *lua, void *L, const char *global, double fallback)
{
    lua->getField(L, LUA_GLOBALSINDEX, global);
    double v = lua->type(L, -1) == 3 ? lua->toNumber(L, -1) : fallback; // LUA_TNUMBER
    lua->setTop(L, -2);
    return v;
}

static void loadLuckyBag(const uint32_t *api, const char *gameDir)
{
    Lua lua;
    *(uintptr_t *)&lua.newState = api[WEDO_LUA_NEWSTATE];
    *(uintptr_t *)&lua.openLibs = api[WEDO_LUA_OPENLIBS];
    *(uintptr_t *)&lua.loadBuffer = api[WEDO_LUA_LOADBUFFER];
    *(uintptr_t *)&lua.pcall = api[WEDO_LUA_PCALL];
    *(uintptr_t *)&lua.getField = api[WEDO_LUA_GETFIELD];
    *(uintptr_t *)&lua.rawGetI = api[WEDO_LUA_RAWGETI];
    *(uintptr_t *)&lua.toNumber = api[WEDO_LUA_TONUMBER];
    *(uintptr_t *)&lua.toLString = api[WEDO_LUA_TOLSTRING];
    *(uintptr_t *)&lua.objLen = api[WEDO_LUA_OBJLEN];
    *(uintptr_t *)&lua.setTop = api[WEDO_LUA_SETTOP];
    *(uintptr_t *)&lua.type = api[WEDO_LUA_TYPE];
    *(uintptr_t *)&lua.close = api[WEDO_LUA_CLOSE];
    char path[1100];
    snprintf(path, sizeof(path), "%s/script/luckybag.lua.out", gameDir);
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        igsOnlineLog("We Dancing: no %s: no lucky bags", path);
        return;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *chunk = malloc((size_t)n);
    size_t got = fread(chunk, 1, (size_t)n, f);
    fclose(f);
    void *L = lua.newState();
    lua.openLibs(L);
    if (lua.loadBuffer(L, chunk, got, "luckybag") != 0 || lua.pcall(L, 0, 0, 0) != 0)
    {
        size_t k = 0;
        const char *error = lua.toLString(L, -1, &k);
        igsOnlineLog("We Dancing: the lucky bag script: %s", error ? error : "?");
        lua.close(L);
        free(chunk);
        return;
    }
    free(chunk);
    luaRows(&lua, L, "ItemType", ROW_ITEM_TYPE, &bagTypes);
    luaRows(&lua, L, "SongType", ROW_SONG_TYPE, &songTypes);
    luaRows(&lua, L, "Song_Week_Item", ROW_WEEK, &weekSongs);
    luaRows(&lua, L, "Song_Month_Item", ROW_MONTH, &monthSongs);
    luaRows(&lua, L, "Song_Limit_Item", ROW_SONG, &limitSongs);
    luaRows(&lua, L, "Song_Normal_Item", ROW_SONG, &normalSongs);
    static const char *const clothNames[5] = {"Cloth_Back_Item", "Cloth_Hair_Item", "Cloth_Up_Item",
                                              "Cloth_Down_Item", "Cloth_Shoe_Item"};
    for (int i = 0; i < 5; i++)
        luaRows(&lua, L, clothNames[i], ROW_CLOTH, &cloth[i]);
    luaRows(&lua, L, "Cloth_Back_Type", ROW_ATTRIBUTE, &attributeTypes);
    luaRows(&lua, L, "Crystal_Type", ROW_CRYSTAL, &crystals);
    lua.getField(L, LUA_GLOBALSINDEX, "ClothAbtTable");
    if (lua.type(L, -1) == LUA_TTABLE)
        attributeCount = (int)lua.objLen(L, -1);
    lua.setTop(L, -2);
    usesLow = (int)luaGlobalNumber(&lua, L, "ClothAbtUseTimeDown", 1);
    usesHigh = (int)luaGlobalNumber(&lua, L, "ClothAbtUseTimeUP", 10);
    if (usesHigh < usesLow)
        usesHigh = usesLow;
    lua.close(L);
    igsOnlineLog("We Dancing: lucky bags: %zu kinds, %zu + %zu songs, %zu crystal draws", bagTypes.count,
                 limitSongs.count, normalSongs.count, crystals.count);
}

// --- the game's SQLite: the market's catalogue -----------------------------

static void loadMarket(const uint32_t *api, const char *gameDir)
{
    int (*open)(const char *, void **);
    int (*prepare)(void *, const char *, int, void **, const char **);
    int (*step)(void *);
    const char *(*text)(void *, int);
    int (*integer)(void *, int);
    int (*finalize)(void *);
    int (*closeDb)(void *);
    *(uintptr_t *)&open = api[WEDO_SQL_OPEN];
    *(uintptr_t *)&prepare = api[WEDO_SQL_PREPARE];
    *(uintptr_t *)&step = api[WEDO_SQL_STEP];
    *(uintptr_t *)&text = api[WEDO_SQL_TEXT];
    *(uintptr_t *)&integer = api[WEDO_SQL_INT];
    *(uintptr_t *)&finalize = api[WEDO_SQL_FINALIZE];
    *(uintptr_t *)&closeDb = api[WEDO_SQL_CLOSE];
    char path[1100];
    snprintf(path, sizeof(path), "%s/script/market.db3", gameDir);
    void *db = NULL, *st = NULL;
    if (open(path, &db) != 0 ||
        prepare(db, "SELECT pkey, kclassmode, kbuymode, getcryval, getcredval, getweval, getvipcryval, descript "
                    "FROM Items",
                -1, &st, NULL) != 0)
    {
        igsOnlineLog("We Dancing: no market catalogue (%s)", path);
        if (db)
            closeDb(db);
        return;
    }
    while (step(st) == 100) // SQLITE_ROW
    {
        Item it = {0};
        const char *code = text(st, 0), *name = text(st, 7);
        snprintf(it.code, sizeof(it.code), "%s", code ? code : "");
        it.cls = integer(st, 1);
        it.currency = integer(st, 2);
        it.crystal = integer(st, 3);
        it.credit = integer(st, 4);
        it.weticket = integer(st, 5);
        it.vip = integer(st, 6);
        snprintf(it.name, sizeof(it.name), "%s", name ? name : "");
        PUSH(items, it);
    }
    finalize(st);
    closeDb(db);
    igsOnlineLog("We Dancing: market: %zu items", items.count);
}

static IgsServer server = {"We Dancing", 10000, MAX_FRAME, wedoOpen, wedoFrame, wedoClose};

void igsOnlineWedoStart(const IgsGame *game, const char *gameDir)
{
    if (game->onlineApi)
    {
        loadMarket(game->onlineApi, gameDir);
        loadLuckyBag(game->onlineApi, gameDir);
    }
    missionsMake();
    loadStores();
    loadPlayers();
    loadGroups();
    LOAD_RECORDS("wedo/scores", scores, Score);
    LOAD_RECORDS("wedo/plays", plays, Play);
    LOAD_RECORDS("wedo/coop", coops, Coop);
    igsOnlineLog("We Dancing: %zu stores, %zu members, %zu groups", stores.count, players.count, groups.count);
    igsOnlineServe(&server);
}
