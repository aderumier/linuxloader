// IQ Paradise 2008's board (IGS M408; its program is not on the disk): its
// services as the game uses them, answered in the loader. Its requests,
// their key taken away by igsA27.c: word 0 the kind (0x3fb a service, 1 a
// game's work), 1 the service; the fields after (in words) as each service
// has them. The reply in the same layout, its first three words those of
// the request (the game checks them), what the board answers after.
//
// Its services, from the game's calls:
//   0x21  its timers: op (word 2) 1 their count (word 5), 2 a new timer
//         (its id in word 3, word 4 an error), 3 one stopped (id in word 5),
//         4 one started, running again at each end (id, its time in ms, the function the game calls at
//         its end, the game's clock), 5 the ended ones' functions (their
//         count in word 3, from word 6), 6 whether one ended since asked (word 3),
//         8 and 9 one paused and resumed
//   0x27  its settings and bookkeeping (op in word 2: 1 read, 2 written):
//         "tsgcardigsrd" at word 23, 0x1424 bytes from word 26
//   0x28, 0x29  its language and region (word 3): 1 and 1, simplified
//         Chinese, China (the dump's M408 CNC)
//   0x22  a viewport taken (op 3: word 3 1)
//   0x26  its switches (op 2: their bits in word 3, the coins put in
//         since in word 5)
//   0x2c  its version (word 5 1): the game's 12 characters, one a word
//         from word 8, sent back reversed
//   0x2d, 0x2e  values of its own (word 6)
//   0x30  a value kept (op 3, word 5) and read back (op 4, word 3)
//   0x2f  its switches: bytes from 0x5c (1s by default, as the game's)

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "igs.h"

#define TIMERS 64
#define SETTINGS_FILE "iq2008card.bin"

typedef struct
{
    int used, running, ticks, calls;
    uint32_t function;
    int64_t period, end, left; // (ms; left: the time left while paused)
} Timer;

static Timer timers[TIMERS];

static int64_t nowMs(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static Timer *timer(uint32_t id)
{
    return id >= 1 && id <= TIMERS && timers[id - 1].used ? &timers[id - 1] : NULL;
}

static void timerService(const uint32_t *request, uint32_t *out, size_t words)
{
    uint32_t op = request[2];
    int64_t now = nowMs();
    Timer *t;

    // (they run again at their end: the game's never start theirs anew,
    // its 1 s uptime and 60 s clock check, its frame timer)
    for (int i = 0; i < TIMERS; i++)
        while (timers[i].running && now >= timers[i].end)
        {
            timers[i].end += timers[i].period;
            timers[i].ticks = 1;
            if (timers[i].calls < 16)
                timers[i].calls++;
            if (now - timers[i].end > 1000)
                timers[i].end = now;
        }
    switch (op)
    {
    case 1:
        memset(timers, 0, sizeof(timers));
        break;
    case 2:
        for (int i = 0; i < TIMERS; i++)
            if (!timers[i].used)
            {
                memset(&timers[i], 0, sizeof(timers[i]));
                timers[i].used = 1;
                out[3] = (uint32_t)i + 1;
                return;
            }
        out[4] = 1;
        fprintf(stderr, "IGS IQ2008: out of timers\n");
        break;
    case 3:
        if ((t = timer(request[5])))
            t->running = t->ticks = t->calls = 0;
        break;
    case 4:
        if ((t = timer(request[5])))
        {
            t->running = 1;
            t->ticks = t->calls = 0;
            t->period = (int32_t)request[6] > 0 ? (int32_t)request[6] : 1;
            t->end = now + t->period;
            t->left = -1;
            t->function = request[7];
        }
        break;
    case 5:
    {
        uint32_t n = 0;
        for (int i = 0; i < TIMERS && 6 + n < words; i++)
            for (; timers[i].calls && 6 + n < words; timers[i].calls--)
                if (timers[i].function)
                    out[6 + n++] = timers[i].function;
        out[3] = n;
        break;
    }
    case 6:
        t = timer(request[5]);
        out[3] = t && t->ticks;
        if (t)
            t->ticks = 0;
        break;
    case 8:
        if ((t = timer(request[5])) && t->running)
        {
            t->left = t->end - now;
            t->running = 0;
        }
        break;
    case 9:
        if ((t = timer(request[5])) && !t->running && t->left >= 0)
        {
            t->end = now + t->left;
            t->left = -1;
            t->running = 1;
        }
        break;
    default:
        break;
    }
}

// 0x27: the settings kept on the board, in the game's folder
static void settingsService(const uint32_t *request, uint32_t *out, size_t size)
{
    if (request[2] == 2)
    {
        FILE *f = fopen(SETTINGS_FILE, "wb");
        if (f)
        {
            fwrite(request + 3, 1, size - 12, f);
            fclose(f);
        }
        return;
    }
    FILE *f = fopen(SETTINGS_FILE, "rb");
    if (f)
    {
        size_t n = fread(out + 3, 1, size - 12, f);
        (void)n;
        fclose(f);
    }
}

// --- its games' work (kind 1) ---
// In a game the board leads: the game names it (igsIq2008Game, register 0),
// sends its state (vPccard_GameWorkInit: words 3 on, the game's report)
// and waits for the board's commands: their count in word 3, from word 4
// each command and its count of words, then those (none here); the
// report's bytes from word 7, its own sent back. Each game has its own
// commands; the board's choices from the game's report.
static int game, step;

// IQnet (M106 board, IQ Paradise 2008's protocol): its games told apart by
// their start, the call of its GameStart (0x08183330, register 0 and the
// first report) found on the game's stack: some ids are several games'
// (0x83, 0x90, 0x91), each its own director here (IQNET(n)); the others
// are IQ Paradise 2008's games, its directors.
#define IQNET_GAME_START 0x08183330u
#define IQNET(n) (0x100 + (n))
#define IQNET_NINEBALL 0x290
typedef struct
{
    uint32_t site; // (its call of GameStart)
    int game;      // (its director)
} IqnetGame;

static const IqnetGame iqnetGames[] = {
    {0x081ff8c5, 0x80}, // GamePhoto2009
    {0x0821cdff, IQNET(0x70)}, // GameBlindChess2
    {0x082266dd, 0x68}, // zoo
    {0x08231fcd, IQNET(0x6b)},
    {0x0823a75c, IQNET(0x6d)},
    {0x08244ab4, 0x6f}, // GameGalong
    {0x0825543d, 0x71}, // botlam
    {0x08259d65, 0x61}, // GameShiSen2
    {0x0826a2fc, IQNET(0x6a)},
    {0x0827761d, IQNET(0x72)}, // taketwo
    {0x0827d21c, 0x73},
    {0x08289073, 0x74}, // GameGoldFlower
    {0x0829136c, 0x78},
    {0x082a5d94, 0x79}, // GameMiniSys
    {0x082caa9c, 0x7b},
    {0x082e9765, 0x7c}, // GameZuma
    {0x082fb225, IQNET(0x7d)}, // GameThirteen
    {0x08322dcc, 0x84},
    {0x08331a95, IQNET(0x86)}, // GameTreasure2
    {0x08348575, IQNET(0x8b)}, // GameConnect
    {0x08387c54, IQNET(0x83)}, // GameDodizu
    {0x083a8904, IQNET(0x83)}, // GameDZ2Net_
    {0x083ece45, IQNET(0x85)}, // GameBoxxi
    {0x083f1f8d, IQNET(0x87)}, // GamePhotoPop
    {0x08407ef5, IQNET(0x88)}, // GameFlyingFish
    {0x0841c2d5, IQNET(0x89)}, // GameOutlaw
    {0x08472305, IQNET(0x91)}, // GameStandardMJ
    {0x08434eb6, IQNET(0x8c)},
    {0x0843c195, IQNET(0x8d)}, // GameTower
    {0x0844faed, IQNET(0x8e)}, // GameRunFast
    {0x084b5d23, IQNET(0x90)}, // GamePool
    {0x084d3fe3, IQNET(0x90)}, // GamePool
    {0x084f26fd, IQNET_NINEBALL}, // GamePool
    {0x0850f69d, IQNET(0x8f)}, // GameBig2
    {0x08533bee, IQNET(0x91)}, // GameFood3
    {0x0853e7b3, IQNET(0x83)}, // GameShortDZ2Net_
    {0x0856b804, IQNET(0x91)}, // vNetGame_FonSensa
    {0x08625a45, 0x80}, // GamePhoto_net
    {0x0863b2a5, IQNET(0x91)}, // GameAnswer
};

static int iqnetGame(void)
{
    static int isIqnet = -1;
    if (isIqnet < 0)
    {
        // (the table is IQnet's when its first call is there)
        const uint8_t *call = (const uint8_t *)(uintptr_t)iqnetGames[0].site;
        int32_t rel;
        memcpy(&rel, call + 1, 4);
        isIqnet = call[0] == 0xe8 && iqnetGames[0].site + 5 + (uint32_t)rel == IQNET_GAME_START;
    }
    if (!isIqnet)
        return -1;
    const uint32_t *stack = __builtin_frame_address(0);
    for (int i = 0; i < 2048; i++)
        for (size_t g = 0; g < sizeof(iqnetGames) / sizeof(iqnetGames[0]); g++)
            if (stack[i] == iqnetGames[g].site + 5)
                return iqnetGames[g].game;
    return -1;
}

void igsIq2008Game(uint8_t id)
{
    int known = id ? iqnetGame() : -1;
    game = known >= 0 ? known : id;
    step = 0;
    if (getenv("IGS_IQ2008_TRACE"))
        printf("IGS IQ2008: game %02x (director %x)\n", id, game);
}

// The board's next command for the game, from its report (the words the
// game sent after its header, from word 7), which goes back to the game
// with what the board changed in it (some games' stage and turn counters
// are the board's); NO_COMMAND when not known (0 is one of Boxxi's).
#define NO_COMMAND 0xffffffffu
static uint32_t gameCommand(uint32_t *report)
{
    switch (game)
    {
    case 0x84:
        // 果冻精灵: f0 its stage set, f1 played, f2 its end, f3 the game
        // asked whether it goes on (report word 2: 1 while the player is
        // in and under its 8 stages), f4 its end
        switch (step++)
        {
        case 0:
            return 0xf0;
        case 1:
            return 0xf1;
        case 2:
            return 0xf2;
        case 3:
            return 0xf3;
        default:
            step = report[2] & 0xff ? 1 : 0;
            return report[2] & 0xff ? 0xf0 : 0xf4;
        }
    case 0x6e:
        // treasure: a0 the whole game played (its 4 rounds, until out),
        // a2 its score handed back and its end shown, a3 its end
        switch (step++)
        {
        case 0:
            return 0xa0;
        case 1:
            return 0xa2;
        default:
            return 0xa3;
        }
    case 0x71:
        // botlam: d0 the whole game played (its 16 stages, until out,
        // its end shown), d2 its score handed back, d3 its end
        switch (step++)
        {
        case 0:
            return 0xd0;
        case 1:
            return 0xd2;
        default:
            return 0xd3;
        }
    case 0x66:
        // pipe: 20 its 6 stages picked, then each frame 22 (a tick: stage
        // loaded, played) and 21 (drawn) until it ends (report word 3
        // byte 0: stages done, time out or quit), 23 its end banner, 24
        // its score handed back, 25 its end
        switch (step)
        {
        case 0:
            step = 1;
            return 0x20;
        case 1:
            if (report[3] & 0xff || report[0] == 0x17)
            {
                step = 3;
                return 0x23;
            }
            step = 2;
            return 0x22;
        case 2:
            step = 1;
            return 0x21;
        case 3:
            step = 4;
            return 0x24;
        default:
            return 0x25;
        }
    case 0x61:
        // GameShiSen2: c0 the stage set (report word 1, the board's, of
        // report word 2), c1 played, c2 its end, c4 the game asked whether
        // it goes on (report word 4 byte 1: 1 while not out), the next
        // stage; c3 its end (all clear when the stage reached the count)
        switch (step++)
        {
        case 0:
            report[1] = 0;
            return 0xc0;
        case 1:
            return 0xc1;
        case 2:
            return 0xc2;
        case 3:
            return 0xc4;
        default:
            if (report[4] >> 8 & 0xff && ++report[1] < report[2])
            {
                step = 1;
                return 0xc0;
            }
            return 0xc3;
        }
    case 0x64:
        // blind3: d0 the round set (level: report word 4, the board's),
        // d4 asks whether the round goes on (report word 1), the move of
        // the side in report word 5 (d1 the player, d2 the CPU), the
        // board passing the turn; d6 the round's end, d5 asks whether the
        // game goes on (report word 1), the next level or d8 its end
        switch (step)
        {
        case 0:
            report[4] = 0;
            step = 1;
            return 0xd0;
        case 1:
            step = 2;
            return 0xd4;
        case 2:
            if (report[1] & 0xff)
            {
                step = 3;
                return report[5] ? 0xd2 : 0xd1;
            }
            step = 4;
            return 0xd6;
        case 3:
            report[5] ^= 1;
            step = 2;
            return 0xd4;
        case 4:
            step = 5;
            return 0xd5;
        default:
            if (report[1] & 0xff && report[4] < 23)
            {
                report[4]++;
                step = 1;
                return 0xd0;
            }
            return 0xd8;
        }
    case 0x5e:
        // GameSeven: 70 the round dealt (round: report word 2, the
        // board's, 12 rounds), the card of the seat in report word 3 (71
        // the player, 72 the CPU), 73 the turn passed or the round ended
        // (report word 4 byte 0); 75 the scores, 78 asks whether it goes
        // on (report word 4 byte 3), the next round or 76 the final
        // scores; out (report word 4 byte 2) 76; 77 its end
        switch (step)
        {
        case 0:
            report[2] = 0;
            step = 1;
            return 0x70;
        case 1:
            step = 2;
            return report[3] ? 0x72 : 0x71;
        case 2:
            step = 3;
            return 0x73;
        case 3:
            if (report[4] >> 16 & 0xff)
            {
                step = 6;
                return 0x76;
            }
            if (report[4] & 0xff)
            {
                step = 4;
                return 0x75;
            }
            step = 2;
            return report[3] ? 0x72 : 0x71;
        case 4:
            step = 5;
            return 0x78;
        case 5:
            if (report[4] >> 24 && report[2] < 11)
            {
                report[2]++;
                step = 1;
                return 0x70;
            }
            step = 6;
            return 0x76;
        default:
            return 0x77;
        }
    case 0x6f:
        // GameGalong: b0 its stage set, b1 played, b2 its end, b3 the game
        // asked whether it goes on (report word 1: 1 while the player is
        // in and under its 10 stages), b4 its end
        switch (step++)
        {
        case 0:
            return 0xb0;
        case 1:
            return 0xb1;
        case 2:
            return 0xb2;
        case 3:
            return 0xb3;
        default:
            step = report[1] & 0xff ? 1 : 0;
            return report[1] & 0xff ? 0xb0 : 0xb4;
        }
    case 0x60:
        // domino: 90 the round set (round: report word 0, the board's, 12
        // rounds), 95 asks whether the round goes on (report word 4: no
        // hand empty, not blocked), the tile of the seat in report word 1
        // (91 the player, 92 the CPU, each passing the turn); 93 the
        // round's result, 94 the scores, the next round or, out (report
        // word 6 byte 1) or after the last, 96 its end
        switch (step)
        {
        case 0:
            report[0] = 0;
            step = 1;
            return 0x90;
        case 1:
            step = 2;
            return 0x95;
        case 2:
            if (report[4] & 0xff && !(report[6] >> 8 & 0xff))
            {
                step = 1;
                return report[1] ? 0x92 : 0x91;
            }
            step = 3;
            return 0x93;
        case 3:
            step = 4;
            return 0x94;
        default:
            if (!(report[6] >> 8 & 0xff) && report[0] < 11)
            {
                report[0]++;
                step = 1;
                return 0x90;
            }
            return 0x96;
        }
    case 0x72:
        // taketwo: e0 its stage set, e1 played (its continue inside),
        // e2 its tally, e3 its end; the stage is the board's (report
        // word 0, the game never steps it: 20 stages, 20 = all clear),
        // the game over in report word 4 byte 1
        switch (step++)
        {
        case 0:
            return 0xe0;
        case 1:
            return 0xe1;
        case 2:
            return 0xe2;
        default:
            if ((report[4] >> 8 & 0xff) || report[1] == 0x17)
                return 0xe3;
            step = 1;
            if (++report[0] >= 20)
                return 0xe3;
            return 0xe0;
        }
    case 0x73:
        // mjchess: e1 its deal, e2 the player's turn / e3 a CPU's (the
        // game turns them, player in report word 1), e4 asks whether
        // the round goes on and e0 the game (report word 3), e5 the
        // round's result, e6 its end (freed), e7 done
        switch (step)
        {
        case 0:
            step = 1;
            return 0xe1;
        case 1:
            step = 2;
            return report[1] & 3 ? 0xe3 : 0xe2;
        case 2:
            step = 3;
            return 0xe0;
        case 3:
            step = report[3] & 0xff ? 4 : 7;
            return report[3] & 0xff ? 0xe4 : 0xe6;
        case 4:
            if (report[3] & 0xff)
            {
                step = 2;
                return report[1] & 3 ? 0xe3 : 0xe2;
            }
            step = 5;
            return 0xe5;
        case 5:
            step = 6;
            return 0xe0;
        case 6:
            step = report[3] & 0xff ? 1 : 7;
            return report[3] & 0xff ? 0xe1 : 0xe6;
        default:
            return 0xe7;
        }
    case 0x74:
        // goldflower: f0 its round set, f1 played, f2 its end, f3 the
        // game asked whether it goes on (report word 1: 1 while the
        // player is in and under its 16 rounds), f4 its end (freed), f5
        // done
        switch (step++)
        {
        case 0:
            return 0xf0;
        case 1:
            return 0xf1;
        case 2:
            return 0xf2;
        case 3:
            return 0xf3;
        case 4:
            step = report[1] & 0xff ? 1 : 5;
            return report[1] & 0xff ? 0xf0 : 0xf4;
        default:
            return 0xf5;
        }
    case 0x75:
        // crazy8: e0 its deal, e1 the player's turn / e2 a CPU's (the
        // game turns them, player in report word 1), e3 a round's
        // result, e4 done; the board ends the round: the first player
        // out of cards (words 2-5) while word 7 is not 4 or 6 is the
        // winner (words 8, 9), the round in word 0 (12 of them); game
        // over in word 14 byte 2
        switch (step)
        {
        case 0:
            step = 1;
            return 0xe0;
        case 1:
            if ((report[14] >> 16 & 0xff) || report[10] == 0x17)
            {
                step = 3;
                return 0xe4;
            }
            for (int i = 0; i < 4; i++)
                if (!(report[2 + i] & 0xff) && report[7] != 4 && report[7] != 6)
                {
                    report[8] = i;
                    report[9] = i;
                    report[0]++;
                    step = 2;
                    return 0xe3;
                }
            return report[1] & 3 ? 0xe2 : 0xe1;
        case 2:
            if ((report[14] >> 16 & 0xff) || report[0] >= 12)
            {
                step = 3;
                return 0xe4;
            }
            step = 1;
            return 0xe0;
        default:
            return 0xe4;
        }
    case 0x76:
        // wordshow: e0 its stage set, e1 played, e2 its end, e3 the game
        // asked whether it goes on (report word 1: 1 while the player is
        // in), e4 its end (freed), e5 done
        switch (step++)
        {
        case 0:
            return 0xe0;
        case 1:
            return 0xe1;
        case 2:
            return 0xe2;
        case 3:
            return 0xe3;
        case 4:
            step = report[1] & 0xff ? 1 : 5;
            return report[1] & 0xff ? 0xe0 : 0xe4;
        default:
            return 0xe5;
        }
    case 0x77:
        // tact2008: 0x20 its stage set, 0x21 its start, 0x22 a cell
        // picked (report word 5: 1 when one was), 0x23 its question
        // (word 1: 1 when the stage is cleared), 0x24 the game asked
        // whether it goes on (word 5), 0x25 its ending (stage 4), 0x26
        // done; the stage is the board's (word 0: 0-3, then 4)
        switch (step)
        {
        case 0:
            step = 1;
            return 0x20;
        case 1:
            step = 2;
            return 0x21;
        case 2:
            step = 3;
            return 0x22;
        case 3:
        case 4:
            if (report[1] & 0xff)
            {
                if (++report[0] >= 4)
                {
                    step = 6;
                    return 0x25;
                }
                step = 1;
                return 0x20;
            }
            if (step == 3 && (report[5] & 0xff))
            {
                step = 4;
                return 0x23;
            }
            step = 5;
            return 0x24;
        case 5:
            step = report[5] & 0xff ? 3 : 6;
            return report[5] & 0xff ? 0x22 : 0x25;
        default:
            return 0x26;
        }
    case 0x78:
        // dress: 0x30 its stage set, 0x31 played, 0x32 its end, 0x33 the
        // game asked whether it goes on (report word 1: 1 while the
        // player is in), 0x34 its end (freed), 0x35 done
        switch (step++)
        {
        case 0:
            return 0x30;
        case 1:
            return 0x31;
        case 2:
            return 0x32;
        case 3:
            return 0x33;
        case 4:
            step = report[1] & 0xff ? 1 : 5;
            return report[1] & 0xff ? 0x30 : 0x34;
        default:
            return 0x35;
        }
    case 0x7a:
        // musicremeb: 0x50 its stage set, 0x51 played, 0x52 its end,
        // 0x53 the game asked whether it goes on (report word 2: 1 while
        // the player is in and under its 5 stages), 0x54 its end
        // (freed), 0x55 done
        switch (step++)
        {
        case 0:
            return 0x50;
        case 1:
            return 0x51;
        case 2:
            return 0x52;
        case 3:
            return 0x53;
        case 4:
            step = report[2] & 0xff ? 1 : 5;
            return report[2] & 0xff ? 0x50 : 0x54;
        default:
            return 0x55;
        }
    case 0x5f:
        // 拱猪: 30 the deal, then 31 (the player's seat, report word 2,
        // has the turn, word 1) or 32 (the others) for each card; the hand
        // ends at 13 tricks (word 3): 35 its scores; 12 hands, then 33 the
        // final table, 37 its end; out (word 7 top byte, or word 4 = 0x17)
        // goes straight to 33
        {
            static int hand;
            int over = (report[7] >> 24) || report[4] == 0x17;

            switch (step)
            {
            case 0:
                hand = 0;
                report[0] = 0;
                step = 1;
                return 0x30;
            case 1:
                if (over)
                {
                    step = 3;
                    return 0x33;
                }
                if (report[3] >= 13)
                {
                    step = 2;
                    return 0x35;
                }
                return report[1] == report[2] ? 0x31 : 0x32;
            case 2:
                if (!over && ++hand < 12)
                {
                    report[0] = (uint32_t)hand;
                    step = 1;
                    return 0x30;
                }
                step = 3;
                return 0x33;
            default:
                return 0x37;
            }
        }
    case 0x82:
        // d0 one frame of the game, again until it is over (report word
        // 2), then d1 its end
        return report[2] & 0xff || report[4] == 0x17 ? 0xd1 : 0xd0;
    case 0x6c:
        // 80 the game set, 81 a stage set, then 82 its step and 83 its
        // frame until it is cleared (report word 5 = 2) or over (word 6);
        // 84 its end (the stage goes up), 85 next stage or final screen;
        // 81 again while stages are left (word 3 under word 4), else 86
        {
            int over = report[6] & 0xff || report[0] == 0x17;

            switch (step)
            {
            case 0:
                step = 1;
                return 0x80;
            case 1:
                step = 2;
                return 0x81;
            case 2:
                if (over || report[5] == 2)
                {
                    step = 4;
                    return 0x84;
                }
                step = 3;
                return 0x82;
            case 3:
                step = 2;
                return 0x83;
            case 4:
                step = 5;
                return 0x85;
            case 5:
                if (!over && report[3] < report[4])
                {
                    step = 2;
                    return 0x81;
                }
                step = 6;
                return 0x86;
            default:
                return 0x86;
            }
        }
    case 0x67:
        // 30 the whole game (its 12 levels), 32 its teardown, 33 its end
        switch (step++)
        {
        case 0:
            return 0x30;
        case 1:
            return 0x32;
        default:
            return 0x33;
        }
    case 0x6b:
        // 71 one frame of the game until it is over (report word 3),
        // then 72 its teardown, 73 its end
        if (step == 0)
        {
            if (!(report[3] & 0xff) && report[0] != 0x17)
                return 0x71;
            step = 1;
            return 0x72;
        }
        return 0x73;
    case 0x6d:
        // 升级: 90 the deal, then 91 (seat 0, the player; report word 0
        // the turn) or 92 (the others) and 93 the turn passed, until the
        // hands are out (word 3, a count byte each) or it is over (word 6);
        // 94 the hand's result; 90 again while the level (word 1) is under
        // its last, else 95
        {
            int over = report[6] & 0xff || report[2] == 0x17;

            switch (step)
            {
            case 0:
                step = 1;
                return 0x90;
            case 1:
                if (over)
                {
                    step = 3;
                    return 0x94;
                }
                step = 2;
                return report[0] == 0 ? 0x91 : 0x92;
            case 2:
                step = report[3] == 0 || over ? 4 : 1;
                return 0x93;
            case 4:
                step = 3;
                return 0x94;
            case 3:
                if (!over && report[1] <= 0xc)
                {
                    step = 1;
                    return 0x90;
                }
                step = 5;
                return 0x95;
            default:
                return 0x95;
            }
        }
    case 0x6a:
        // 60 a stage set (the board clears its "over" byte, report byte
        // 0x14, word 5's low one), then 61 its step and 62 its frame until that byte is set
        // or the game is out (byte 0x15); 63 its result (the stage goes
        // up, word 3), 64 next or ending; 60 again, else 65 its teardown,
        // 66 its end
        {
            int over = (report[5] >> 8 & 0xff) || report[0] == 0x17;

            switch (step)
            {
            case 0:
                step = 1;
                report[5] &= ~0xffu;
                return 0x60;
            case 1:
                if (over || report[5] & 0xff)
                {
                    step = 3;
                    return 0x63;
                }
                step = 2;
                return 0x61;
            case 2:
                step = 1;
                return 0x62;
            case 3:
                step = 4;
                return 0x64;
            case 4:
                if (!over && report[3] <= 10)
                {
                    step = 1;
                    report[5] &= ~0xffu;
                    return 0x60;
                }
                step = 5;
                return 0x65;
            default:
                return 0x66;
            }
        }
    case 0x65:
        // 10 a round set, then 11 (side 0, the player; report word 3 the
        // side) or 12 (the board's side), 13 the side passed, 14 asked
        // whether the round is over (word 1); 16 its result, 15 asked
        // whether it goes on (word 1): 10 again, else 17 teardown, 18 end
        switch (step)
        {
        case 0:
            step = 1;
            return 0x10;
        case 1:
            step = 2;
            return report[3] & 1 ? 0x12 : 0x11;
        case 2:
            step = 3;
            return 0x13;
        case 3:
            step = 4;
            return 0x14;
        case 4:
            if (!(report[1] & 0xff) && !(report[4] & 0xff) && report[0] != 0x17)
            {
                step = 2;
                return report[3] & 1 ? 0x12 : 0x11;
            }
            step = 5;
            return 0x16;
        case 5:
            step = 6;
            return 0x15;
        case 6:
            if (report[1] & 0xff)
            {
                step = 1;
                return 0x10;
            }
            step = 7;
            return 0x17;
        default:
            return 0x18;
        }
    case 0x7c:
        // zuma: 70 its stage set, 71 played, 72 its end (next stage),
        // 73 the game asked whether it goes on (report word 2: 1 while
        // the player is in and its 6 stages not all cleared), 74 the
        // game over or ending screen, 75 its end
        switch (step++)
        {
        case 0:
            return 0x70;
        case 1:
            return 0x71;
        case 2:
            return 0x72;
        case 3:
            return 0x73;
        case 4:
            if (report[2] & 0xff)
            {
                step = 1;
                return 0x70;
            }
            return 0x74;
        default:
            return 0x75;
        }
    case 0x7e:
        // chaolongdan: 90 its stage set, 91 played, 92 its end (next
        // stage), 93 the game asked whether it goes on (report word 2:
        // 1 while the player is in and under its last stage), 94 the
        // game over or ending screen, 95 its end
        switch (step++)
        {
        case 0:
            return 0x90;
        case 1:
            return 0x91;
        case 2:
            return 0x92;
        case 3:
            return 0x93;
        case 4:
            if (report[2] & 0xff)
            {
                step = 1;
                return 0x90;
            }
            return 0x94;
        default:
            return 0x95;
        }
    case 0x7d:
        // thirteen: 80 its whole game (its hands run by the game, up
        // to 12), 82 its end, 83 quit (81, one idle frame, unused)
        switch (step++)
        {
        case 0:
            return 0x80;
        case 1:
            return 0x82;
        default:
            return 0x83;
        }
    case 0x79:
        // minisys: 42 the game's time into the report (word 6, read
        // back before each other command), 40 the map (a mini game
        // picked, coin prompt when no life), 41 the game played, 42
        // its time back, 43 its result, 42 again; out (report word 10
        // byte 1) -> 44 its end and quit, else the map again; the board's
        // words: lives (3, the game's own from word 4: none taken on a
        // failed game) and the games played (5, at 9 the last)
        report[3] = report[4];
        switch (step++)
        {
        case 0:
            report[5] = 0;
            return 0x42;
        case 1:
            return 0x40;
        case 2:
            return 0x41;
        case 3:
            return 0x42;
        case 4:
            return 0x43;
        case 5:
            report[5]++;
            return 0x42;
        default:
            if ((report[10] >> 8) & 0xff)
                return 0x44;
            step = 2;
            return 0x40;
        }
    case 0x7b:
        // mini2sys: 60 its set, 61 a round (coin prompt when no credit,
        // a mini game played) until out (report word 4 byte 0); then 62
        // its clear show (level, word 3, at 3) or 63 its game over, 64
        // its high scores saved, 65 its end, 66 quit
        switch (step++)
        {
        case 0:
            return 0x60;
        case 1:
            return 0x61;
        case 2:
            if (!(report[4] & 0xff))
            {
                step = 2;
                return 0x61;
            }
            return report[3] == 3 ? 0x62 : 0x63;
        case 3:
            return 0x64;
        case 4:
            return 0x65;
        default:
            return 0x66;
        }
    case 0x83:
        // Dodizu: e0 a hand dealt, e1 a turn (the game hands it to
        // the computer when not the player's seat) while the hand is on
        // (report word 7 byte 1) and each seat has cards (words 2-4),
        // e3 its end; out (word 7 byte 2) -> e4 its end and quit
        switch (step)
        {
        case 0:
            step = 1;
            return 0xe0;
        case 1:
            if (!((report[7] >> 16) & 0xff) && (report[7] >> 8) & 0xff
                && report[2] & 0xff && report[3] & 0xff && report[4] & 0xff)
                return 0xe1;
            step = 2;
            return 0xe3;
        default:
            if ((report[7] >> 16) & 0xff)
                return 0xe4;
            step = 1;
            return 0xe0;
        }
    case 0x7f:
        // Dodizu2: a0 a hand dealt, then a1 (the player, seat 0) or a2
        // (a computer) for the seat in report word 1 while the hand is
        // on (word 6 byte 1) and each seat has cards (words 2-4), a3
        // its end; out (word 6 byte 2) -> a4 its end and quit
        switch (step)
        {
        case 0:
            step = 1;
            return 0xa0;
        case 1:
            if (!((report[6] >> 16) & 0xff) && (report[6] >> 8) & 0xff
                && report[2] & 0xff && report[3] & 0xff && report[4] & 0xff)
                return report[1] ? 0xa2 : 0xa1;
            step = 2;
            return 0xa3;
        default:
            if ((report[6] >> 16) & 0xff)
                return 0xa4;
            step = 1;
            return 0xa0;
        }
    case 0x85:
        // Boxxi: 00 its set (cont flags), 02 its stage set, 03 played,
        // 04 its end (continue prompt on time up), 05 the game asked
        // whether it goes on (report word 3), 01 whether the stage is
        // played again (word 3: 1 continued, 0 cleared: the board's
        // stage, word 0, up), 06 its end, 07 quit
        switch (step++)
        {
        case 0:
            return 0x00;
        case 1:
            return 0x02;
        case 2:
            return 0x03;
        case 3:
            return 0x04;
        case 4:
            return 0x05;
        case 5:
            if (!(report[3] & 0xff))
            {
                step = 7;
                return 0x06;
            }
            return 0x01;
        case 6:
            if (!(report[3] & 0xff))
                report[0]++;
            step = 2;
            return 0x02;
        default:
            return 0x07;
        }
    case 0x63:
        // food2: f0 its stage set, f3 its score shown, then f1 a frame
        // (waits a touch) and f2 the touch played, until the game is over
        // (report word 3 byte 0: time out not bought back, or quit), f4
        // its bonus, f6 game over, f5 its end (frees, score), f7 done
        switch (step)
        {
        case 0:
            step = 1;
            return 0xf0;
        case 1:
            step = 2;
            return 0xf3;
        case 2:
            step = 3;
            return 0xf1;
        case 3:
            step = 4;
            return 0xf2;
        case 4:
            step = report[3] & 0xff ? 5 : 3;
            return report[3] & 0xff ? 0xf4 : 0xf1;
        case 5:
            step = 6;
            return 0xf6;
        case 6:
            step = 7;
            return 0xf5;
        default:
            return 0xf7;
        }
    case 0x62:
        // 斗地主: e0 a deal, then each turn e1 the player's (seat 0) or
        // e2 a computer's (report word 1 whose turn); a hand out (words
        // 2-4 the seats' card counts, word 5 the winner's seat, the board's:
        // the game takes it back before e3; word 0 the round, the board's) ends the
        // round with e3 its score, then e0 again; e4 when the game quit
        // or ran out of time (word 9 byte 2)
        if (step == 0)
        {
            step = 1;
            return 0xe0;
        }
        if ((report[9] >> 16) & 0xff)
            return 0xe4;
        if (step == 2)
        {
            step = 1;
            return 0xe0;
        }
        if (report[5] != 0xffffffff || !(report[2] & 0xff) ||
            !(report[3] & 0xff) || !(report[4] & 0xff))
        {
            for (int i = 0; i < 3; i++)
                if (!(report[2 + i] & 0xff))
                    report[5] = (uint32_t)i;
            report[0]++;
            step = 2;
            return 0xe3;
        }
        return report[1] ? 0xe2 : 0xe1;
    case 0x5b:
        // 麻将: 10 the game set, 11 a hand dealt, then 12 a tile drawn,
        // 13 its discard, 14 the others' claims; report word 5 the next
        // move (1/3 a draw, 2 a discard), word 4 the hand's result
        // (winner+1, -1 drawn out); 15 the hand's end, then 11 again
        // unless word 3 byte 3 (game over: broke or quit), 17 its end
        switch (step)
        {
        case 0:
            step = 0x10;
            return 0x10;
        case 0x10:
            step = 0x11;
            return 0x11;
        case 0x15:
            step = (report[3] >> 24) & 0xff ? 0x17 : 0x11;
            return step;
        }
        if (report[4])
            step = 0x15;
        else if (step == 0x13 && report[5] == 2)
            step = 0x14;
        else if (report[5] == 2)
            step = 0x13;
        else if (report[5] == 8)
            step = 0x15;
        else
            step = 0x12;
        return step;
    case 0x69:
        // 蜘蛛纸牌: 50 its stage set (report word 0 the stage, the
        // board's: up for the next), 51 played until cleared (word 4 byte 0) or over
        // (word 4 byte 1: out of time, under the stage's score, quit), 53
        // its moves' list freed, then 50 again or 54 its end, 55 done
        switch (step++)
        {
        case 0:
            return 0x50;
        case 1:
            return 0x51;
        case 2:
            return 0x53;
        case 3:
            if ((report[4] >> 8) & 0xff)
                return 0x54;
            report[0]++;
            step = 1;
            return 0x50;
        default:
            return 0x55;
        }
    case 0x5c:
        // 锄大地: frame by frame: 20 the touch read, 21 the game's step,
        // 22 its cards moved, 23 its effects, 24 a frame shown; 25 when
        // the game is over (report word 5 byte 0)
        if (report[5] & 0xff)
            return 0x25;
        step = step % 5 + 1;
        return 0x1f + step;
    case 0x80:
        // 找茬: the game names its next flow in report word 1 (5 first
        // play, 0 playing, 1 time up, 3 continue, 8 passed, 2 next stage,
        // 6 all done, 4/7 game over), the board sends b0 + it; word 2 byte
        // 0 once over or all done: bb its end
        if (report[2] & 0xff)
            return 0xbb;
        return report[1] <= 8 ? 0xb0 + report[1] : 0xb0;
    case 0x70:
        // 暗棋: c0 a stage set, c1 a move (the player's, or the
        // computer's when its side is to move) until report word 6 byte 0
        // is no more 2 (the stage decided), c5 its score; word 6 byte 2
        // (lost or quit): c6 its end, else c0 again
        if (step == 0)
        {
            step = 1;
            return 0xc0;
        }
        if ((report[6] >> 16) & 0xff)
            return 0xc6;
        if (step == 2)
        {
            step = 1;
            return 0xc0;
        }
        if ((report[6] & 0xff) != 2)
        {
            step = 2;
            return 0xc5;
        }
        return 0xc1;
    case 0x68:
        // zoo: 40 its stage set, 41 played, 42 its end, 43 the game asked
        // whether it goes on (report word 1: 1 unless over or quit), then
        // 40 again or 44 its end (frees), 45 done
        switch (step++)
        {
        case 0:
            return 0x40;
        case 1:
            return 0x41;
        case 2:
            return 0x42;
        case 3:
            return 0x43;
        case 4:
            if (report[1] & 0xff)
            {
                step = 1;
                return 0x40;
            }
            return 0x44;
        default:
            return 0x45;
        }
    // --- IQnet's (iqnetGames) ---
    case IQNET(0x6b):
        // 71 one frame of the game until it is over (report word 3
        // byte 0) or quit (report word 0, the state: 0x29), then 72 its
        // teardown, 73 its end
        if (step == 0)
        {
            if (!(report[3] & 0xff) && report[0] != 0x29)
                return 0x71;
            step = 1;
            return 0x72;
        }
        return 0x73;
    case IQNET(0x72):
        // taketwo: e0 its stage set, e1 played (its continue inside),
        // e2 its tally, e3 its end; the stage is the board's (report
        // word 0, the game never steps it: 20 stages, 20 = all clear,
        // the ending shown after the game's end), the game over in
        // report word 4 byte 1, quit in report word 1 (state 0x29)
        switch (step++)
        {
        case 0:
            return 0xe0;
        case 1:
            return 0xe1;
        case 2:
            return 0xe2;
        default:
            if ((report[4] >> 8 & 0xff) || report[1] == 0x29)
                return 0xe3;
            step = 1;
            if (++report[0] >= 20)
                return 0xe3;
            return 0xe0;
        }
    case IQNET(0x7d):
        // thirteen: 80 its whole game (its hands run by the game, up
        // to 12), 82 its end, 83 quit (81, one idle frame, unused); the
        // game sends a random report word 0 and exits unless the board
        // answers 0x2a there
        report[0] = 0x2a;
        switch (step++)
        {
        case 0:
            return 0x80;
        case 1:
            return 0x82;
        default:
            return 0x83;
        }
    case IQNET(0x83):
        // Dodizu (IQnet, also DZ2Net_ and ShortDZ2Net_): e0 a hand dealt
        // (hand: report word 0, the board's, 0-11; the game sets it to -1
        // after its continue prompt), e1 a turn (the game hands it to the
        // computer when not the player's seat) while the hand is on (word 7
        // byte 1) and each seat has cards (words 2-4), e3 its end (after the
        // last hand the final scores and the continue prompt); out (word 7
        // byte 2, or the quit key 0x29 in word 6) -> e4 its end and quit
        switch (step)
        {
        case 0:
            report[0] = 0;
            step = 1;
            return 0xe0;
        case 1:
            if (!((report[7] >> 16) & 0xff) && report[6] != 0x29 && (report[7] >> 8) & 0xff
                && report[2] & 0xff && report[3] & 0xff && report[4] & 0xff)
                return 0xe1;
            step = 2;
            return 0xe3;
        default:
            if ((report[7] >> 16) & 0xff || report[6] == 0x29)
                return 0xe4;
            report[0]++;
            step = 1;
            return 0xe0;
        }
    case IQNET(0x86):
        // Treasure2: 10 a round set (stage: report word 1, the board's,
        // 0-5; the game takes it back one itself in its bonus rounds), 11
        // the round played (until cleared or out), 12 its end; out (report
        // word 4 byte 1: exit or continue refused, or the quit key 0x29 in
        // word 2) or the 6 stages done (word 1 = 6: the all-clear banner)
        // -> 14 its end
        switch (step)
        {
        case 0:
            report[1] = 0;
            step = 1;
            return 0x10;
        case 1:
            step = 2;
            return 0x11;
        case 2:
            step = 3;
            return 0x12;
        default:
            if ((report[4] >> 8) & 0xff || report[2] == 0x29 || ++report[1] >= 6)
                return 0x14;
            step = 1;
            return 0x10;
        }
    case IQNET(0x8b):
        // Connect: 60 a stage set (stage: report word 1, the board's, of
        // report word 2, the board's count, 12; after stages 1, 4 and 7 the
        // game plays a bonus and moves it on one itself), 61 played (until
        // clear, or out: exit or continue refused), 62 its end, 64 asks
        // whether it goes on (report word 4 byte 1), the next stage; 63 its
        // end (the all-clear banner when stage 11 was played)
        switch (step)
        {
        case 0:
            report[1] = 0;
            report[2] = 12;
            step = 1;
            return 0x60;
        case 1:
            step = 2;
            return 0x61;
        case 2:
            step = 3;
            return 0x62;
        case 3:
            step = 4;
            return 0x64;
        default:
            if ((report[4] >> 8) & 0xff && (int)report[1] < 11)
            {
                report[1]++;
                step = 1;
                return 0x60;
            }
            return 0x63;
        }
    case IQNET(0x87):
        // PhotoPop: 20 asks whether it goes on (report word 3: 1 unless
        // the system left, state word 2 == 0x29), 21 the round set (round:
        // report word 1, the board's, 10 rounds), 22 played (all found or
        // time up), 23 its end (round 4 plays its bonus), then 20 again: the
        // next round or 24 its end (Ending after the 10th)
        switch (step)
        {
        case 0:
            report[1] = 0;
            step = 1;
            return 0x20;
        case 1:
            step = 2;
            return 0x21;
        case 2:
            step = 3;
            return 0x22;
        case 3:
            step = 4;
            return 0x23;
        case 4:
            step = 5;
            return 0x20;
        default:
            if (report[3] & 0xff && report[2] != 0x29 && report[1] < 9)
            {
                report[1]++;
                step = 2;
                return 0x21;
            }
            return 0x24;
        }
    case IQNET(0x88):
        // FlyingFish: 30 its stage set (the game's stage, report word 0,
        // 5 stages), 31 played, 32 its end (next stage, ending after the
        // 5th, or game over on time out), 33 asks whether it goes on
        // (report word 2: not over, not left, under 5 stages), 34 its end
        switch (step++)
        {
        case 0:
            return 0x30;
        case 1:
            return 0x31;
        case 2:
            return 0x32;
        case 3:
            return 0x33;
        default:
            step = report[2] & 0xff ? 1 : 0;
            return report[2] & 0xff ? 0x30 : 0x34;
        }
    case IQNET(0x89):
        // Outlaw: 40 its scene reset, 41 its stage set (the game's stage),
        // 42 its intro (playing), 43 the stage played (a lost one asks
        // for a continue); report word 0: 0 goes on (next stage or the
        // same one continued), 2 over (lost, quit or all 6 stages clear):
        // 44 its end
        switch (step)
        {
        case 0:
            step = 1;
            return 0x40;
        case 1:
            step = 2;
            return 0x41;
        case 2:
            step = 3;
            return 0x42;
        case 3:
            step = 4;
            return 0x43;
        default:
            if (report[0] == 0 && report[1] != 0x29 && !(report[5] & 0xff))
            {
                step = 1;
                return 0x40;
            }
            return 0x44;
        }
    case IQNET(0x8c):
        // Dice War: 70 its opening, 71 the player's colour (stage 1), 72
        // the stage set (next after a win, the same after a loss), 73 the
        // stage played, 74 its end (all clear after stage 5), 75 asks
        // whether it goes on (report word 6: result, word 5, not 6), then
        // 72 again or 76 its end
        switch (step)
        {
        case 0:
            step = 1;
            return 0x70;
        case 1:
            step = 2;
            return 0x71;
        case 2:
            step = 3;
            return 0x72;
        case 3:
            step = 4;
            return 0x73;
        case 4:
            step = 5;
            return 0x74;
        case 5:
            step = 6;
            return 0x75;
        default:
            if (report[6] & 0xff && report[1] != 0x29)
            {
                step = 3;
                return 0x72;
            }
            return 0x76;
        }
    case IQNET(0x8d):
        // Tower: 80 the round set (the game's round, report word 0, 3
        // rounds), 81 played, 82 its end (next round unless failed), 83
        // asks whether it goes on (report word 4 byte 1: not failed, not
        // left, under 3 rounds), then 80 again or 84 its end
        switch (step++)
        {
        case 0:
            return 0x80;
        case 1:
            return 0x81;
        case 2:
            return 0x82;
        case 3:
            return 0x83;
        default:
            step = report[4] >> 8 & 0xff ? 1 : 0;
            return report[4] >> 8 & 0xff ? 0x80 : 0x84;
        }
    case IQNET(0x8e):
        // RunFast: 90 a hand dealt (round: report word 1, the board's, 10
        // rounds), then 91 the player's move (seat 0) or 92 a computer's
        // for the seat in report word 3, while every seat has cards
        // (words 4-6) and no winner (word 7, -1 while on); 93 the hand's
        // end and score, then 90 again; game over or quit (word 10 byte 1,
        // or state word 2 == 0x29) or after the 10th: 94 its end
        if (step == 0)
        {
            report[1] = 0;
            step = 1;
            return 0x90;
        }
        if ((report[10] >> 8 & 0xff) || report[2] == 0x29)
            return 0x94;
        if (step == 2)
        {
            if (report[1] >= 9)
                return 0x94;
            report[1]++;
            step = 1;
            return 0x90;
        }
        if (report[7] != 0xffffffff || !(report[4] & 0xff) || !(report[5] & 0xff) || !(report[6] & 0xff))
        {
            step = 2;
            return 0x93;
        }
        return report[3] ? 0x92 : 0x91;
    case IQNET(0x90): // EightBall, Pool
        // GamePool: b1 the VS screen of the opponent in report word 2 (the
        // board's, 0..4), b2 the match against it played (continue screen
        // inside), b0 asks whether it goes on (report word 4: 1 while not
        // out), the next opponent; b4 its end (out, or the 5th opponent beaten)
        switch (step++)
        {
        case 0:
            report[2] = 0;
            return 0xb1;
        case 1:
            return 0xb2;
        case 2:
            return 0xb0;
        default:
            if (report[4] & 0xff && report[2] < 4)
            {
                report[2]++;
                step = 1;
                return 0xb1;
            }
            return 0xb4;
        }
    case IQNET_NINEBALL:
        // GamePool (nine ball): b1 the VS screen, b2 the whole ladder played
        // (its opponents, continue screen and final result inside), b0 asks
        // whether it goes on (report word 4, not needed), b4 its end
        switch (step++)
        {
        case 0:
            report[2] = 0;
            return 0xb1;
        case 1:
            return 0xb2;
        case 2:
            return 0xb0;
        default:
            return 0xb4;
        }
    case IQNET(0x8f):
        // GameBig2: a0 the round dealt (round: report word 3, the board's, of
        // report word 2, 10), a4 asks whether the round goes on (report word
        // 7: 0 once a seat has no card left, its winner kept), the seat in
        // report word 4 plays and passes the turn (a1 the player, seat 0, a2
        // the CPU), a5 asks whether the player is still in (report word 7);
        // a3 the round's result, a5, the next round or a6 its end
        switch (step)
        {
        case 0:
            report[3] = 0;
            step = 1;
            return 0xa0;
        case 1:
            step = 2;
            return 0xa4;
        case 2:
            if (report[7] & 0xff)
            {
                step = 3;
                return report[4] == 0 ? 0xa1 : 0xa2;
            }
            step = 5;
            return 0xa3;
        case 3:
            step = 4;
            return 0xa5;
        case 4:
            if (report[7] & 0xff)
            {
                step = 1;
                return 0xa4;
            }
            step = 7;
            return 0xa6;
        case 5:
            step = 6;
            return 0xa5;
        case 6:
            if (report[7] & 0xff && report[3] + 1 < (report[2] ? report[2] : 10))
            {
                report[3]++;
                step = 1;
                return 0xa0;
            }
            step = 7;
            return 0xa6;
        default:
            return 0xa6;
        }
    case IQNET(0x91): // StandardMJ, Food3, FonSensa, Answer
        // c1 the stage (hand, dish, round) set, c2 played, c3 its end, c0
        // asks whether it goes on (report word 1: 1 while the player is in;
        // the game ends it itself: continue refused, credit, its stage
        // count), the next stage; c4 its end
        switch (step++)
        {
        case 0:
            return 0xc1;
        case 1:
            return 0xc2;
        case 2:
            return 0xc3;
        case 3:
            return 0xc0;
        default:
            step = report[1] & 0xff ? 1 : 0;
            return report[1] & 0xff ? 0xc1 : 0xc4;
        }
    case IQNET(0x6d):
        // 升级: 90 the deal, then 91 (seat 0, the player; report word 0
        // the turn) or 92 (the others) and 93 the turn passed, until the
        // hands are out (word 3, a count byte each) or it is over (word 6,
        // or the quit mode 0x29 in word 2); 94 the hand's result; 90 again
        // while no team reached level 0xe (word 1, the game's own end), else 95
        {
            int over = report[6] & 0xff || report[2] == 0x29;

            switch (step)
            {
            case 0:
                step = 1;
                return 0x90;
            case 1:
                if (over)
                {
                    step = 3;
                    return 0x94;
                }
                step = 2;
                return report[0] == 0 ? 0x91 : 0x92;
            case 2:
                step = report[3] == 0 || over ? 4 : 1;
                return 0x93;
            case 4:
                step = 3;
                return 0x94;
            case 3:
                if (!over && report[1] < 0xe)
                {
                    step = 1;
                    return 0x90;
                }
                step = 5;
                return 0x95;
            default:
                return 0x95;
            }
        }
    case IQNET(0x6a):
        // ShangHai: 60 a stage set (the board clears its "over" byte, report
        // byte 0x14, word 5's low one; 60 itself sets out past stage 10),
        // then 61 its step and 62 its frame until that byte is set or the
        // game is out (byte 0x15, or the quit mode 0x29 in word 0); 63 its
        // result (the stage goes up when cleared, word 3); 60 again while
        // not out and under 11, else 64 its ending (total or game over),
        // 65 its teardown, 66 its end
        {
            int over = (report[5] >> 8 & 0xff) || report[0] == 0x29;

            switch (step)
            {
            case 0:
                step = 1;
                report[5] &= ~0xffu;
                return 0x60;
            case 1:
                if (over || report[5] & 0xff)
                {
                    step = 3;
                    return 0x63;
                }
                step = 2;
                return 0x61;
            case 2:
                step = 1;
                return 0x62;
            case 3:
                if (!over && report[3] <= 10)
                {
                    step = 1;
                    report[5] &= ~0xffu;
                    return 0x60;
                }
                step = 4;
                return 0x64;
            case 4:
                step = 5;
                return 0x65;
            default:
                return 0x66;
            }
        }
    case IQNET(0x70):
        // 暗棋: c0 a stage set, then for the side to move (report word 6
        // byte 1, the board passes it after each move) c1 (the player's,
        // word 4's side) or c2 (the computer's) until word 6 byte 0 is no
        // more 2 (the stage decided) or word 5 (an end reason) is set; c5
        // its score; word 6 byte 2 (lost or quit) or the quit mode (0x29,
        // word 0): c6 its end, else c0 again
        if (step == 0)
        {
            step = 1;
            return 0xc0;
        }
        if ((report[6] >> 16) & 0xff || report[0] == 0x29)
            return 0xc6;
        if (step == 2)
        {
            step = 1;
            return 0xc0;
        }
        if (step == 3)
            report[6] ^= 0x100; // (the move made: the other side's turn)
        if ((report[6] & 0xff) != 2 || report[5])
        {
            step = 2;
            return 0xc5;
        }
        step = 3;
        return ((report[6] >> 8) & 0xff) == report[4] ? 0xc1 : 0xc2;
    case IQNET(0x85):
        // Boxxi: 00 its set (cont flags; the board's stage, word 0, to 0),
        // 02 its stage set, 03 played, 04 its end (continue prompt on
        // time up, all clear after stage 7), 05 the game asked whether it
        // goes on (report word 3), 01 whether the stage is played again
        // (word 3: 1 continued, 0 cleared: the board's stage up), 06 its
        // end, 07 quit
        switch (step++)
        {
        case 0:
            report[0] = 0;
            return 0x00;
        case 1:
            return 0x02;
        case 2:
            return 0x03;
        case 3:
            return 0x04;
        case 4:
            return 0x05;
        case 5:
            if (!(report[3] & 0xff))
            {
                step = 7;
                return 0x06;
            }
            return 0x01;
        case 6:
            if (!(report[3] & 0xff))
                report[0]++;
            step = 2;
            return 0x02;
        default:
            return 0x07;
        }
    default:
        return NO_COMMAND;
    }
}

static void gameWork(const uint32_t *request, uint32_t *out, size_t words)
{
    static uint32_t report[0x108];
    if (words < 7)
        return;
    // (the report as the game sent it, zeros past its end)
    memset(report, 0, sizeof(report));
    memcpy(report, request + 7, (words - 7 < 0x108 ? words - 7 : 0x108) * 4);
    uint32_t command = gameCommand(report);
    if (command == NO_COMMAND)
    {
        fprintf(stderr, "IGS IQ2008: game %02x: no command known (step %d)\n", game, step);
        return;
    }
    if (getenv("IGS_IQ2008_TRACE"))
        printf("IGS IQ2008: game %02x step %d: command %02x (report %08x %08x %08x %08x %08x %08x)\n", game, step,
               command, report[0], report[1], report[2], report[3], report[4], report[5]);
    out[3] = 1;
    out[4] = command;
    out[5] = 0;
    // (the report sent back, with what the board changed in it)
    memcpy(out + 7, report, (words - 7 < 0x108 ? words - 7 : 0x108) * 4);
}

void igsIq2008Request(const uint32_t *request, size_t size, uint8_t *reply, size_t replySize)
{
    static uint8_t seen[4][256][32];
    uint32_t kind = size >= 4 ? request[0] : 0, service = size >= 8 ? request[1] : 0, op = size >= 12 ? request[2] : 0;
    uint32_t *out = (uint32_t *)reply;
    size_t words = (size < replySize ? size : replySize) / 4;

    memset(reply, 0, replySize);
    memcpy(reply, request, (words < 3 ? words : 3) * 4);
    if (kind == 0x3fb && words >= 8)
        switch (service)
        {
        case 0x21:
            timerService(request, out, words);
            break;
        case 0x27:
            settingsService(request, out, words * 4);
            break;
        case 0x28:
            // its language (word 3): 0 traditional, 1 simplified (the
            // dump's own files, *_gb, sui), 2 English
            out[3] = 1;
            break;
        case 0x29:
            // its region (word 3, the game's table: 0 Taiwan, 1 China,
            // M408 CNC)
            out[3] = 1;
            break;
        case 0x22:
            // a viewport taken (op 3: word 3 1, the game's slot in use; its
            // ViewportSet wants 1)
            if (op == 3)
                out[3] = 1;
            break;
        case 0x30:
            // a value kept (op 3, from word 5) and read back (op 4, word 3)
            {
                static uint32_t kept;
                if (op == 3)
                    kept = request[5];
                else if (op == 4)
                    out[3] = kept;
            }
            break;
        case 0x26:
            // its switches (op 2: word 3, word 5 the coins put in)
            if (op == 2)
            {
                uint32_t mask;
                int coins;
                igsA27Iq2008Inputs(&mask, &coins);
                out[3] = mask;
                out[5] = (uint32_t)coins;
            }
            break;
        case 0x2c:
            if (request[5] == 1 && words >= 20)
                for (int i = 0; i < 12; i++)
                    out[8 + i] = request[8 + 11 - i];
            break;
        case 0x2f:
            // (the game's defaults: 1s; bytes 0x5c to 0x66 and its 60
            // switches from 0x67)
            if (words * 4 >= 0x67 + 60)
            {
                reply[0x5c] = reply[0x5d] = 1;
                memset(reply + 0x67, 1, 60);
            }
            break;
        default:
            break;
        }
    if (kind == 1)
    {
        gameWork(request, out, words);
        op = 0;
    }
    int k = kind == 0x3fb ? 0 : kind == 1 ? 1 : 2;
    if (getenv("IGS_IQ2008_TRACE") || !seen[k][service & 0xff][op & 0x1f])
    {
        seen[k][service & 0xff][op & 0x1f] = 1;
        printf("IGS IQ2008: request %x service %02x op %x (%zu bytes):", kind, service, op, size);
        for (size_t i = 3; i < 12 && i * 4 < size; i++)
            printf(" %08x", request[i]);
        printf("\n");
    }
}
