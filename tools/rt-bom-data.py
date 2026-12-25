#!/usr/bin/env python3
"""Barrel of Monkeys' data/prod, rebuilt as plain files.

The game's data/prod (564 files: shaders, struct headers, layouts, texts,
adjustment and audit definitions) is encrypted with keys from its dongle,
whose answers are not recorded. The files come from elsewhere:

- 278 have a plain copy on the same disk, in data/ itself;
- the 281 shader files and the two core_* headers come from Big Buck HD Wild
  v08.29, the same engine, whose dongle answers are recorded (hasp/): 260 of
  the shader files have the same encrypted size in both games, the others
  are Wild's later revision;
- the three headers of the game's own structs (game_*, rdm_*) are written
  here, from the game's code and its data files.

Both games encrypt a file the same way: a u32 size and zlib stream,
AES-256-CBC, key = kdf(s512, "/pm/<path>", 32), iv = kdf(s256, "/pm/<path>",
16), s512 and s256 the two secrets the dongle decrypts at startup.

usage: rt-bom-data.py <Barrel of Monkeys' game dir> <HD Wild's game dir>
(HD Wild's needs hasp/ and g5/bbhd/bbhd_data/common/prod/{shaders,headers}.)
"""
import os
import shutil
import sys
import zlib

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

WILD_PROD = 'g5/bbhd/bbhd_data/common/prod'

GAME_RTDT = '''// Barrel of Monkeys' data structs, from its code (rt-bom-data.py).
#ifndef GAMERTDTDATATYPES_H
#define GAMERTDTDATATYPES_H

#pragma pack(4)

#define MAX_NAME_LEN 64
#define MAX_TRIG_LEN 32
#define MAX_ATTRACT_SCENES 32

typedef struct AttractPageInfo
{
	int type;
	int time;
	int transition_out;
	int peel_out;
	int is_coin_page;
	int is_coin_page_eligible;
	int show_moneyin;
	int unused;
	char scene_name[MAX_NAME_LEN];
	char loadadd_name[MAX_TRIG_LEN];
	char loadadd_cam[MAX_TRIG_LEN];
	int loadadd_camnum;
	char poststart_trig[MAX_TRIG_LEN];
	char poststart_waitfor_trig[MAX_TRIG_LEN];
	RTDataSmallString scene_list[MAX_ATTRACT_SCENES];
	int scene_order[MAX_ATTRACT_SCENES];
	int current_scene;
	int num_scenes;
	int randomize_list;
} AttractPageInfo;

typedef struct MonkParams
{
	char name[32];
	float gravity;
	float monkmass;
	float damping;
	float smoothing;
	float push;
	float centerpush;
	float velmult;
	float minvel;
	int iterations;
	float speed;
	float hookspeed;
} MonkParams;

typedef struct EscrowAudit
{
	float kitty;
	float compkitty;
	int kitty500;
	int numTurns;
} EscrowAudit;

typedef struct LastMonkHistAudit
{
	int numTries;
	int tries[500];
} LastMonkHistAudit;

typedef struct PlayTimeEntry
{
	int seconds;
	int games;
} PlayTimeEntry;

typedef struct GamePlayTimeAudit
{
	PlayTimeEntry entry[16];
} GamePlayTimeAudit;

typedef struct GameplayGeneralAudit
{
	int Starts;
%s} GameplayGeneralAudit;

#endif
''' % ''.join('\tint Monkey%dTries;\n\tint Monkey%dHooks;\n' % (i, i) for i in range(1, 11))

RDM_RTDT = '''// The redemption audits, their layouts from the code that fills them
// (0x8066000-0x8066910): a struct too short here is a heap overflow in the
// game, which allocates what this file declares (rt-bom-data.py).
#ifndef RDMRTDTDATATYPES_H
#define RDMRTDTDATATYPES_H

#pragma pack(4)

typedef struct rdmTicketAudit_T
{
	int ticketsAwarded;
	int ticketsOwed;
	int ticketsAwarded2;
	int ticketsOwed2;
} rdmTicketAudit_T;

typedef struct rdmHistAudit_T
{
	int totGames;
	float percentPaidOut;
	float lastPercentPaidOut;
	int totTixPaidOut;
	int totPoints;
	float totTicketValue;
	float totPlayCost;
} rdmHistAudit_T;

typedef struct rdmRecentGame
{
	int valid;
	int tickets;
	int points;
	int category;
	int score;
	float ticketValue;
	float playCost;
} rdmRecentGame;

typedef struct rdmRecentHistAudit_T
{
	int gameNum;
	float percentPaidOut;
	float lastPercentPaidOut;
	rdmRecentGame games[500];
} rdmRecentHistAudit_T;

#endif
'''


def struct(name, *fields):
    return 'typedef struct %s\n{\n%s} %s;\n\n' % (name, ''.join('\t%s;\n' % f for f in fields), name)


def labels(*names):
    return ['char e_s_%s[GSDT_STRING_SIZE]' % n for n in names]


def ints(prefix, count):
    return ['int %s%d' % (prefix, i) for i in range(count)]


GAME_SM = '''// Barrel of Monkeys' program command parameters, from its command table and
// handlers (rt-bom-data.py).
#ifndef GAMESTATEMACHINESDATATYPES_H
#define GAMESTATEMACHINESDATATYPES_H

#pragma pack(4)

#define GSDT_STRING_SIZE 64

''' + struct('SM_ShotRep_Params', 'int e_n_dotNum') \
    + struct('SM_GameCommon_Params', 'SM_Common_Params common', 'SM_ShotRep_Params ShotRep') \
    + struct('SM_ConfItem_Params', *labels('ConfigItem')) \
    + struct('SM_GameSnd_Params', *labels('Name'), 'float e_n_Vol', 'int e_cb_Loop', 'int e_cbg_High',
             'int e_cbg_Med', 'int e_cbg_Low', 'int e_cb_Game', 'int e_cb_Attract', 'int e_cb_Tune',
             'int e_cb_AttachToPrime') \
    + struct('SM_GameSndDuckChannel_Params', 'int e_cb_Game', 'int e_cb_Attract', 'int e_cb_Tune',
             'float e_n_newVolume', 'int e_n_msBlendTime') \
    + struct('SM_TimerWatch_Params', 'int e_n_Time', 'int e_cb_Color', 'float e_n_rgb[3]', 'int e_cb_Scale',
             'float e_n_ScaleUp', 'float e_n_ScaleSpeed', 'int e_cb_AlertTrigger', *labels('Trigger'),
             'float i_n_start_rgb[3]', 'float i_n_ScaleBase[3]', 'uns32 i_n_prevTime') \
    + struct('SM_MonkeyNum_Params', 'int e_n_num') \
    + struct('SM_CenterWatch_Params', *labels('Trigger')) \
    + struct('SM_BlendToChain_Params', 'int e_n_frame', 'int e_n_frames', 'int e_cb_xOnly') \
    + struct('SM_BrScoreDigitsLabel_Params', *labels('Label1', 'Label2', 'Label3', 'Label4', 'LabelCapped')) \
    + struct('SM_Screen_Params', 'int e_n_left', 'int e_n_right', 'int e_n_top', 'int e_n_bottom', *labels('Label')) \
    + struct('SM_BrAtBGLabel_Params', *labels('Label1', 'Label2', 'Label3')) \
    + struct('SM_Restart_Params', *labels('Label'), 'int e_cb_flag') \
    + struct('SM_AtOverlay_Params', *labels('Label1', 'Label2', 'Label3', 'Label4')) \
    + struct('SM_AtSign_Params', *labels('Label1', 'Label2', 'Label3')) \
    + struct('SM_BrOnCountryCode_Params', *labels('LabelSpanish', 'LabelDefault', 'LabelChinese')) \
    + struct('SM_TopperLights_Params', *ints('e_cb_light', 9)) \
    + struct('SM_MarqueeLights_Params', *ints('e_cb_light', 15)) \
    + struct('SM_CabLights_Params', *ints('e_cb_light', 8)) \
    + struct('SM_RGB_TMldg_Params', 'float e_n_rgb[3]') \
    + '#endif\n'


def kdf(secret, name, size):
    """The games' key derivation (Big Buck Safari's, rt-bbs-data.py)."""
    a, b = secret, name
    ia = (len(b) + size) % len(a)
    ib = (len(a) + size) % len(b)
    out = bytearray(size)
    for k in range(size):
        out[k] = b[ib] ^ a[ia]
        ia = (ia + b[ib] + k + size) % len(a)
        ib = (ib + a[ia] + k + size) % len(b)
    return bytes(out)


def secrets(hasp):
    found = {}
    for f in os.listdir(hasp):
        if len(f) == 32:
            with open(os.path.join(hasp, f), 'rb') as h:
                data = h.read()
            found[len(data)] = data
    return found[512], found[256]


def decrypt(root, path, s512, s256):
    name = ('/pm/' + path).encode()
    with open(os.path.join(root, path), 'rb') as f:
        data = f.read()
    plain = Cipher(algorithms.AES(kdf(s512, name, 32)), modes.CBC(kdf(s256, name, 16))).decryptor().update(data)
    text = zlib.decompressobj().decompress(plain)
    assert int.from_bytes(text[:4], 'little') == len(text) - 4, path
    return text[4:]


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    bom, wild = sys.argv[1:]
    s512, s256 = secrets(os.path.join(wild, 'hasp'))
    data = os.path.join(bom, 'g6', 'bom', 'data')
    prod = os.path.join(data, 'prod')
    own = {'headers/game_rtdt_datatypes.h': GAME_RTDT, 'headers/rdm_rtdt_datatypes.h': RDM_RTDT,
           'headers/game_statemachine_datatypes.h': GAME_SM}
    count = {'own': 0, 'copy': 0, 'wild': 0}

    for d, _, files in os.walk(prod):
        for f in files:
            path = os.path.join(d, f)
            rel = os.path.relpath(path, prod)
            if rel in own:
                with open(path, 'w', newline='\n') as o:
                    o.write(own[rel])
                count['own'] += 1
            elif os.path.exists(os.path.join(data, rel)):
                shutil.copyfile(os.path.join(data, rel), path)
                count['copy'] += 1
            else:
                text = decrypt(wild, '%s/%s' % (WILD_PROD, rel), s512, s256)
                with open(path, 'wb') as o:
                    o.write(text)
                count['wild'] += 1
    # The game does not create its save folders.
    for d, _, files in os.walk(os.path.join(data, 'adj')):
        rel = os.path.relpath(d, os.path.join(data, 'adj')).split(os.sep)
        if len(rel) == 3 and rel[1] == 'defs':
            os.makedirs(os.path.join(bom, 'g6', 'bom', 'pmuser', 'adj', 'save', rel[2]), exist_ok=True)
    os.makedirs(os.path.join(bom, 'g6', 'bom', 'pmuser', 'aud', 'save'), exist_ok=True)
    print(count)


if __name__ == '__main__':
    main()
