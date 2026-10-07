// Counter Strike NEO: the shop's store server, in the game process.
//
// A cabinet talks to the store server at <its subnet>.241 (localms1):
//  - LEDZONE SOAP (Axis C++ rpc/encoded) on port 80, /lz/services/<Manager>:
//    member card login (executeIDCommand), startGame, player name, saved
//    config files and values, clans, rankings...
//  - APDU packets over TCP on 21584/21585 (one-way; each reply is a new
//    connection to the cabinet's port 18253, matched by the sequence byte
//    [0x17]): LOGINPC, LOGIN, SERVER_STATUS, GET_SERVER, RUN_SERVER...
// Without it the game runs in "local mode" (trial/tutorial only, nothing
// saved). This file answers both, from the formats of the engine's own
// Axis deserializers (Axis_DeSerialize_*) and reply handlers (net_frame,
// makeLists): connect() to x.x.x.241 is redirected to these listeners
// (csneo_display.c). Players are keyed by member card ID (the card reader
// emulation in csneo_display.c) and saved under CSNEO_SAVE_DIR.
//
// SOAP results are strings: "COMPLETE", "CONFIG_NOT_FOUND"... Methods the
// stubs read with Call vtable 0x68 return a plain string, the others a
// ResultFor<Method> struct whose every field is sent (an absent nested
// object makes Axis return NULL for the whole result).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

#define SRV_HTTP_PORT 18080
#define SRV_CAB_PORT 18253
#define SRV_STORE "LZ0001"

// Field lists of the Axis types (kind letter + name): i int, b bool,
// s string, d dateTime, 6 base64, a array, A string array, o object (type =
// the field name capitalized, configFile = SimpleFileBean).
static const struct { const char *name, *fields; } srv_types[] = {
    {"ResultForLogout", "bcheckEnqueteRequired sresult"},
    {"ResultForStartGame", "iplayDays splayerName iuserSection bregistrationRequired sresult bcanTrial iplayWeeks bglobal scluster"},
    {"ResultForGetNews", "AcenterNewsList sresult AstoreNewsList"},
    {"ResultForExecuteIDCommand", "bcheckEnqueteRequired sresult bstaffUser ssysID sstoreCD"},
    {"ResultForGetLeftPoint", "ileftPoint sresult"},
    {"SimpleFileBean", "6body sname"},
    {"ResultForLoadConfigFile", "oconfigFile sresult"},
    {"ResultForGetLeftTime", "ileftTime sresult"},
    {"ResultForLoadConfigValueList", "aconfigValueList sresult"},
    {"Config", "sfactorCD dtime svalue"},
    {"ResultForTrialLogin", "sresult ssysID sstoreCD"},
    {"RecencyCRM", "sfactorCD btemporary svalue"},
    {"ResultForGetEnquete", "oenquete sresult sstaffCD sstaffStoreCD"},
    {"HistoryCRM", "sfactorCD svalue iweeks"},
    {"EnqueteAnswer", "aquestionAnswerList ssheetCD ssysID"},
    {"QuestionAnswer", "sanswerCD sitemCD bstore stextAnswer"},
    {"ResultForCheckClanRegistrationStatus", "smemberClanCD smyClanCD sresult sstatusCD"},
    {"ResultForFindClan", "asimpleClanList sresult"},
    {"ResultForLoadClanList", "aclanList sresult"},
    {"ResultForRegisterClan", "oclan sresult"},
    {"ResultForRegisterClanMember", "oclan sresult"},
    {"ResultForUpdateClanPassword", "oclan sresult"},
    {"Clan", "spassword iareaRanking sclanCD irating iprefectureRanking ileaderRating aclanMemberList sgameCD aconfigList sleaderName shomeGround inationalRanking sname istoreRanking sleaderSysID"},
    {"ClanMember", "splayerName srating ssysID"},
    {"SimpleClan", "sname sclanCD"},
    {"ResultForGetPersonalRankingList", "apersonalRankingList sresult"},
    {"ResultForGetAreaList", "aareaList sresult"},
    {"PersonalRanking", "iareaRanking sfactorCD sname inationalRanking iprefectureRanking istoreRanking sunit"},
    {"ResultForGetClanRanking", "oclanRanking sresult"},
    {"ClanRanking", "oprefectureClanRanking ostoreClanRanking irange oareaClanRanking onationalClanRanking"},
    {"NationalClanRanking", "aclanRankerList"},
    {"Area", "sareaCD sname aprefectureList"},
    {"ResultForGetFactorRankingList", "afactorRankingList sresult"},
    {"PrefectureClanRanking", "aclanRankerList sprefectureCD sname"},
    {"AreaClanRanking", "aclanRankerList sareaCD sname"},
    {"FactorRanking", "oareaRanking sfactorCD sname onationalRanking oprefectureRanking irange ostoreRanking sunit"},
    {"ClanBattle", "ijoinMember sloseClanCD smapCD sstartTime duploadTime swinClanCD"},
    {"ResultForStoreMedidateGetCountOfScreenShot", "iregistLimitCount icount sresult"},
    {"ScreenShotFileBean", "6thumbnailBody smapCD scardID smode 6originBody dregistTime"},
    {"Enquete", "aenqueteItemList sname iservicePoint ssheetCD"},
    {"EnqueteItem", "icheckLimit aenqueteAnswerItemList sinputType sitemCD squestion bstore"},
    {"EnqueteAnswerItem", "sanswer sanswerCD"},
    {"StoreRanking", "sname arankerList sstoreCD"},
    {"StoreClanRanking", "aclanRankerList sstoreCD sname"},
    {"Prefecture", "sname sprefectureCD astoreList"},
    {"Ranker", "sname iranking svalue"},
    {"ClanRanker", "sleaderName svalue sname iranking"},
    {"NationalRanking", "arankerList"},
    {"PrefectureRanking", "sname sprefectureCD arankerList"},
    {"AreaRanking", "sareaCD sname arankerList"},
    {"Store", "sname sstoreCD"},
};

// --- growable string
typedef struct { char *p; size_t n, cap; } sbuf;

static void sb_add(sbuf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap)
    {
        b->cap = (b->n + n + 1) * 2 + 256;
        b->p = realloc(b->p, b->cap);
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void sb_puts(sbuf *b, const char *s) { sb_add(b, s, strlen(s)); }

static void sb_printf(sbuf *b, const char *fmt, ...)
{
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    sb_add(b, tmp, n < (int)sizeof(tmp) ? (size_t)n : sizeof(tmp) - 1);
}

static void sb_esc(sbuf *b, const char *s)
{
    for (; s && *s; s++)
    {
        if (*s == '&') sb_puts(b, "&amp;");
        else if (*s == '<') sb_puts(b, "&lt;");
        else if (*s == '>') sb_puts(b, "&gt;");
        else sb_add(b, s, 1);
    }
}

static int srv_trace(void) { return getenv("CSNEO_TRACE") != NULL; }

// --- storage: <dir>/cards/<card ID> = sysID, <dir>/next, and per player
// <dir>/players/<sysID>/{name,plays,values,file-<factorCD>}.
static char srv_dir[512];
static pthread_mutex_t srv_lock = PTHREAD_MUTEX_INITIALIZER;

static void srv_mkdirs(const char *path)
{
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/')
        {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    mkdir(tmp, 0755);
}

static char *srv_read(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    sbuf b = {0};
    char tmp[4096];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0)
        sb_add(&b, tmp, n);
    fclose(f);
    if (!b.p)
        b.p = strdup("");
    return b.p;
}

static void srv_write(const char *path, const char *data)
{
    char tmp[700];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f)
        return;
    fputs(data, f);
    fclose(f);
    rename(tmp, path);
}

static void srv_clean(char *out, size_t size, const char *s)
{
    size_t i = 0;
    for (; s && *s && i + 1 < size; s++)
        out[i++] = (*s == '/' || *s == '\\' || (unsigned char)*s < ' ') ? '_' : *s;
    out[i] = 0;
}

static void srv_ppath(char *out, size_t size, const char *sid, const char *what)
{
    char s[64], w[200];
    srv_clean(s, sizeof(s), sid);
    srv_clean(w, sizeof(w), what);
    snprintf(out, size, "%s/players/%s/%s", srv_dir, s, w);
}

static char *srv_pget(const char *sid, const char *what)
{
    char path[700];
    srv_ppath(path, sizeof(path), sid, what);
    return srv_read(path);
}

static void srv_pset(const char *sid, const char *what, const char *data)
{
    char path[700], dir[700];
    srv_ppath(path, sizeof(path), sid, what);
    srv_ppath(dir, sizeof(dir), sid, "");
    srv_mkdirs(dir);
    srv_write(path, data);
}

// The member card's player (a new sysID on its first use).
static void srv_card_player(const char *mid, char *sid, size_t size)
{
    char path[700], m[80];
    srv_clean(m, sizeof(m), mid);
    snprintf(path, sizeof(path), "%s/cards/%s", srv_dir, m);
    char *s = srv_read(path);
    if (s && *s)
    {
        snprintf(sid, size, "%s", s);
        free(s);
        return;
    }
    free(s);
    snprintf(path, sizeof(path), "%s/next", srv_dir);
    char *n = srv_read(path);
    int next = n ? atoi(n) : 0;
    free(n);
    if (next < 1)
        next = 1;
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", next + 1);
    srv_write(path, buf);
    snprintf(sid, size, "%010d", next);
    snprintf(path, sizeof(path), "%s/cards", srv_dir);
    srv_mkdirs(path);
    snprintf(path, sizeof(path), "%s/cards/%s", srv_dir, m);
    srv_write(path, sid);
    srv_pset(sid, "plays", "0");
    fprintf(stderr, "CSNeo server: new card %s -> player %s\n", mid, sid);
}

// --- XML: the content of the first <name ...>...</name> after p (unprefixed
// element), entities decoded; NULL if absent. *after = past its end tag.
static char *xml_get(const char *p, const char *name, const char **after)
{
    size_t len = strlen(name);
    for (const char *q = p; (q = strchr(q, '<')); q++)
    {
        if (strncmp(q + 1, name, len) || !strchr(" \t\r\n>/", q[1 + len]))
            continue;
        const char *gt = strchr(q, '>');
        if (!gt)
            return NULL;
        if (gt[-1] == '/')
        {
            if (after)
                *after = gt + 1;
            return strdup("");
        }
        char endtag[80];
        snprintf(endtag, sizeof(endtag), "</%s>", name);
        const char *e = strstr(gt + 1, endtag);
        if (!e)
            return NULL;
        if (after)
            *after = e + strlen(endtag);
        sbuf b = {0};
        for (const char *s = gt + 1; s < e; s++)
        {
            if (*s == '&' && !strncmp(s, "&lt;", 4)) { sb_add(&b, "<", 1); s += 3; }
            else if (*s == '&' && !strncmp(s, "&gt;", 4)) { sb_add(&b, ">", 1); s += 3; }
            else if (*s == '&' && !strncmp(s, "&amp;", 5)) { sb_add(&b, "&", 1); s += 4; }
            else if (*s == '&' && !strncmp(s, "&quot;", 6)) { sb_add(&b, "\"", 1); s += 5; }
            else sb_add(&b, s, 1);
        }
        if (!b.p)
            b.p = strdup("");
        return b.p;
    }
    return NULL;
}

// --- response values: field name -> value (or, for an array field, the
// whole pre-serialized element).
typedef struct { const char *k; char *v; } srv_kv;
typedef struct { srv_kv kv[24]; int n; } srv_vals;

static void sv_set(srv_vals *v, const char *k, const char *val)
{
    if (v->n < 24)
    {
        v->kv[v->n].k = k;
        v->kv[v->n].v = strdup(val ? val : "");
        v->n++;
    }
}

static const char *sv_get(srv_vals *v, const char *k)
{
    for (int i = 0; i < v->n; i++)
        if (!strcmp(v->kv[i].k, k))
            return v->kv[i].v;
    return NULL;
}

static void sv_free(srv_vals *v)
{
    for (int i = 0; i < v->n; i++)
        free(v->kv[i].v);
    v->n = 0;
}

static const char *srv_fields(const char *type)
{
    for (size_t i = 0; i < sizeof(srv_types) / sizeof(srv_types[0]); i++)
        if (!strcmp(srv_types[i].name, type))
            return srv_types[i].fields;
    return NULL;
}

static void srv_ser(sbuf *b, const char *type, const char *tag, srv_vals *v, int depth)
{
    const char *fields = srv_fields(type);
    sb_printf(b, "<%s xsi:type=\"ns2:%s\">", tag, type);
    while (fields && *fields && depth < 6)
    {
        char kind = *fields++;
        char f[64];
        size_t n = strcspn(fields, " ");
        snprintf(f, sizeof(f), "%.*s", (int)n, fields);
        fields += n + (fields[n] == ' ');
        const char *val = sv_get(v, f);
        switch (kind)
        {
        case 'a':
            if (val)
                sb_puts(b, val);
            else
                sb_printf(b, "<%s xsi:type=\"soapenc:Array\" soapenc:arrayType=\"ns2:anyType[0]\"></%s>", f, f);
            break;
        case 'A':
            sb_printf(b, "<%s xsi:type=\"soapenc:Array\" soapenc:arrayType=\"xsd:string[0]\"></%s>", f, f);
            break;
        case 'o':
        {
            char sub[64];
            if (!strcmp(f, "configFile"))
                snprintf(sub, sizeof(sub), "SimpleFileBean");
            else
                snprintf(sub, sizeof(sub), "%c%s", f[0] & ~0x20, f + 1);
            srv_ser(b, sub, f, v, depth + 1);
            break;
        }
        default:
        {
            const char *xsd = kind == 'i' ? "int" : kind == 'b' ? "boolean" : kind == 'd' ? "dateTime" : kind == '6' ? "base64Binary" : "string";
            const char *def = kind == 'i' ? "0" : kind == 'b' ? "false" : kind == 'd' ? "2007-01-01T00:00:00Z" : "";
            sb_printf(b, "<%s xsi:type=\"xsd:%s\">", f, xsd);
            sb_esc(b, val ? val : def);
            sb_printf(b, "</%s>", f);
        }
        }
    }
    sb_printf(b, "</%s>", tag);
}

static const char *srv_simple[] = {
    "reset", "notifyUserCall", "endGame", "trialChargeCount", "trialLogout", "trialEndGame",
    "trialSavePlayerName", "trialStartGame", "saveEnqueteAnswer", "saveHistoryCRM", "saveRecencyCRM",
    "deleteClanMember", "updateClan", "saveClanBattleInfo", "registScreenshotList", "saveLocalConfigFile",
    "payPoint", "saveConfigFile", "saveConfigValueList", "savePlayerName", NULL};

// One SOAP call: fills v (struct result) or returns a plain string result.
static const char *srv_call(const char *method, const char *body, srv_vals *v)
{
    char *sid = xml_get(body, "sysID", NULL);
    const char *ret = NULL;
    if (!sid)
        sid = strdup("");
    pthread_mutex_lock(&srv_lock);
    if (!strcmp(method, "executeIDCommand"))
    {
        char *mid = xml_get(body, "mid", NULL);
        char player[64];
        srv_card_player(mid ? mid : "0", player, sizeof(player));
        free(mid);
        sv_set(v, "result", "COMPLETE");
        sv_set(v, "sysID", player);
        sv_set(v, "storeCD", SRV_STORE);
    }
    else if (!strcmp(method, "trialLogin"))
    {
        sv_set(v, "result", "COMPLETE");
        sv_set(v, "storeCD", SRV_STORE);
    }
    else if (!strcmp(method, "startGame"))
    {
        char *name = srv_pget(sid, "name"), *plays = srv_pget(sid, "plays");
        char buf[32];
        snprintf(buf, sizeof(buf), "%d", (plays ? atoi(plays) : 0) + 1);
        srv_pset(sid, "plays", buf);
        sv_set(v, "result", "COMPLETE");
        sv_set(v, "playerName", name ? name : "");
        sv_set(v, "registrationRequired", name && *name ? "false" : "true");
        sv_set(v, "playDays", buf);
        sv_set(v, "playWeeks", "1");
        // global = global.global: data loaded and saved (else "LOAD ERROR").
        sv_set(v, "global", "true");
        free(name);
        free(plays);
    }
    else if (!strcmp(method, "savePlayerName"))
    {
        char *name = xml_get(body, "playerName", NULL);
        srv_pset(sid, "name", name ? name : "");
        free(name);
        ret = "COMPLETE";
    }
    else if (!strcmp(method, "saveConfigFile") || !strcmp(method, "saveLocalConfigFile"))
    {
        // The Axis client names the file element after its type.
        char *factor = xml_get(body, "factorCD", NULL), *cf = xml_get(body, "SimpleFileBean", NULL);
        if (!cf)
            cf = xml_get(body, "configFile", NULL);
        char *name = cf ? xml_get(cf, "name", NULL) : NULL, *data = cf ? xml_get(cf, "body", NULL) : NULL;
        char key[200];
        snprintf(key, sizeof(key), "file-%s%s", method[4] == 'L' ? "L-" : "", factor ? factor : "");
        sbuf b = {0};
        sb_puts(&b, name ? name : "");
        sb_puts(&b, "\n");
        sb_puts(&b, data ? data : "");
        srv_pset(sid, key, b.p);
        free(b.p);
        free(factor);
        free(cf);
        free(name);
        free(data);
        ret = "COMPLETE";
    }
    else if (!strcmp(method, "loadConfigFile") || !strcmp(method, "loadLocalConfigFile"))
    {
        char *factor = xml_get(body, "factorCD", NULL);
        char key[200];
        snprintf(key, sizeof(key), "file-%s%s", method[4] == 'L' ? "L-" : "", factor ? factor : "");
        char *f = srv_pget(sid, key);
        char *nl = f ? strchr(f, '\n') : NULL;
        if (nl)
        {
            *nl = 0;
            sv_set(v, "result", "COMPLETE");
            sv_set(v, "name", f);
            sv_set(v, "body", nl + 1);
        }
        else
            sv_set(v, "result", "CONFIG_NOT_FOUND");
        free(f);
        free(factor);
    }
    else if (!strcmp(method, "saveConfigValueList"))
    {
        char *all = srv_pget(sid, "values");
        sbuf b = {0};
        const char *p = body;
        char *k;
        // Keep the other factors, replace the ones sent.
        while ((k = xml_get(p, "factorCD", &p)))
        {
            char *val = xml_get(p, "value", &p);
            sb_printf(&b, "%s\t", k);
            sb_puts(&b, val ? val : "");
            sb_puts(&b, "\n");
            if (all)
            {
                // drop the old line of this factor
                size_t kl = strlen(k);
                for (char *line = all; line && *line;)
                {
                    char *next = strchr(line, '\n');
                    if (!strncmp(line, k, kl) && line[kl] == '\t')
                        memmove(line, next ? next + 1 : line + strlen(line), strlen(next ? next + 1 : "") + 1);
                    else
                        line = next ? next + 1 : NULL;
                }
            }
            free(k);
            free(val);
        }
        sbuf out = {0};
        sb_puts(&out, all ? all : "");
        sb_puts(&out, b.p ? b.p : "");
        srv_pset(sid, "values", out.p ? out.p : "");
        free(out.p);
        free(b.p);
        free(all);
        ret = "COMPLETE";
    }
    else if (!strcmp(method, "loadConfigValueList"))
    {
        char *want = xml_get(body, "factorCD", NULL), *all = srv_pget(sid, "values");
        sbuf items = {0};
        int n = 0;
        for (char *line = all; line && *line;)
        {
            char *next = strchr(line, '\n'), *tab = strchr(line, '\t');
            if (next)
                *next = 0;
            if (tab && (!want || !*want || !strncmp(line, want, strlen(want))))
            {
                *tab = 0;
                sb_puts(&items, "<item xsi:type=\"ns2:Config\"><factorCD xsi:type=\"xsd:string\">");
                sb_esc(&items, line);
                sb_puts(&items, "</factorCD><time xsi:type=\"xsd:dateTime\">2007-01-01T00:00:00Z</time><value xsi:type=\"xsd:string\">");
                sb_esc(&items, tab + 1);
                sb_puts(&items, "</value></item>");
                n++;
            }
            line = next ? next + 1 : NULL;
        }
        sbuf arr = {0};
        sb_printf(&arr, "<configValueList xsi:type=\"soapenc:Array\" soapenc:arrayType=\"ns2:%s[%d]\">", n ? "Config" : "anyType", n);
        sb_puts(&arr, items.p ? items.p : "");
        sb_puts(&arr, "</configValueList>");
        sv_set(v, "result", "COMPLETE");
        sv_set(v, "configValueList", arr.p);
        free(arr.p);
        free(items.p);
        free(want);
        free(all);
    }
    else if (!strcmp(method, "getLeftPoint"))
    {
        sv_set(v, "result", "COMPLETE");
        sv_set(v, "leftPoint", "9999");
    }
    else if (!strcmp(method, "getLeftTime"))
    {
        sv_set(v, "result", "COMPLETE");
        sv_set(v, "leftTime", "9999");
    }
    pthread_mutex_unlock(&srv_lock);
    free(sid);
    if (!ret && !v->n)
    {
        for (int i = 0; srv_simple[i]; i++)
            if (!strcmp(method, srv_simple[i]))
                return "COMPLETE";
        sv_set(v, "result", "COMPLETE");
    }
    return ret;
}

static void srv_http_conn(int c)
{
    sbuf in = {0};
    char tmp[8192];
    ssize_t n;
    const char *body = NULL;
    while ((n = recv(c, tmp, sizeof(tmp), 0)) > 0)
    {
        sb_add(&in, tmp, n);
        char *h = strstr(in.p, "\r\n\r\n");
        if (h)
        {
            const char *cl = strcasestr(in.p, "content-length:");
            size_t want = cl && cl < h ? strtoul(cl + 15, NULL, 10) : 0;
            if (in.n - (h + 4 - in.p) >= want)
            {
                body = h + 4;
                break;
            }
        }
    }
    if (!body)
    {
        free(in.p);
        return;
    }
    if (srv_trace())
        fprintf(stderr, "CSNeo server: HTTP %.*s\n", (int)strcspn(in.p, "\r\n"), in.p);
    // <Body><prefix:method xmlns:prefix="namespace">
    char method[64] = "", ns[160] = "";
    const char *b = strstr(body, "Body>");
    const char *t = b ? strchr(b, '<') : NULL;
    if (t)
    {
        const char *name = t + 1, *colon = strchr(name, ':'), *end = name + strcspn(name, " >/");
        char prefix[32] = "";
        if (colon && colon < end)
        {
            snprintf(prefix, sizeof(prefix), "%.*s", (int)(colon - name), name);
            name = colon + 1;
        }
        snprintf(method, sizeof(method), "%.*s", (int)(end - name), name);
        char attr[48];
        snprintf(attr, sizeof(attr), "xmlns:%s=\"", prefix);
        const char *a = strstr(t, attr);
        if (a && a < strchr(t, '>'))
        {
            a += strlen(attr);
            snprintf(ns, sizeof(ns), "%.*s", (int)strcspn(a, "\""), a);
        }
    }
    const char *dump = getenv("CSNEO_TRACE_SOAP");
    if (dump && *dump)
    {
        FILE *f = fopen(dump, "a");
        if (f)
        {
            fprintf(f, "=== %s\n%s\n", method, body);
            fclose(f);
        }
    }
    srv_vals v = {0};
    const char *simple = srv_call(method, t ? t : body, &v);
    sbuf x = {0};
    sb_printf(&x, "<?xml version=\"1.0\" encoding=\"utf-8\"?><soapenv:Envelope "
                  "xmlns:soapenv=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                  "xmlns:soapenc=\"http://schemas.xmlsoap.org/soap/encoding/\" "
                  "xmlns:xsd=\"http://www.w3.org/2001/XMLSchema\" "
                  "xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><soapenv:Body>"
                  "<ns1:%sResponse soapenv:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\" "
                  "xmlns:ns1=\"%s\" xmlns:ns2=\"http://util.common.ledzone.com\">", method, ns);
    if (simple)
        sb_printf(&x, "<%sReturn xsi:type=\"xsd:string\">%s</%sReturn>", method, simple, method);
    else
    {
        char type[96], tag[96];
        if (!strcmp(method, "loadLocalConfigFile"))
            snprintf(type, sizeof(type), "ResultForLoadConfigFile");
        else if (!strcmp(method, "getCountOfScreenShot"))
            snprintf(type, sizeof(type), "ResultForStoreMedidateGetCountOfScreenShot");
        else
            snprintf(type, sizeof(type), "ResultFor%c%s", method[0] & ~0x20, method + 1);
        snprintf(tag, sizeof(tag), "%sReturn", method);
        srv_ser(&x, type, tag, &v, 0);
    }
    sb_printf(&x, "</ns1:%sResponse></soapenv:Body></soapenv:Envelope>", method);
    if (srv_trace())
        fprintf(stderr, "CSNeo server: SOAP %s -> %s\n", method, simple ? simple : sv_get(&v, "result"));
    char hdr[200];
    int hn = snprintf(hdr, sizeof(hdr), "HTTP/1.1 200 OK\r\nContent-Type: text/xml; charset=utf-8\r\n"
                                        "Content-Length: %u\r\nConnection: close\r\n\r\n", (unsigned)x.n);
    send(c, hdr, hn, MSG_NOSIGNAL);
    send(c, x.p, x.n, MSG_NOSIGNAL);
    free(x.p);
    sv_free(&v);
    free(in.p);
}

// --- APDU store server
static unsigned char srv_host[4];
static volatile int srv_hosting, srv_running;

typedef struct { unsigned char *pkt; size_t len; int delay_ms; } srv_reply;

static void *srv_reply_thread(void *arg)
{
    srv_reply *r = arg;
    usleep(r->delay_ms * 1000);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in to = {0};
    to.sin_family = AF_INET;
    to.sin_port = htons(SRV_CAB_PORT);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s >= 0 && connect(s, (struct sockaddr *)&to, sizeof(to)) == 0)
        send(s, r->pkt, r->len, MSG_NOSIGNAL);
    else if (srv_trace())
        fprintf(stderr, "CSNeo server: APDU reply %02x: cabinet unreachable\n", r->pkt[1]);
    if (s >= 0)
        close(s);
    free(r->pkt);
    free(r);
    return NULL;
}

static void srv_send(const unsigned char *pkt, size_t len, int delay_ms)
{
    srv_reply *r = malloc(sizeof(*r));
    r->pkt = malloc(len);
    memcpy(r->pkt, pkt, len);
    r->len = len;
    r->delay_ms = delay_ms;
    pthread_t th;
    if (pthread_create(&th, NULL, srv_reply_thread, r) == 0)
        pthread_detach(th);
}

static void srv_apdu(const unsigned char *pkt, size_t n)
{
    unsigned char rep[0x40];
    size_t replen = 0x20;
    memset(rep, 0, sizeof(rep));
    memcpy(rep, pkt, 0x1c); // header echoed, payload length 0
    unsigned cmd = pkt[1];
    if (srv_trace())
        fprintf(stderr, "CSNeo server: APDU cmd %02x sub %02x seq %02x len %u\n", cmd, pkt[2], pkt[0x17], (unsigned)(n - 0x20));
    switch (cmd)
    {
    case 0x00: // LOGIN: [2] = 0x10 is "OK" for its callback
        rep[2] = 0x10;
        break;
    case 0x01: // LOGINPC: also "logged into the center" (F2 sub 2)
    {
        unsigned char f2[0x20] = {0};
        f2[1] = 0xf2;
        f2[2] = 2;
        srv_send(f2, sizeof(f2), 400);
        break;
    }
    case 0x52: // GET_SERVER2 ("start now"): no match running -> this cabinet hosts
    {
        unsigned char a0[0x40] = {0};
        memcpy(srv_host, pkt + 4, 4);
        srv_hosting = 1;
        srv_running = 0;
        a0[1] = 0xa0;
        a0[4] = 127, a0[5] = 0, a0[6] = 1, a0[7] = 241;
        memcpy(a0 + 0x0a, pkt + 0x0a, 10);
        memcpy(a0 + 0x20, pkt + 0x0a, 10);
        a0[0x32] = 1; // mode
        a0[0x1c] = 0x20;
        srv_send(a0, sizeof(a0), 600);
        break;
    }
    case 0xb0: // SERVER_STATUS after RUN_SERVER: the host is up
        if (srv_hosting && n >= 0x2d)
            srv_running = 1;
        break;
    case 0x50: // GET_SERVER: point the cabinet at the host
        if (srv_running)
        {
            rep[2] = 0x10;
            memcpy(rep + 0x20, srv_host, 4);
            rep[0x24] = (SRV_CAB_PORT + 6) & 0xff; // 18259
            rep[0x25] = (SRV_CAB_PORT + 6) >> 8;
            rep[0x1c] = 0x20;
            replen = 0x40;
        }
        break;
    }
    srv_send(rep, replen, 200);
}

static void srv_apdu_conn(int c)
{
    sbuf in = {0};
    char tmp[8192];
    ssize_t n;
    while ((n = recv(c, tmp, sizeof(tmp), 0)) > 0)
        sb_add(&in, tmp, n);
    size_t off = 0;
    while (in.p && in.n - off >= 0x20)
    {
        const unsigned char *p = (unsigned char *)in.p + off;
        size_t len = 0x20 + (p[0x1c] | p[0x1d] << 8 | p[0x1e] << 16 | (size_t)p[0x1f] << 24);
        if (len > in.n - off)
            break;
        srv_apdu(p, len);
        off += len;
    }
    free(in.p);
}

// --- listeners
typedef struct { int fd; void (*fn)(int); } srv_conn;

static void *srv_conn_thread(void *arg)
{
    srv_conn *c = arg;
    c->fn(c->fd);
    close(c->fd);
    free(c);
    return NULL;
}

typedef struct { int port; void (*fn)(int); } srv_listener;

static void *srv_listen_thread(void *arg)
{
    srv_listener *l = arg;
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(l->port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) || listen(s, 16))
    {
        fprintf(stderr, "CSNeo server: port %d: %s\n", l->port, strerror(errno));
        return NULL;
    }
    for (;;)
    {
        int c = accept(s, NULL, NULL);
        if (c < 0)
            continue;
        srv_conn *conn = malloc(sizeof(*conn));
        conn->fd = c;
        conn->fn = l->fn;
        pthread_t th;
        if (pthread_create(&th, NULL, srv_conn_thread, conn) == 0)
            pthread_detach(th);
        else
        {
            close(c);
            free(conn);
        }
    }
    return NULL;
}

static void srv_start_once(void)
{
    const char *d = getenv("CSNEO_SAVE_DIR"), *home = getenv("HOME");
    if (d && *d)
        snprintf(srv_dir, sizeof(srv_dir), "%s", d);
    else
        snprintf(srv_dir, sizeof(srv_dir), "%s/.local/share/csneo", home ? home : "/tmp");
    srv_mkdirs(srv_dir);
    static srv_listener ls[] = {{SRV_HTTP_PORT, srv_http_conn}, {21584, srv_apdu_conn}, {21585, srv_apdu_conn}};
    for (size_t i = 0; i < sizeof(ls) / sizeof(ls[0]); i++)
    {
        pthread_t th;
        if (pthread_create(&th, NULL, srv_listen_thread, &ls[i]) == 0)
            pthread_detach(th);
    }
    fprintf(stderr, "CSNeo server: store server up (saves in %s)\n", srv_dir);
}

// Started on the game's first connection to the store server.
static void csneo_server_start(void)
{
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, srv_start_once);
}
