// Mobile Suit Gundam: Bonds of the Battlefield's online services, answered by
// the loader (through the Namco ES1 network layer, namcoEs1Net.c: names,
// curl, TLS):
// - ALL.Net and Mucha: the layer's (namcoEs1NetServer.c), its host a domain
//   (kizuna.loc: its servers are <name>.kizuna.loc);
// - its matching server (haikui-matching, TCP 32639) and accepter
//   (damrey-accepter, 32637): servers of their own here (gundamOnlinePort);
// - its v403 database server (protobuf over HTTPS), for the Banapassport
//   card's pilot (gundamServerHandle).

#ifdef _WIN32
#include "namcoWin.h"
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "namcoEs1GundamProto.h"
#include "namcoEs1GundamServer.h"

__attribute__((unused)) static void dump(const char *what, uint16_t port, const uint8_t *data, ssize_t n) // (a debug trace)
{
    fprintf(stderr, "GUNDAM online %u %s %zd:", port, what, n);
    for (ssize_t i = 0; i < n && i < 512; i++)
        fprintf(stderr, " %02x", data[i]);
    fprintf(stderr, "\n");
}

// ---------------------------------------------------------------------------
// The matching servers' protocol ("pegasus"): text lines over TLS, ended by
// CRLF. The client's requests: "<COMMAND> <arguments>" (HELLO v7 {...}: the
// protocol's version, the client); the answers: "<COMMAND> OK <JSON>" (or
// NG); PING / PONG both ways (keep-alive).

typedef struct
{
    NamcoEs1Stream *stream;
    uint16_t gamePort;
    pthread_mutex_t writeLock; // its lines also sent by other connections' threads (MSG_NOTIFY)
    unsigned session;          // its HELLO's session id
} Pegasus;

static void pegasusSend(Pegasus *p, const char *format, ...);

// A JSON value's text in json at "key": (an object, an array, a string or a
// number, balanced), into out; 0 if none.
static int jsonMember(const char *json, const char *key, char *out, size_t size)
{
    char pattern[64];
    snprintf(pattern, sizeof(pattern), "\"%s\":", key);
    const char *v = json ? strstr(json, pattern) : NULL;
    if (!v)
        return 0;
    v += strlen(pattern);
    while (*v == ' ')
        v++;
    const char *e = v;
    int depth = 0, quoted = 0;
    for (; *e; e++)
    {
        if (quoted)
        {
            if (*e == '\\' && e[1])
                e++;
            else if (*e == '"')
            {
                quoted = 0;
                if (!depth)
                {
                    e++;
                    break;
                }
            }
            continue;
        }
        if (*e == '"')
            quoted = 1;
        else if (*e == '{' || *e == '[')
            depth++;
        else if (*e == '}' || *e == ']')
        {
            if (!depth)
                break;
            if (!--depth)
            {
                e++;
                break;
            }
        }
        else if (*e == ',' && !depth)
            break;
    }
    snprintf(out, size, "%.*s", (int)(e - v), v);
    return 1;
}

// The matching groups (rooms): by name, their members' sessions per team.
#define MAX_GROUPS 16
#define GROUP_TEAMS 2
#define GROUP_MEMBERS 8
typedef struct
{
    char name[256];
    unsigned id, owner; // owner: its creator's session (closes the entry)
    char max[64], attr[1024];
    unsigned member[GROUP_TEAMS][GROUP_MEMBERS];
    int members[GROUP_TEAMS];
} Group;
static Group groups[MAX_GROUPS];
static pthread_mutex_t groupLock = PTHREAD_MUTEX_INITIALIZER;

// The group's JSON: {"max":[..],"attr":{..},"member":[[session..],[..]]}
// (read by the game's NetMatch group decoder).
static void groupJson(const Group *g, char *out, size_t size)
{
    size_t o = (size_t)snprintf(out, size, "{\"id\":%u,\"owner\":%u,\"max\":%s,\"attr\":%s,\"member\":[", g->id,
                               g->owner, g->max, g->attr);
    for (int t = 0; t < GROUP_TEAMS && o < size; t++)
    {
        o += (size_t)snprintf(out + o, size - o, "%s[", t ? "," : "");
        for (int m = 0; m < g->members[t] && o < size; m++)
            o += (size_t)snprintf(out + o, size - o, "%s%u", m ? "," : "", g->member[t][m]);
        if (o < size)
            o += (size_t)snprintf(out + o, size - o, "]");
    }
    if (o < size)
        snprintf(out + o, size - o, "]}");
}

// GROUP_CREATE <name> <team> <mode> <json>: the group of that name created
// (or joined), the session added to the team.
static void groupCreate(Pegasus *p, const char *name, const char *rest)
{
    unsigned team = 0;
    char mode[32] = "";
    int n = 0;
    sscanf(rest, "%u %31s %n", &team, mode, &n);
    const char *json = rest + n;
    if (team >= GROUP_TEAMS)
        team = 0;
    static unsigned nextId;
    char out[4096];
    pthread_mutex_lock(&groupLock);
    Group *g = NULL, *free = NULL;
    for (int i = 0; i < MAX_GROUPS; i++)
        if (groups[i].id && !strcmp(groups[i].name, name))
            g = &groups[i];
        else if (!groups[i].id && !free)
            free = &groups[i];
    if (!g && free)
    {
        g = free;
        memset(g, 0, sizeof(*g));
        g->id = ++nextId;
        g->owner = p->session;
        snprintf(g->name, sizeof(g->name), "%s", name);
        if (!jsonMember(json, "max", g->max, sizeof(g->max)))
            strcpy(g->max, "[4,4]");
        if (!jsonMember(json, "attr", g->attr, sizeof(g->attr)))
            strcpy(g->attr, "{}");
    }
    if (g)
    {
        int present = 0;
        for (int t = 0; t < GROUP_TEAMS; t++)
            for (int m = 0; m < g->members[t]; m++)
                present |= g->member[t][m] == p->session;
        if (!present && g->members[team] < GROUP_MEMBERS)
            g->member[team][g->members[team]++] = p->session;
        groupJson(g, out, sizeof(out));
    }
    pthread_mutex_unlock(&groupLock);
    if (g)
        pegasusSend(p, "GROUP_CREATE OK %s %u %s", name, g->id, out);
    else
        pegasusSend(p, "GROUP_CREATE NG %s 0 {}", name);
}

// The connections by session (the groups' notifications).
#define MAX_SESSIONS 32
static Pegasus *sessions[MAX_SESSIONS];

// "<notify> <name> <id> <group json>" to every member of the group.
static void groupNotify(Group *g, const char *notify)
{
    char out[4096];
    groupJson(g, out, sizeof(out));
    for (int t = 0; t < GROUP_TEAMS; t++)
        for (int m = 0; m < g->members[t]; m++)
            for (int i = 0; i < MAX_SESSIONS; i++)
                if (sessions[i] && sessions[i]->session == g->member[t][m])
                    pegasusSend(sessions[i], "%s %s %u %s", notify, g->name, g->id, out);
}

// GROUP_CLOSE <name> <id> (the owner, its entry time over): closed,
// GROUP_CLOSE_NOTIFY to its members.
static void groupClose(Pegasus *p, const char *name, const char *rest)
{
    unsigned id = (unsigned)strtoul(rest, NULL, 10);
    pegasusSend(p, "GROUP_CLOSE OK %s %u", name, id);
    pthread_mutex_lock(&groupLock);
    for (int i = 0; i < MAX_GROUPS; i++)
        if (groups[i].id == id && !strcmp(groups[i].name, name))
        {
            groupNotify(&groups[i], "GROUP_CLOSE_NOTIFY");
            groups[i].id = 0;
        }
    pthread_mutex_unlock(&groupLock);
}

// The session out of every group (its connection closed).
static void groupLeaveAll(unsigned session)
{
    pthread_mutex_lock(&groupLock);
    for (int i = 0; i < MAX_GROUPS; i++)
    {
        Group *g = &groups[i];
        int left = 0;
        for (int t = 0; t < GROUP_TEAMS; t++)
            for (int m = 0; m < g->members[t]; m++)
                if (g->member[t][m] == session)
                {
                    memmove(&g->member[t][m], &g->member[t][m + 1], (size_t)(g->members[t] - m - 1) * sizeof(unsigned));
                    g->members[t]--;
                    m--;
                }
        for (int t = 0; t < GROUP_TEAMS; t++)
            left += g->members[t];
        if (g->id && !left)
            g->id = 0;
    }
    pthread_mutex_unlock(&groupLock);
}

// The channels' subscriptions (publish/subscribe: the shop's burst
// matching), over all the connections.
#define MAX_SUBSCRIPTIONS 64
static struct
{
    Pegasus *p;
    char channel[256];
} subscriptions[MAX_SUBSCRIPTIONS];
static pthread_mutex_t subscriptionLock = PTHREAD_MUTEX_INITIALIZER;

static void pegasusSend(Pegasus *p, const char *format, ...)
{
    char line[4096];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(line, sizeof(line) - 2, format, args);
    va_end(args);
    if (n < 0)
        return;
    if (n > (int)sizeof(line) - 3)
        n = (int)sizeof(line) - 3;
    if (namcoEs1NetTrace)
        fprintf(stderr, "GUNDAM pegasus %u -> %.*s\n", p->gamePort, n, line);
    memcpy(line + n, "\r\n", 2);
    pthread_mutex_lock(&p->writeLock);
    namcoEs1StreamWrite(p->stream, line, n + 2);
    pthread_mutex_unlock(&p->writeLock);
}

static void pegasusTime(char *buffer, size_t size)
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    strftime(buffer, size, "%Y-%m-%dT%H:%M:%S%z", &local);
}

// One request line (CRLF removed).
static void pegasusRequest(Pegasus *p, char *line)
{
    char command[64] = "", id[256] = "";
    const char *json = "";
    int n = 0;

    if (namcoEs1NetTrace)
        fprintf(stderr, "GUNDAM pegasus %u <- %s\n", p->gamePort, line);
    sscanf(line, "%63s %n", command, &n);
    if (!strcmp(command, "PING"))
    {
        pegasusSend(p, "PONG");
        return;
    }
    if (!strcmp(command, "PONG"))
        return;
    if (sscanf(line + n, "%255s %n", id, &n) >= 1)
        json = line + strlen(command) + 1 + n;
    if (!strcmp(command, "HELLO"))
    {
        static unsigned session;
        char now[64];
        p->session = ++session;
        pthread_mutex_lock(&groupLock);
        for (int i = 0; i < MAX_SESSIONS; i++)
            if (!sessions[i])
            {
                sessions[i] = p;
                break;
            }
        pthread_mutex_unlock(&groupLock);
        pegasusTime(now, sizeof(now));
        pegasusSend(p, "HELLO OK {\"time\":\"%s\",\"majorVer\":1,\"minorVer\":0,\"localVer\":0,\"sessionId\":%u}", now,
                    p->session);
        return;
    }
    // The publish/subscribe channels (burst matching): "<COMMAND> OK
    // <channel>", the channel echoed (the client checks it); a message
    // published on a channel is sent to all its subscribers (the publisher
    // too): "MSG_NOTIFY <channel> <message>".
    if (!strcmp(command, "SUBSCRIBE"))
    {
        pthread_mutex_lock(&subscriptionLock);
        for (int i = 0; i < MAX_SUBSCRIPTIONS; i++)
            if (!subscriptions[i].p)
            {
                subscriptions[i].p = p;
                snprintf(subscriptions[i].channel, sizeof(subscriptions[i].channel), "%s", id);
                break;
            }
        pthread_mutex_unlock(&subscriptionLock);
        pegasusSend(p, "SUBSCRIBE OK %s", id);
        return;
    }
    if (!strcmp(command, "UNSUBSCRIBE"))
    {
        pthread_mutex_lock(&subscriptionLock);
        for (int i = 0; i < MAX_SUBSCRIPTIONS; i++)
            if (subscriptions[i].p == p && !strcmp(subscriptions[i].channel, id))
                subscriptions[i].p = NULL;
        pthread_mutex_unlock(&subscriptionLock);
        pegasusSend(p, "UNSUBSCRIBE OK %s", id);
        return;
    }
    if (!strcmp(command, "PUBLISH"))
    {
        pegasusSend(p, "PUBLISH OK %s", id);
        pthread_mutex_lock(&subscriptionLock);
        for (int i = 0; i < MAX_SUBSCRIPTIONS; i++)
            if (subscriptions[i].p && !strcmp(subscriptions[i].channel, id))
                pegasusSend(subscriptions[i].p, "MSG_NOTIFY %s %s", id, json);
        pthread_mutex_unlock(&subscriptionLock);
        return;
    }
    if (!strcmp(command, "GROUP_CREATE") && !getenv("GKE_PEGASUS"))
    {
        groupCreate(p, id, json);
        return;
    }
    // KEY_MATCH_ENTRY <key> <a> <b> {"max":[..],"group":{"member":..,"data":..}}:
    // "KEY_MATCH_ENTRY OK <key> <wait>", then the match made at once with
    // the entering group alone (the others are the game's CPUs):
    // "KEY_MATCH_RESULT <key> <battle id> <relay host> <relay port>
    // {"grouporder":[group ids],"groups":{"<id>":{"member":..,"data":..}}}".
    if (!strcmp(command, "KEY_MATCH_ENTRY") || !strcmp(command, "LV_MATCH_ENTRY"))
    {
        static unsigned matchId;
        const char *result = command[0] == 'K' ? "KEY_MATCH_RESULT" : "LV_MATCH_RESULT";
        const char *data = strchr(json, '{');
        char group[4096] = "{}", max[64] = "[1,0]", out[8192];
        jsonMember(data, "group", group, sizeof(group));
        jsonMember(data, "max", max, sizeof(max));
        pegasusSend(p, "%s OK %s %s", command, id, getenv("GKE_MATCH_WAIT") ? getenv("GKE_MATCH_WAIT") : "10");
        if (getenv("GKE_MATCH_JSON") && !strcmp(getenv("GKE_MATCH_JSON"), "group"))
            snprintf(out, sizeof(out), "%s", group);
        else if (getenv("GKE_MATCH_JSON") && !strcmp(getenv("GKE_MATCH_JSON"), "entry"))
            snprintf(out, sizeof(out), "%s", data ? data : "{}");
        else
            snprintf(out, sizeof(out), "{\"grouporder\":[1],\"groups\":{\"1\":%s}}", group);
        ++matchId;
        // The relay (battle) server: its host and port; the shop's local
        // relay by default, run by this POD.
        const char *relayHost = getenv("GKE_RELAY_HOST") ? getenv("GKE_RELAY_HOST") : "192.168.92.11";
        unsigned relayPort = getenv("GKE_RELAY_PORT") ? (unsigned)atoi(getenv("GKE_RELAY_PORT")) : 32641;
        pegasusSend(p, "%s %s %u %s %u %s", result, id, matchId, relayHost, relayPort, out);
        return;
    }
    if (!strcmp(command, "GROUP_CLOSE"))
    {
        groupClose(p, id, json);
        return;
    }
    // The other commands: "<COMMAND> <status> <name> <data...>", the name
    // echoed (checked by the client); a reply template per command, $N the
    // name, $J the request's data (after the name). GKE_PEGASUS overrides
    // them (experiments): "COMMAND=template;COMMAND=template".
    static const struct
    {
        const char *command, *reply;
    } replies[] = {
        {"GROUP_SEARCH", "GROUP_SEARCH OK $N []"},
        {"STS_OPEN", "STS_OPEN OK $N {}"},
    };
    const char *reply = NULL;
    char custom[1024];
    const char *env = getenv("GKE_PEGASUS");
    size_t length = strlen(command);
    for (const char *e = env; e && *e; e = strchr(e, ';') ? strchr(e, ';') + 1 : "")
        if (!strncmp(e, command, length) && e[length] == '=')
        {
            const char *end = strchr(e, ';');
            snprintf(custom, sizeof(custom), "%.*s", end ? (int)(end - e) - (int)length - 1 : (int)strlen(e + length + 1),
                     e + length + 1);
            reply = custom;
            break;
        }
    for (size_t i = 0; !reply && i < sizeof(replies) / sizeof(*replies); i++)
        if (!strcmp(replies[i].command, command))
            reply = replies[i].reply;
    if (!reply)
        reply = "$C OK $N {}";
    char out[8192];
    size_t o = 0;
    for (const char *r = reply; *r && o < sizeof(out) - 1; r++)
    {
        const char *insert = NULL;
        if (r[0] == '$' && r[1] == 'N')
            insert = id;
        else if (r[0] == '$' && r[1] == 'J')
            insert = json;
        else if (r[0] == '$' && r[1] == 'C')
            insert = command;
        if (insert)
        {
            o += (size_t)snprintf(out + o, sizeof(out) - o, "%s", insert);
            if (o >= sizeof(out))
                o = sizeof(out) - 1;
            r++;
        }
        else
            out[o++] = *r;
    }
    out[o] = 0;
    pegasusSend(p, "%s", out);
}

// One connection to a matching server (gamePort its port): its stream.
static void onlineServe(NamcoEs1Stream *stream, void *arg)
{
    Pegasus p = {stream, (uint16_t)(uintptr_t)arg, PTHREAD_MUTEX_INITIALIZER, 0};
    char buffer[16384];
    int have = 0;
    if (namcoEs1NetTrace)
        fprintf(stderr, "GUNDAM online %u connected\n", p.gamePort);
    for (;;)
    {
        int n = namcoEs1StreamRead(stream, buffer + have, (int)sizeof(buffer) - 1 - have);
        if (n <= 0)
            break;
        have += n;
        buffer[have] = 0;
        char *start = buffer, *end;
        while ((end = strstr(start, "\r\n")))
        {
            *end = 0;
            pegasusRequest(&p, start);
            start = end + 2;
        }
        have -= (int)(start - buffer);
        memmove(buffer, start, (size_t)have);
        if (have >= (int)sizeof(buffer) - 1)
            have = 0; // a line too long: dropped
    }
    pthread_mutex_lock(&subscriptionLock);
    for (int i = 0; i < MAX_SUBSCRIPTIONS; i++)
        if (subscriptions[i].p == &p)
            subscriptions[i].p = NULL;
    pthread_mutex_unlock(&subscriptionLock);
    if (p.session)
        groupLeaveAll(p.session);
    pthread_mutex_lock(&groupLock);
    for (int i = 0; i < MAX_SESSIONS; i++)
        if (sessions[i] == &p)
            sessions[i] = NULL;
    pthread_mutex_unlock(&groupLock);
    if (namcoEs1NetTrace)
        fprintf(stderr, "GUNDAM online %u closed\n", p.gamePort);
}

uint16_t gundamOnlinePort(uint16_t gamePort)
{
    static struct
    {
        uint16_t gamePort, port;
    } ports[16];
    static int count;
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    uint16_t port = 0;

    pthread_mutex_lock(&lock);
    for (int i = 0; i < count; i++)
        if (ports[i].gamePort == gamePort)
            port = ports[i].port;
    if (!port && count < 16 && (port = namcoEs1TlsService(onlineServe, (void *)(uintptr_t)gamePort)))
    {
        ports[count].gamePort = gamePort;
        ports[count++].port = port;
        if (namcoEs1NetTrace)
            fprintf(stderr, "GUNDAM online: %u on 127.0.0.1:%u (TLS)\n", gamePort, port);
    }
    pthread_mutex_unlock(&lock);
    return port;
}

// ---------------------------------------------------------------------------
// The protobuf tables' look-ups (namcoEs1GundamProto.h).

int gkeMessage(const char *name)
{
    char full[160];
    if (strncmp(name, "v403db.", 7))
    {
        snprintf(full, sizeof(full), "v403db.%s", name);
        name = full;
    }
    for (int i = 0; i < gkeMessageCount; i++)
        if (!strcmp(gkeMessages[i].name, name))
            return i;
    return -1;
}

const GkeField *gkeField(int message, uint32_t number)
{
    if (message < 0 || message >= gkeMessageCount)
        return NULL;
    for (int i = 0; i < gkeMessages[message].count; i++)
        if (gkeMessages[message].fields[i].number == number)
            return &gkeMessages[message].fields[i];
    return NULL;
}

static void gkeDefault(const GkeField *f, PbMsg *msg)
{
    switch (f->kind)
    {
    case GKE_VARINT:
        pbSetUint(msg, f->number, f->value);
        break;
    case GKE_SINT:
        pbSetSint(msg, f->number, (int32_t)f->value);
        break;
    case GKE_FIXED32:
    {
        uint32_t v = (uint32_t)f->value;
        PbField field = {f->number, PB_FIXED32, v, NULL, 0};
        pbRemove(msg, f->number);
        pbAddField(msg, &field);
        break;
    }
    case GKE_FIXED64:
    {
        PbField field = {f->number, PB_FIXED64, f->value, NULL, 0};
        pbRemove(msg, f->number);
        pbAddField(msg, &field);
        break;
    }
    case GKE_STRING:
        pbSetString(msg, f->number, "");
        break;
    case GKE_MESSAGE:
    {
        PbMsg sub = {0};
        gkeComplete(f->message, &sub);
        pbSetMsg(msg, f->number, &sub);
        pbFree(&sub);
        break;
    }
    }
}

void gkeComplete(int message, PbMsg *msg)
{
    if (message < 0 || message >= gkeMessageCount)
        return;
    const GkeMessage *m = &gkeMessages[message];
    for (int i = 0; i < m->count; i++)
    {
        const GkeField *f = &m->fields[i];
        if (f->kind == GKE_MESSAGE)
            // each occurrence completed in place
            for (size_t k = 0; k < msg->count; k++)
            {
                PbField *field = &msg->fields[k];
                PbMsg sub = {0};
                size_t length;
                if (field->field != f->number || field->wire != PB_BYTES ||
                    !pbParse(&sub, field->data, field->length))
                {
                    pbFree(&sub);
                    continue;
                }
                gkeComplete(f->message, &sub);
                uint8_t *data = pbSerialize(&sub, &length);
                pbFree(&sub);
                free(field->data);
                field->data = data;
                field->length = length;
            }
        if (f->label == 2 && !pbHas(msg, f->number))
            gkeDefault(f, msg);
    }
}

// ---------------------------------------------------------------------------
// The database server (v403: protobuf over HTTPS, POST /v403/<area>/<what>,
// the request a V403REQ_<Name>, the answer a V403RES_<Name>; their header's
// protocol version echoed). The cards' pilots: the game's own PilotInfo
// records, kept as it sends them (pilot/create, pilot/update), one file a
// card (its BAID, from its access code) in server/.

#define SERVER_DIRECTORY "server"
#define MAX_PILOTS 8

static const struct
{
    const char *path, *name;
} endpoints[] = {
    {"/v403/battle/update", "BattleUpdate"},
    {"/v403/clientlog/update", "ClientlogUpdate"},
    {"/v403/client/update", "ClientUpdate"},
    {"/v403/client/update-errlog", "ClientUpdateErrlog"},
    {"/v403/client/update-netstat", "ClientUpdateNetstat"},
    {"/v403/event/config", "EventConfig"},
    {"/v403/event/status", "EventStatus"},
    {"/v403/feed/update", "FeedUpdate"},
    {"/v403/game/config", "GameConfig"},
    {"/v403/notice/config", "NoticeConfig"},
    {"/v403/pilot/create", "PilotCreate"},
    {"/v403/pilot/info", "PilotInfo"},
    {"/v403/pilot/migration", "PilotMigration"},
    {"/v403/pilot/migration-status", "PilotMigrationStatus"},
    {"/v403/pilot/replay-upload-history", "PilotReplayUploadHistory"},
    {"/v403/pilot/unlock", "PilotUnlock"},
    {"/v403/pilot/update", "PilotUpdate"},
    {"/v403/pilot/update-campaign", "PilotUpdateCampaign"},
    {"/v403/pilot/update-matchingid", "PilotUpdateMatchingId"},
    {"/v403/pilot/update-replay-upload-history", "PilotUpdateReplayUploadHistory"},
    {"/v403/pilot/update-sortieid", "PilotUpdateSortieId"},
    {"/v403/pilot/update-team", "PilotUpdateTeam"},
    {"/v403/replay/update-status", "ReplayUpdateStatus"},
    {"/v403/shop/info", "ShopInfo"},
    {"/v403/shop/update", "ShopUpdate"},
    {"/v403/team/create", "TeamCreate"},
    {"/v403/team/info", "TeamInfo"},
    {"/v403/team/list", "TeamList"},
    {"/v403/warevent/status", "WarEventStatus"},
};

static pthread_mutex_t storeLock = PTHREAD_MUTEX_INITIALIZER;

// A card's BAID (Bandai Namco's id of the card's owner) from its access
// code: positive, stable.
static int32_t cardBaid(const char *accessCode)
{
    uint32_t h = 2166136261u;
    for (const char *c = accessCode; *c; c++)
        h = (h ^ (uint8_t)*c) * 16777619u;
    return (int32_t)(h & 0x3fffffff) + 1;
}

typedef struct
{
    PbMsg pilots[MAX_PILOTS]; // PilotInfo
    int count;
} Pilots;

static void pilotsPath(int32_t baid, char *path, size_t size)
{
    snprintf(path, size, SERVER_DIRECTORY "/gundam_%d.pilots", baid);
}

// The file: the records, each a 4-byte length (little-endian) and the
// record.
static void pilotsLoad(int32_t baid, Pilots *p)
{
    char path[256];
    uint8_t head[4];
    memset(p, 0, sizeof(*p));
    pilotsPath(baid, path, sizeof(path));
    FILE *f = fopen(path, "rb");
    while (f && p->count < MAX_PILOTS && fread(head, 1, 4, f) == 4)
    {
        uint32_t n = head[0] | head[1] << 8 | head[2] << 16 | (uint32_t)head[3] << 24;
        uint8_t *data = n < (1u << 24) ? malloc(n ? n : 1) : NULL;
        if (!data || fread(data, 1, n, f) != n || !pbParse(&p->pilots[p->count], data, n))
        {
            free(data);
            break;
        }
        free(data);
        p->count++;
    }
    if (f)
        fclose(f);
}

static void pilotsSave(int32_t baid, const Pilots *p)
{
    char path[256], temporary[272];
    mkdir(SERVER_DIRECTORY, 0755);
    pilotsPath(baid, path, sizeof(path));
    snprintf(temporary, sizeof(temporary), "%s.new", path);
    FILE *f = fopen(temporary, "wb");
    if (!f)
        return;
    for (int i = 0; i < p->count; i++)
    {
        size_t n;
        uint8_t *data = pbSerialize(&p->pilots[i], &n);
        uint8_t head[4] = {n & 0xff, n >> 8 & 0xff, n >> 16 & 0xff, n >> 24 & 0xff};
        fwrite(head, 1, 4, f);
        fwrite(data, 1, n, f);
        free(data);
    }
    if (fclose(f) == 0)
        rename(temporary, path);
}

static void pilotsFree(Pilots *p)
{
    for (int i = 0; i < p->count; i++)
        pbFree(&p->pilots[i]);
    p->count = 0;
}

// The pilots sent (field of msg) stored, each by its id (a new one, id 0,
// given the next free id from 1): their ids added to ids (field idField),
// when ids is set.
// A stored pilot's sortie results committed, as the real server does after
// battle/update: the "unadd" counters (pilot_point_unadd 16,
// battle/win/lose/kill_count_unadd 18-21) added to the totals
// (pilot_point_total 17, total_play_count 22, total_kill_count 23) and
// cleared, with sequence_flag's pending bit (24, 0x10000). Left pending,
// the game refuses the card at its next entry (caution, back to attract,
// pilot/unlock, again).
static void pilotCommit(PbMsg *pilot)
{
    PbMsg basic = {0};
    if (!pbSub(pilot, 4, &basic))
        return;
    uint64_t points = pbUint(&basic, 16, 0), battles = pbUint(&basic, 18, 0), kills = pbUint(&basic, 21, 0);
    pbSetUint(&basic, 17, pbUint(&basic, 17, 0) + points);
    pbSetUint(&basic, 22, pbUint(&basic, 22, 0) + battles);
    pbSetUint(&basic, 23, pbUint(&basic, 23, 0) + kills);
    for (uint32_t f = 16; f <= 21; f++)
        if (f != 17)
            pbSetUint(&basic, f, 0);
    pbSetUint(&basic, 24, pbUint(&basic, 24, 0) & ~(uint64_t)0x10000);
    pbSetMsg(pilot, 4, &basic);
    pbFree(&basic);
}

static void pilotsStore(int32_t baid, const PbMsg *msg, uint32_t field, PbMsg *ids, uint32_t idField)
{
    Pilots p;
    pthread_mutex_lock(&storeLock);
    pilotsLoad(baid, &p);
    for (size_t k = 0; k < msg->count; k++)
    {
        const PbField *f = &msg->fields[k];
        PbMsg pilot = {0};
        if (f->field != field || f->wire != PB_BYTES || !pbParse(&pilot, f->data, f->length))
        {
            pbFree(&pilot);
            continue;
        }
        uint32_t id = (uint32_t)pbUint(&pilot, 1, 0);
        int slot = -1;
        for (int i = 0; id && i < p.count; i++)
            if (pbUint(&p.pilots[i], 1, 0) == id)
                slot = i;
        if (!id)
        {
            for (int i = 0; i < p.count; i++)
                if (pbUint(&p.pilots[i], 1, 0) > id)
                    id = (uint32_t)pbUint(&p.pilots[i], 1, 0);
            id++;
            pbSetUint(&pilot, 1, id);
        }
        if (slot < 0 && p.count < MAX_PILOTS)
            slot = p.count++;
        else if (slot >= 0)
        {
            // an update: its fields over the stored ones
            pbMerge(&p.pilots[slot], &pilot);
            pbFree(&pilot);
            pilot = p.pilots[slot];
            memset(&p.pilots[slot], 0, sizeof(PbMsg));
        }
        pilotCommit(&pilot);
        if (slot >= 0)
            p.pilots[slot] = pilot;
        else
            pbFree(&pilot);
        if (ids)
            pbAddUint(ids, idField, id);
        if (namcoEs1NetTrace)
            fprintf(stderr, "GUNDAM server: card %d pilot %u stored\n", baid, id);
    }
    pilotsSave(baid, &p);
    pthread_mutex_unlock(&storeLock);
    pilotsFree(&p);
}

// The card's access code in a request's BAIDLookupRequest (field), "" if
// none.
static const char *requestCard(const PbMsg *request, uint32_t field, char *code, size_t size)
{
    PbMsg device = {0};
    code[0] = 0;
    if (pbSub(request, field, &device))
        pbString(&device, 2, code, size);
    pbFree(&device);
    return code;
}

// The card known by the last pilot/info: the BAID of requests that do not
// name theirs.
static int32_t lastBaid;

// A new card's pilots, as the shop's terminal would have registered them
// (the POD does not: "register your pilot at the terminal"): one for each
// side (sf 0 and 1), level 1, named PILOT, the other fields the protocol's
// defaults.
// The game's mobile suits (ids 0..239): a pilot's ms_info has one MSData
// per id, by id; the briefing's weapon lists come from its ms_level (0: no
// weapon, the MS selection then crashes at its end).
#define GKE_MS_COUNT 240

// A pilot's ms_info given its MSData (level 1) when it has none.
static int pilotMsDefaults(PbMsg *pilot)
{
    PbMsg ms = {0};
    pbSub(pilot, 5, &ms);
    if (pbHas(&ms, 5))
    {
        pbFree(&ms);
        return 0;
    }
    int dataMessage = gkeMessage("PilotMsInfo.MSData");
    for (int i = 0; i < GKE_MS_COUNT; i++)
    {
        PbMsg data = {0};
        pbSetUint(&data, 2, 1); // ms_level
        pbSetUint(&data, 3, 1); // grow_ms_level
        gkeComplete(dataMessage, &data);
        pbAddMsg(&ms, 5, &data);
        pbFree(&data);
    }
    gkeComplete(gkeMessage("PilotMsInfo"), &ms);
    pbSetMsg(pilot, 5, &ms);
    pbFree(&ms);
    return 1;
}

static void pilotsDefault(Pilots *p, uint32_t clientVersion)
{
    int message = gkeMessage("PilotInfo");
    for (uint32_t side = 0; side < 2 && p->count < MAX_PILOTS; side++)
    {
        PbMsg *pilot = &p->pilots[p->count++], basic = {0}, level = {0};
        memset(pilot, 0, sizeof(*pilot));
        pbSetUint(pilot, 1, side + 1); // id
        pbSetUint(pilot, 2, clientVersion);
        pbSetUint(pilot, 3, 0); // history_flag
        pbSetUint(&basic, 1, side); // sf
        pbSetString(&basic, 5, "PILOT");
        pbSetUint(&basic, 10, 5); // sound volume
        gkeComplete(gkeMessage("PilotBasicInfo"), &basic);
        pbSetMsg(pilot, 4, &basic);
        pbSetUint(&level, 1, 1);  // level
        pbSetUint(&level, 2, 1);  // next level
        pbSetUint(&level, 3, 1);  // matching class
        pbSetUint(&level, 4, 1);  // pilot level
        gkeComplete(gkeMessage("PilotLevelInfo"), &level);
        pbSetMsg(pilot, 6, &level);
        gkeComplete(message, pilot);
        pbFree(&basic);
        pbFree(&level);
    }
}

static void pilotInfo(const PbMsg *request, PbMsg *answer)
{
    char code[64];
    Pilots p;
    PbMsg info = {0}, header = {0};
    int32_t baid = cardBaid(requestCard(request, 2, code, sizeof(code)));

    lastBaid = baid;
    pbSetSint(answer, 2, baid); // int32 (not zigzag): set as varint below
    pbRemove(answer, 2);
    pbSetUint(answer, 2, (uint32_t)baid);
    pbSetUint(answer, 3, (uint32_t)baid); // personal_id
    pbSetString(answer, 5, code);
    pbSetString(answer, 6, "");
    pbSetUint(answer, 7, 0);
    pthread_mutex_lock(&storeLock);
    pilotsLoad(baid, &p);
    int changed = 0;
    if (!p.count)
    {
        pbSub(request, 1, &header);
        pilotsDefault(&p, (uint32_t)pbUint(&header, 2, 0)); // the client's version
        changed = 1;
    }
    for (int i = 0; i < p.count; i++)
    {
        changed |= pilotMsDefaults(&p.pilots[i]);
        PbMsg basic = {0};
        if (pbSub(&p.pilots[i], 4, &basic) && (pbUint(&basic, 24, 0) & 0x10000))
        {
            pilotCommit(&p.pilots[i]);
            changed = 1;
        }
        pbFree(&basic);
    }
    if (changed)
        pilotsSave(baid, &p);
    pthread_mutex_unlock(&storeLock);
    pbFree(&header);
    for (int i = 0; i < p.count; i++)
        pbAddMsg(&info, 9, &p.pilots[i]);
    pbSetMsg(answer, 4, &info);
    pbFree(&info);
    if (namcoEs1NetTrace)
        fprintf(stderr, "GUNDAM server: card %s (BAID %d): %d pilot(s)\n", code, baid, p.count);
    pilotsFree(&p);
}

void gundamServerHandle(const char *host, const char *path, const uint8_t *body, size_t length,
                        NamcoEs1Response *response)
{
    PbMsg request = {0}, answer = {0}, header = {0}, requestHeader = {0};
    const char *name = NULL;
    char messageName[96];

    (void)host;
    for (size_t i = 0; i < sizeof(endpoints) / sizeof(endpoints[0]); i++)
        if (!strcmp(path, endpoints[i].path))
            name = endpoints[i].name;
    if (namcoEs1NetTrace)
        fprintf(stderr, "GUNDAM server: %s (%s), %zu bytes\n", path, name ? name : "?", length);
    response->status = 404;
    response->contentType = "text/plain";
    if (!name || !pbParse(&request, body, length))
    {
        pbFree(&request);
        return;
    }
    pbSub(&request, 1, &requestHeader);
    pbSetUint(&header, 1, 1); // success
    pbSetUint(&header, 2, 0);
    pbSetUint(&header, 3, pbUint(&requestHeader, 7, 0)); // protover
    pbSetMsg(&answer, 1, &header);

    if (!strcmp(name, "PilotInfo"))
    {
        gundamConfigFetched();
        pilotInfo(&request, &answer);
    }
    else if (!strcmp(name, "PilotCreate") || !strcmp(name, "PilotMigration"))
    {
        char code[64];
        int32_t baid = pbHas(&request, 2) ? (int32_t)pbUint(&request, 2, 0) : 0;
        if (!baid && *requestCard(&request, 3, code, sizeof(code)))
            baid = cardBaid(code);
        if (!baid)
            baid = lastBaid;
        pbSetUint(&answer, 2, (uint32_t)baid);
        pbSetUint(&answer, 3, (uint32_t)baid);
        pilotsStore(baid, &request, 5, !strcmp(name, "PilotCreate") ? &answer : NULL, 4);
    }
    else if (!strcmp(name, "PilotUpdate"))
    {
        int32_t baid = pbHas(&request, 3) ? (int32_t)pbUint(&request, 3, 0) : lastBaid;
        pilotsStore(baid, &request, 2, NULL, 0);
    }
    else if (!strcmp(name, "BattleUpdate"))
    {
        // A sortie's end: the card's pilot as the game has it now (its
        // levels, points, MS data), stored; nothing for a guest.
        int32_t baid = pbHas(&request, 7) ? (int32_t)pbUint(&request, 7, 0) : lastBaid;
        if (!pbUint(&request, 6, 0) && baid && pbHas(&request, 2))
            pilotsStore(baid, &request, 2, NULL, 0);
    }

    snprintf(messageName, sizeof(messageName), "V403RES_%s", name);
    gkeComplete(gkeMessage(messageName), &answer);
    response->status = 200;
    response->contentType = "application/octet-stream";
    response->body = pbSerialize(&answer, &response->length);
    if (namcoEs1NetTrace)
    {
        fprintf(stderr, "GUNDAM server: -> %s, %zu bytes:", messageName, response->length);
        for (size_t i = 0; i < response->length && i < 96; i++)
            fprintf(stderr, " %02x", response->body[i]);
        fprintf(stderr, "\n");
    }
    pbFree(&request);
    pbFree(&requestHeader);
    pbFree(&header);
    pbFree(&answer);
}
