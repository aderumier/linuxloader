#!/usr/bin/env python3
"""Kung Fu Panda: Dojo Mojo's data/prod, rebuilt as plain files.

The game's data/prod (642 files) is encrypted with keys from its dongle,
whose answers are not recorded. The files come from elsewhere:

- its sister games (same engine and team, their dongle answers recorded in
  hasp/) carry most of them: 524 have a file of the same path and the same
  encrypted size, which is taken as the same file;
- the others are written here, from the game's code (struct headers, names of
  texts and adjustments) and its plain data (scenes, programs, art);
- what is left takes the sister games' nearest file: operator menu, and the
  English text for the languages no sister game has.

usage: rt-kfp-data.py <encrypted data/prod> <game dir> <sister game dir>...
(<encrypted data/prod> as dumped: its sizes are compared. Sister games by
preference: Pink Panther, Angry Birds, Ghostbusters, MotoGP, Walking Dead,
Big Buck Hunter Reloaded, Big Buck HD Wild; each needs hasp/ and data/prod.)
"""
import collections
import importlib.util
import os
import re
import sys

_spec = importlib.util.spec_from_file_location(
    'rtbomdata', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'rt-bom-data.py'))
bom = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(bom)
struct, labels, ints = bom.struct, bom.labels, bom.ints

LANGUAGES = ('english', 'spanish', 'portuguese', 'russian', 'turkish', 'arabic')

# --- struct headers -------------------------------------------------------
# The game allocates what these declare and uses its compiled offsets: a
# struct too short here is a heap overflow in the game.

GAME_RTDT = '''// Kung Fu Panda's data structs, from its code (rt-kfp-data.py).
#ifndef GAMERTDTDATATYPES_H
#define GAMERTDTDATATYPES_H

#define MAX_ATTRACT_SCENES 32
#define MAX_NAME_LEN 64
#define MAX_GAMEPLAYTIME_GAME_MODES 16

#pragma pack(4)

''' + struct('AttractPageInfo', 'int type', 'int time', 'int transition_out', 'int play_sound',
             'int is_coin_page', 'int is_coin_page_eligible', 'int show_moneyin', 'int skippable',
             'char scene_name[MAX_NAME_LEN]', 'char loadadd_name[32]', 'char loadadd_cam[32]',
             'int loadadd_camnum', 'RTDataSmallString scene_list[MAX_ATTRACT_SCENES]',
             'int scene_order[MAX_ATTRACT_SCENES]', 'int next_scene', 'int num_scenes',
             'int randomize_list') \
    + struct('GameScore', 'wchar_t Initials[32]', 'int score') \
    + struct('GameHighScores', 'GameScore scores[16]') \
    + struct('GamePlayTimeRecord', 'uns32 seconds', 'uns32 games') \
    + struct('GamePlayTimeAudit', 'GamePlayTimeRecord records[MAX_GAMEPLAYTIME_GAME_MODES]') \
    + struct('GameplayGeneralAudit', 'int Starts', 'int Replays',
             # per difficulty: rounds played, then won, hit... (0x8051ef7 on)
             'int r1df[5]', 'int r2df[5]', 'int brdf[5]', 'int windf[5]',
             'int dsdf[5]', 'int dhdf[5]', 'int psdf[5]', 'int phdf[5]',
             'int MaxDiff', 'int HGames', 'int HWins') \
    + struct('EscrowAudit', 'int kitty', 'int compkitty', 'int kitty500', 'int numTurns') \
    + struct('TgtHistoryAudit', *['int ' + w % h for w in (
             'targets%sTotal', 'blockers%s', 'targets%sLT', 'targets%sLB', 'targets%sBL', 'targets%sBR',
             'targets%sRB', 'targets%sRT', 'madProps%s', 'clocks%s') for h in ('Shown', 'Hit')]) \
    + '#pragma pack()\n\n#endif\n'

MODES = ['int e_cb_Intro', 'int e_cb_Fight1', 'int e_cb_Fight2', 'int e_cb_Bonus', 'int e_cb_Wait',
         'int e_cb_Rackup']
POSITIONS = ['int e_cb_LT', 'int e_cb_LB', 'int e_cb_BL', 'int e_cb_BR', 'int e_cb_RB', 'int e_cb_RT']

GAME_SM = '''// Kung Fu Panda's program command parameters, from its command table
// (0x8a4ca40) and handlers (rt-kfp-data.py).
#ifndef GAMESTATEMACHINESDATATYPES_H
#define GAMESTATEMACHINESDATATYPES_H

#pragma pack(4)

#define GSDT_STRING_SIZE 64

''' + struct('SM_GameCommon_Params', 'SM_Common_Params common', 'int state') \
    + struct('SM_Targets_Params', 'SM_Common_Params common', 'int tgtPos', 'int tgtType',
             'uns32 appearStartTime', 'uns32 appearMaxTime') \
    + struct('SM_ConfItem_Params', 'char e_s_ConfigItem[32]') \
    + struct('SM_GameSnd_Params', *labels('Name'), 'float e_n_Vol', 'int e_cb_Loop', 'int e_cbg_High',
             'int e_cbg_Med', 'int e_cbg_Low', *ints('e_cb_Channel', 4), 'int e_cb_AttachToPrime') \
    + struct('SM_GameSndDuckChannel_Params', *ints('e_cb_Channel', 4), 'float e_n_newVolume',
             'int e_n_msBlendTime') \
    + struct('SM_TgtAppearTime_Params', 'int e_n_Frames') \
    + struct('SM_WaitforTgts_Params', 'int e_n_Frame', 'int e_cb_ignoreCarcass') \
    + struct('SM_TargetRand_Params', *POSITIONS, 'int e_cb_Rand') \
    + struct('SM_BonusTarget_Params', *POSITIONS, 'int e_cb_Rand') \
    + struct('SM_TimerWatch_Params', 'int e_n_Time', 'int e_cb_Color', 'float e_n_rgb[3]', 'int e_cb_Scale',
             'float e_n_ScaleUp', 'float e_n_ScaleSpeed', 'int e_cb_AlertTrigger', *labels('Trigger'),
             'float i_n_start_rgb[3]', 'float i_n_ScaleBase[3]', 'int i_n_prevTime') \
    + struct('SM_XVelMult_Params', 'float e_n_XVelMult', 'int e_n_minStartSteps', 'int e_n_maxStartSteps') \
    + struct('SM_GameMode_Params', *MODES) \
    + struct('SM_GameModeBr_Params', *MODES, *labels('Label')) \
    + struct('SM_DiffBr_Params', *labels('EasyLabel', 'MedEasyLabel', 'MedLabel', 'MedHardLabel', 'HardLabel')) \
    + struct('SM_RGBThrob_Params', 'int e_n_loopFrames', 'float e_n_startR', 'float e_n_startG',
             'float e_n_startB', 'float e_n_endR', 'float e_n_endG', 'float e_n_endB') \
    + struct('SM_CabRGB_Params', 'float e_n_Red', 'float e_n_Green', 'float e_n_Blue') \
    + struct('SM_ButtonLights_Params', *ints('e_cb_Light', 12)) \
    + struct('SM_Restart_Params', *labels('Label'), 'int e_cb_charge') \
    + struct('SM_BodyPart_Params', 'int e_cb_LHand', 'int e_cb_LFoot', 'int e_cb_RFoot', 'int e_cb_RHand') \
    + struct('SM_BrOnNumHits_Params', *labels('Label'), 'int e_n_hitsForBranch') \
    + struct('SM_BonusPandaPush_Params', 'int e_n_tgtPos', *labels('Label')) \
    + struct('SM_BonusWaveNum_Params', 'int e_n_Num', *labels('Label')) \
    + struct('SM_AnimwatchDiff_Params', 'int e_n_Hard', 'int e_n_MedHard', 'int e_n_Med', 'int e_n_MedEasy',
             'int e_n_Easy') \
    + struct('SM_TgtDispRnd_Params', 'int e_n_lastIndex', 'RTDataSmallString labels[10]') \
    + struct('SM_TgtDispDiff_Params', *labels('HardLabel', 'MedLabel', 'EasyLabel')) \
    + struct('SM_AwardType_Params', *labels('TicketsTrigger', 'CouponsTrigger', 'PointsTrigger')) \
    + struct('SM_BGTrig_Params', *labels('DojoTrigger', 'ArenaTrigger')) \
    + struct('SM_BrOnBG_Params', *labels('DojoLabel', 'ArenaLabel')) \
    + '#pragma pack()\n\n#endif\n'

# --- adjustments ------------------------------------------------------------


def adj(name, default, low, high, step=1, divisor=0, currency=0, priority=0, hidden=None, lut=None, note=None):
    t = '# %s\n#\n' % name
    if note:
        t += '# NOTE: %s\n' % note
    t += '\n'
    for k, v in (('name', name), ('version', 0), ('online_reconcile', 1), ('default_value', default),
                 ('min', low), ('max', high), ('divisor', divisor), ('step_value', step), ('displayAsTime', 0),
                 ('displayAsDate', 0), ('displayAsCurrency', currency), ('displayAsPercentage', 0),
                 ('lookup_table', lut), ('displayPriority', priority), ('hidden', hidden)):
        if v is not None:
            t += '%-23s = %s\n' % (k, v)
    return t


STEP = 'step_value here is not pertinent, as the step value will be overridden by the coinBaseIncUnit adjustment'

# The goals the attract mode's recordings show: 25 targets, 34 and 37 dumplings.
ADJ = {
    'debug/lastSecond': adj('lastSecond', 1, 0, 1, priority=4, hidden=1, lut='lsOnOffLUT'),
    'gameplay/nj/setDifficulty': adj('setDifficulty', 5, 0, 10, priority=0, hidden=1, lut='setDifficultyLUT'),
    'gameplay/streakmeterround2': adj('streakmeterround2', 20, 1, 100, priority=4, hidden=1),
    'gameplay/streakmeterbonus': adj('streakmeterbonus', 25, 1, 100, priority=5, hidden=1),
    'gameplay/numdumplingsEasy': adj('numdumplingsEasy', 25, 1, 60, priority=6, hidden=1),
    'gameplay/numdumplingsMEasy': adj('numdumplingsMEasy', 28, 1, 60, priority=7, hidden=1),
    'gameplay/numdumplingsMed': adj('numdumplingsMed', 31, 1, 60, priority=8, hidden=1),
    'gameplay/numdumplingsMHard': adj('numdumplingsMHard', 34, 1, 60, priority=9, hidden=1),
    'gameplay/numdumplingsHard': adj('numdumplingsHard', 37, 1, 60, priority=10, hidden=1),
    'playerCost/arabic/gameCost': adj('gameCost', 100, 0, 2147483647, divisor=100, currency=1, priority=5, note=STEP),
    'playerCost/turkish/gameCost': adj('gameCost', 100, 0, 2147483647, divisor=100, currency=1, priority=5, note=STEP),
}

# --- attract pages ------------------------------------------------------------


def atpage(scene, time, transition=1, moneyin=1):
    return ('type = 2\nscene_name =\ntime = %d\ntransition_out = %d\n\nis_coin_page = 0\n'
            'is_coin_page_eligible = 0\nshow_moneyin = %d\n\nloadadd_name =\nloadadd_cam =\nloadadd_camnum =\n\n'
            'scene_list[0].string = %s\n' % (time, transition, moneyin, scene))


ATPAGES = {'title': 6, 'game_rules': 6, 'game_ad': 6, 'how_to_play': 20, 'at_break_stuff': 20,
           'at_shifu_showdown': 20, 'game_demo': 20, 'game_demo2': 20, 'game_demo3': 20}

# game_ad and rt_logo wait for movies (AT_logo_movie, rtlogo) the disk does not have.
ATORDER = ('title', 'how_to_play', 'coinpage', 'game_demo', 'game_rules', 'at_break_stuff', 'coinpage', 'game_demo2',
           'pm_logo', 'title', 'at_shifu_showdown', 'coinpage', 'game_demo3')

# --- layouts --------------------------------------------------------------------


def item(name, kind, res, **attrs):
    return '<item name="%s" type="%s" res="%s"%s></item>\n' % (
        name, kind, res, ''.join(' %s="%s"' % kv for kv in attrs.items()))


def layout(name, *parts):
    parts = parts or (name,)
    return '<layout name="%s">\n%s</layout>\n\n' % (name, ''.join('  <item name="%s"></item>\n' % p for p in parts))


def body(text, namespace=None):
    return '<?xml version="1.0" encoding="UTF-8"?>\n\n<body%s>\n\n%s</body>\n' % (
        ' namespace="%s"' % namespace if namespace else '', text)


def volume(name, res):
    return item(name + '.bar', 'imageset', 'DiagGreyBar', width=360, height=50, zpos=-2) \
        + item(name + '.text', 'text', res)


def debug_row(name, res, y):
    return item(name + '.txt', 'text', res, xpos=520, ypos=y, zpos=30) \
        + item(name + '.val', 'text', res + '_val', xpos=560, ypos=y, zpos=30)


# The game's programs of the same names move the parts of these screens.
def break_targets(n, what, num, art):
    top, bottom = 'break_tgts_%d_top' % n, 'break_tgts_%d_bttm' % n
    return item(top + '.verb', 'disp5', 'how2play_' + what, program='breakTgts_' + what) \
        + item(top + '.num', 'text', top + '_num', program='breakTgts_' + num) \
        + item(top + '.what', 'disp5', 'how2play_' + art[1], program='breakTgts_' + art[0]) \
        + item(bottom + '.in', 'disp5', 'how2play_in', program='breakTgts_in') \
        + item(bottom + '.num', 'text', bottom + '_num', program='breakTgts_num2') \
        + item(bottom + '.seconds', 'disp5', 'how2play_seconds', program='breakTgts_seconds') \
        + layout(top) + layout(bottom)


def avoid(n):
    name = 'break_tgts_%d_avoid' % n
    return item(name + '.dont', 'disp5', 'instructo_dontbreak', program='breakTgts_dontbreak') \
        + item(name + '.ball', 'disp5', 'icon_maceball', program='breakTgts_ball') + layout(name)


# The display over the game, placed as in the attract mode's recordings of it:
# a banner on each side, the count and the seconds on them (gameloop's scene
# puts those at -275 and 270), the words below.
def display(name, what):
    yellow = {'color': '0xffcf00ff', 'ypos': -60, 'zpos': 2}
    return item(name + '.left', 'disp5', 'ui_banner', xpos=-272, zpos=-5) + item(name + '.right', 'disp5', 'ui_banner', xpos=272, zpos=-5) \
        + item(name + '.score', 'text', what, xpos=-272, **yellow) \
        + item(name + '.time', 'text', 'time', xpos=272, **yellow) + layout(name)


GAMEPLAY = body(
    item('uitext.time', 'text', 'time', xpos=272, ypos=-46) + item('uitext.score', 'text', 'score', xpos=-272, ypos=-46)
    + layout('uitext')
    + item('uitext_score_1digit.val', 'text', 'score_val', program='uiscore_val')
    + item('uitext_score_1digit.of', 'text', 'score_of', ypos=24, program='uiscore_of')
    + item('uitext_score_1digit.total', 'text', 'score_total', ypos=-24, program='uiscore_of')
    + layout('uitext_score_1digit')
    + item('uitexttimer.timeval', 'text', 'time_val', program='timer_txt') + layout('uitexttimer')
    + item('uibonustimer.timeval', 'text', 'time_val', program='btimer_txt') + layout('uibonustimer')
    + display('uibanner', 'score') + display('uibanner_bonus', 'score_bonus')
    + item('timeExtText.txt', 'text', 'time_ext') + layout('timeExtText')
    + item('donthit_plaq.art', 'disp5', 'dont_hit_plaq') + layout('donthit_plaq')
    + item('gamesel_timer.timeval', 'text', 'gamesel_time_val', ypos=-15, program='timer_txt') + layout('gamesel_timer')
    + item('gamesel_dojo.txt', 'text', 'gamesel_dojo') + layout('gamesel_dojo')
    + item('gamesel_arena.txt', 'text', 'gamesel_arena') + layout('gamesel_arena')
    + item('gamesel_instr1.txt', 'text', 'gamesel_instr1') + layout('gamesel_instr1')
    + item('bonus_tryfor.txt', 'text', 'bonus_tryfor') + layout('bonus_tryfor')
    + break_targets(1, 'break', 'num', ('tgts', 'targets'))
    + break_targets(2, 'break', 'num', ('tgts', 'targets')) + avoid(2)
    + break_targets(3, 'grab', '3num', ('dump', 'dumplings')) + avoid(3)
    + volume('game_setvol', 'game2d_gameVolTxt') + layout('game_setvol_lyt', 'game_setvol')
    + debug_row('dbg_kitty', 'dbgkitty', -280) + debug_row('dbg_diff', 'dbgdiff', -310)
    + debug_row('dbg_diffindex', 'dbgdiffindex', -340)
    + layout('kitty_info', 'dbg_kitty', 'dbg_diff', 'dbg_diffindex')
    + ''.join(item('%s.txt' % n, 'text', n) + layout(n)
              for n in ('dbg_easy', 'dbg_easyplus', 'dbg_med', 'dbg_hard')), 'gameplay')

RACKUP = body(
    item('total_hits1.txt', 'text', 'total_hits', xpos=-90, ypos=105) + layout('total_hits1')
    + item('rackup_score.txt', 'text', 'rackup_score') + layout('rackup_score')
    + item('tryagain.txt', 'text', 'tryagain') + layout('tryagain')
    + item('bigwin_bg_pts.txt', 'text', 'you_win', ypos=250) + layout('bigwin_bg_pts'))

ATTRACT = body(
    volume('att_vol', 'att_attVolTxt') + layout('att_vol_lyt', 'att_vol')
    + item('factory_setup_incomplete.bar', 'imageset', 'DiagGreyBar', width=800, height=50, zpos=-2)
    + item('factory_setup_incomplete.text', 'text', 'factory_setup_incomplete', color='0xff0000ff')
    + layout('factory_setup_incomplete_lyt', 'factory_setup_incomplete')
    + item('io_board_not_conn.bar', 'imageset', 'DiagGreyBar', width=600, height=50, zpos=-2)
    + item('io_board_not_conn.text', 'text', 'io_board_not_conn', color='0xff0000ff')
    + layout('io_board_not_conn_lyt', 'io_board_not_conn')
    + item('AT_WIN.txt', 'text', 'attract_WIN') + layout('AT_WIN'))

COINPAGE = body(
    item('coinpage_txt.text', 'text', 'Coinpage_MoneyInText', ypos=10)
    + item('coinpage_txt.val', 'text', 'Coinpage_MoneyInVal', ypos=-85, color='0xffcf00ff')
    + item('coinpage_txt.instr', 'text', 'Coinpage_InsCoins', ypos=-180) + layout('coinpage_txt')
    + item('money_in.text', 'text', 'att_MoneyIn_MoneyInVal') + layout('money_in'))


def jackpot():
    t = item('jm_title.text', 'text', 'jmtitle') + layout('jackpotmode_title', 'jm_title')
    t += item('jm_step1.text', 'text', 'jm_step1') + layout('jackpotmode_step1', 'jm_step1')
    for i in range(1, 5):
        t += item('jm_%d.text' % i, 'text', 'jm_%d' % i, color='0x808080ff') + layout('jackpotmode_%d' % i, 'jm_%d' % i)
        t += item('jm_%d_lit.text' % i, 'text', 'jm_%d' % i) + layout('jackpotmode_%d_lit' % i, 'jm_%d_lit' % i)
        t += item('jm_sel_%d.text' % i, 'text', 'jm_%d' % i) + layout('jackpotmode_sel_%d' % i, 'jm_sel_%d' % i)
    for n in ('instr', 'instr2', 'done'):
        t += item('jm_%s.text' % n, 'text', 'jm_' + n) + layout('jackpotmode_' + n, 'jm_' + n)
    t += item('jm_nodecal.text', 'text', 'jm_nodecal') + layout('jm_nodecal')
    t += item('jm_diag_plaq.text', 'text', 'jm_diag_plaq') + layout('jm_diag_plaq')
    t += item('DiagBG.frame', 'imageset', 'DiagBG', xpos=0, ypos=0, width=1366, height=768, hjust='left', vjust='top')
    return body(t + layout('jm_bg', 'DiagBG'))


ROUNDS = (('r1', 'Round 1'), ('r2', 'Round 2'), ('br', 'Bonus round'), ('win', 'Wins'),
          ('ds', 'Dumplings shown'), ('dh', 'Dumplings hit'), ('ps', 'Peppers shown'), ('ph', 'Peppers hit'))
TARGETS = (('tgts%sTotal', 'Targets'), ('tgts%sLT', 'Left, top'), ('tgts%sLB', 'Left, bottom'),
           ('tgts%sBL', 'Bottom, left'), ('tgts%sBR', 'Bottom, right'), ('tgts%sRB', 'Right, bottom'),
           ('tgts%sRT', 'Right, top'), ('blockers%s', 'Blockers'), ('madProps%s', 'Bonus items'),
           ('clocks%s', 'Clocks'))


def diag_game():
    n, v, small = 'AuditsNames_Template', 'AuditsValues_Template', {'xscale': 0.6, 'yscale': 0.6}
    t = '<!-- Import the general diag templates -->\n<import type="template" layoutLocation="diag_general.xml"></import>\n\n'
    t += item('DisplayCalBG.image', 'imageset', 'DisplayCalBG', width=1366, height=768, hjust='center', vjust='center')
    t += layout('DisplayCalBG')
    for part, res, y in (('Title', 'title', 330), ('Text', 'text', 230), ('Instr', 'instr', -330)):
        t += item('DisplayCal%s.text' % part, 'text', 'display_cal_' + res, ypos=y)
    t += layout('DiagVideoTestsDisplayCalLayout', 'DisplayCalTitle', 'DisplayCalText', 'DisplayCalInstr')

    def cell(res, x, y, template):
        nonlocal t
        cell.count += 1
        t += item('%s.c%d' % (cell.owner, cell.count), 'text', res, xpos=x, ypos=y, template=template, **small)

    aud = 'DiagMenuAud_GameplayGeneral_'
    cell.owner, cell.count = 'GameplayGeneralAudits', 0
    for i, name in enumerate(('Starts', 'Replays', 'MaxDiff', 'HGames', 'HWins')):
        cell(aud + name + '_NAME', 0, -10 - 30 * i, n)
        cell(aud + name + '_VALUE', 330, -10 - 30 * i, v)
    cell('DiagMenuAud_GamePlayTime_avgPlayTime_NAME', 500, -10, n)
    cell('DiagMenuAud_GamePlayTime_avgPlayTime_VALUE', 800, -10, v)
    for d in range(5):
        cell(aud + 'df%d_NAME' % d, 220 + 130 * d, -180, n)
    cell(aud + 'tot_NAME', 870, -180, n)
    for i, (key, _) in enumerate(ROUNDS):
        y = -215 - 30 * i
        cell(aud + key + '_NAME', 0, y, n)
        for d in range(5):
            cell(aud + '%sdf%d_VALUE' % (key, d), 220 + 130 * d, y, v)
        cell(aud + key + 'tot_VALUE', 870, y, v)
    t += layout('DiagAudGameplayGeneralLayout', cell.owner)

    aud = 'DiagMenuAud_TgtHistory_'
    cell.owner, cell.count = 'TgtHistoryAudits', 0
    cell(aud + 'Shown_NAME', 350, -10, n)
    cell(aud + 'Hit_NAME', 550, -10, n)
    for i, (key, _) in enumerate(TARGETS):
        y = -50 - 30 * i
        cell(aud + key % '' + '_NAME', 0, y, n)
        cell(aud + key % 'Shown' + '_VALUE', 350, y, v)
        cell(aud + key % 'Hit' + '_VALUE', 550, y, v)
    t += layout('DiagAudTgtHistoryLayout', cell.owner)
    t += item('EscrowAudits.name', 'text', 'DiagMenuAud_escrow_Kitty_NAME', xpos=100, ypos=-55, template=n)
    t += item('EscrowAudits.value', 'text', 'DiagMenuAud_escrow_Kitty_VALUE', xpos=380, ypos=-55, template=v)
    return body(t + layout('DiagAudEscrowLayout', 'EscrowAudits'), 'Diag')


# --- texts ------------------------------------------------------------------------


def line(name, text, font, space, callback='', align='C,C', scale='1,1'):
    if font in ('azuki50', 'gang50'):  # a wrong Y in the first, the second's glyph table is off by one
        font, scale = 'azuki75', '0.5,0.5'
    return '%s,"%s",%s,%s,%s,%s,%s,\n' % (name, text, font, align, scale, space, callback)


def game_line(name, text, font, callback='textCallback_GamePlayText', **kw):
    return line(name, text, font, 'gameplay', callback, **kw)


def csv_gameplay():
    t = game_line('score_val', '%d', 'matinee_timer75') + game_line('score_total', '%d', 'matinee25')
    t += game_line('score_of', 'OF', 'matinee25', '')
    t += game_line('score', 'TARGETS', 'matinee25', '') + game_line('score_bonus', 'DUMPLINGS', 'matinee25', '') + game_line('time', 'SECONDS', 'matinee25', '')
    t += game_line('time_val', '%.1f', 'matinee_timer75', 'timerTextCallback')
    t += game_line('time_ext', '+3 SEC', 'azuki50', '')
    t += game_line('streak_val', '%d', 'azuki50') + game_line('bonus_dnumber', '%d', 'azuki50')
    for n in (1, 2, 3):
        t += game_line('break_tgts_%d_top_num' % n, '%d', 'matinee50')
        t += game_line('break_tgts_%d_bttm_num' % n, '%d', 'matinee50')
    t += game_line('bonus_tryfor', 'TRY FOR', 'azuki75', '', scale='0.55,0.55')
    t += game_line('bonus_tickets_val', '%d', 'azuki100', scale='0.9,0.9') \
        + game_line('bonus_tickets', '%ls', 'azuki75', scale='0.55,0.55')
    for n, text in (('easy', 'EASY'), ('easyplus', 'EASY +'), ('med', 'MEDIUM'), ('hard', 'HARD')):
        t += game_line('dbg_' + n, text, 'myriad36', '')
    for n, text in (('dbgkitty', 'Kitty:'), ('dbgdiff', 'Diff:'), ('dbgdiffindex', 'Diff index:')):
        t += game_line(n, text, 'myriad36', '', align='R,C')
        t += game_line(n + '_val', '%d', 'myriad36', align='L,C')
    t += game_line('gamemode_val', '%d', 'myriad36') + game_line('ffistmode_val', '%d', 'myriad36')
    return t


def csv_rackup():
    t = ''
    for n, font in (('', 'azuki200'), ('_gold', 'azuki_numbers_gold'), ('_glow', 'azuki_numbers_glow')):
        t += game_line('total_hits_val' + n, '%d', font, scale='0.7,0.7')
    t += game_line('score_val_red', '%d', 'azuki_numbers_red') + game_line('score_val_glow', '%d', 'azuki_numbers_glow')
    for n in ('num_tickets_val', 'bigwin_val'):
        t += game_line(n, '%d', 'azuki_numbers_gold', scale='0.6,0.6') \
            + game_line(n + '_glow', '%d', 'azuki_numbers_glow', scale='0.6,0.6')
    return t + game_line('total_hits', 'TOTAL HITS', 'azuki75', '', scale='0.5,0.5') + game_line('rackup_score', 'SCORE', 'azuki50', '') \
        + game_line('tryagain', 'TRY AGAIN!', 'azuki100', '') + game_line('you_win', 'YOU WIN!', 'azuki100', '')


def csv_gamesel():
    return line('gamesel_dojo', 'DOJO', 'azuki100', 'gamesel') + line('gamesel_arena', 'ARENA', 'azuki100', 'gamesel') \
        + line('gamesel_instr1', 'PRESS LEFT OR RIGHT BUTTONS', 'azuki75', 'gamesel', scale='0.7,0.7') \
        + line('gamesel_instr2', 'TO CHOOSE YOUR PATH', 'azuki75', 'gamesel', scale='0.7,0.7') \
        + line('gamesel_time_val', '%.0f', 'matinee50', 'gamesel', 'timerTextCallback')


def csv_attract():
    t, cb = '', 'AtTextCallback'
    for prefix, font in (('Coinpage_', 'azuki75'), ('att_MoneyIn_', 'gang50')):
        t += line(prefix + 'Freeplay', 'FREEPLAY', font, 'MoneyText')
        t += line(prefix + 'InsCoins', 'INSERT %ls TO BEGIN', font, 'MoneyText', cb)
        t += line(prefix + 'PStart', 'PRESS ANY BUTTON TO BEGIN', font, 'MoneyText')
    t += line('Coinpage_MoneyInText', 'MONEY IN:', 'azuki75', 'MoneyText')
    t += line('Coinpage_MoneyInVal', '%ls', 'azuki75', 'MoneyText', cb)
    t += line('att_MoneyIn_MoneyInVal', 'MONEY IN: %ls', 'gang50', 'MoneyText', cb)
    t += line('att_MoneyIn_Empty', ' ', 'azuki50', 'MoneyText')
    t += line('tktErrTxt', '%ls Error: %d %ls Owed', 'myriad36', 'attract', cb)
    t += line('att_attVolTxt', 'VOLUME: %d / %d', 'myriad36', 'attract', cb)
    t += line('game2d_gameVolTxt', 'VOLUME: %d / %d', 'myriad36', 'attract', cb)
    t += line('factory_setup_incomplete', 'FACTORY SETUP HAS NOT BEEN COMPLETED!', 'myriad36', 'attract')
    t += line('io_board_not_conn', 'I/O BOARD NOT CONNECTED', 'myriad36', 'attract')
    return t + line('attract_WIN', 'WIN', 'azuki75', 'attract') + line('attract_TICKETS', '%ls', 'azuki75', 'attract', cb, scale='0.8,0.8') \
        + line('attract_BonusVal', '%d', 'azuki100', 'attract', cb)


def diag(name, text, callback='', font='myriad36', align='L,T', scale='1,0.5'):
    return line(name, text, font, 'Diag', callback, align, scale)


def csv_jackpot():
    t, cb = '', 'JackpotModeTextCallback'

    def jm(name, text, font='aach48', callback=''):
        return line(name, text, font, 'Diag', callback)

    t += jm('jmtitle', 'Set Jackpot Mode', 'aach85') + jm('jm_step1', 'Select the jackpot size')
    for i, n in enumerate(('High', 'Medium', 'Low', 'Very Low'), 1):
        t += jm('jm_%d' % i, n + ' Payout (%d tickets)', callback=cb)
    t += jm('jm_instr', 'Press Vol+/Vol- to Change, Press Test to Select', 'myriad36')
    t += jm('jm_instr2', 'Press Test to Exit or Press Service to Reselect', 'myriad36')
    t += jm('jm_nodecal', 'No jackpot decal is needed in this mode', 'myriad36')
    t += jm('jm_done', 'Set Jackpot Mode Complete') + jm('jm_diag_plaq', ' ', 'myriad36')
    return t + diag('DiagMenuJackpotMode_NAME', 'Set Jackpot Mode') \
        + diag('DiagMenuJackpotMode_HELP', 'Set Jackpot Size (4 modes).')


def csv_diag_game():
    t = ''
    for name, title, text in (
            ('DiagMenuDisplayCalScreen', 'Display Calibration', 'Calibrate your display using this screen.'),
            ('DiagMenuSolidColorTest', 'Solid Color Screens', 'Test your display with bright, solid colors.'),
            ('DiagMenuLampTest', 'Lamp Test', 'Test to ensure cabinet lamps are functional.'),
            ('DiagMenuAuditsGameplayGeneral', 'Gameplay Audits', 'View Gameplay Audits.'),
            ('DiagMenuAuditsTgtHistory', 'Target Audits', 'View the targets shown and hit.'),
            ('DiagMenuAuditTgtHistory', 'Target Audits', 'View the targets shown and hit.'),
            ('DiagMenuAuditEscrow', 'Escrow', 'View current Escrow audits.')):
        t += diag(name + '_NAME', title) + diag(name + '_HELP', text)
    t += diag('display_cal_title', 'Color, Brightness, and Contrast Settings', align='C,C')
    t += diag('display_cal_text', "Please adjust your monitor's Brightness and Contrast settings\\n"
              'until grey images are barely visible and the image below looks correct.', align='C,C')
    t += diag('display_cal_instr', 'Press TEST when finished.', align='C,C')
    for c in ('white', 'black', 'red', 'green', 'blue'):
        t += diag('colorTest_' + c, c.capitalize() + ' Screen\\nPress any button to continue.', align='C,C')
    lamps = ('Left Top', 'Left Bottom', 'Bottom Left', 'Bottom Right', 'Right Bottom', 'Right Top')
    for i, n in enumerate(lamps):
        t += diag('DiagMenuLampTest_State%d' % i, 'The %s button lamp is now active.' % n, align='C,T')
    for i, n in enumerate(('The red cabinet lights are now active.', 'The green cabinet lights are now active.',
                           'The blue cabinet lights are now active.', 'All cabinet lamps are now active.'), len(lamps)):
        t += diag('DiagMenuLampTest_State%d' % i, n, align='C,T')
    t += diag('LampTestMessage_INST', 'Press Vol+/Vol- to change the lamp, Test to exit.', align='C,T')

    aud, cb = 'DiagMenuAud_GameplayGeneral_', 'textCallback_GameplayGeneralAuditValue'
    for n, text in (('Starts', 'Games Started'), ('Replays', 'Replays'), ('MaxDiff', 'Highest Difficulty'),
                    ('HGames', 'Hard Games'), ('HWins', 'Hard Wins')):
        t += diag(aud + n + '_NAME', text) + diag(aud + n + '_VALUE', '%d', cb)
    for d, text in enumerate(('Hard', 'Med Hard', 'Medium', 'Med Easy', 'Easy')):
        t += diag(aud + 'df%d_NAME' % d, text)
    t += diag(aud + 'tot_NAME', 'Total')
    for key, text in ROUNDS:
        fmt = '%d (%d%%)' if key in ('r1', 'r2', 'br') else '%d'
        t += diag(aud + key + '_NAME', text) + diag(aud + key + 'tot_VALUE', fmt, cb)
        t += ''.join(diag(aud + '%sdf%d_VALUE' % (key, d), fmt, cb) for d in range(5))
    aud, cb = 'DiagMenuAud_TgtHistory_', 'textCallback_TgtHistoryAuditValue'
    t += diag(aud + 'Shown_NAME', 'Shown') + diag(aud + 'Hit_NAME', 'Hit')
    for key, text in TARGETS:
        t += diag(aud + key % '' + '_NAME', text)
        t += diag(aud + key % 'Shown' + '_VALUE', '%d', cb) + diag(aud + key % 'Hit' + '_VALUE', '%d', cb)
    return t + diag('DiagMenuAud_escrow_Kitty_NAME', 'Kitty:') \
        + diag('DiagMenuAud_escrow_Kitty_VALUE', '%d Tickets', 'textCallback_EscrowAuditValue')


CSV = {'gameplay': csv_gameplay, 'rackup': csv_rackup, 'gamesel': csv_gamesel, 'attract': csv_attract,
       'jackpotmode': csv_jackpot, 'diag_game': csv_diag_game}


def perm_assets(data):
    fonts = sorted(f[:-3] for f in os.listdir(os.path.join(data, 'g6')) if f.startswith('fnt') and f.endswith('.g6'))
    return '\n'.join(fonts + ['cpmguiimg', 'perm', 'cameras_basic', 'kungfu_2d', 'plaques', 'particles',
                              'transition', 'swipecam', 'frenzy_lights', 'frenzy_lights2']) + '\n'


def adj_names():
    def entry(name, text, info):
        return ('%s_NAME,%s,myriad36,L,T,1,0.5,Diag,,\r\n%s_HELP,%s,myriad36,L,T,1,0.5,Diag,,\r\n'
                '%s_VALUE,"%%ls",myriad36,R,T,1,0.5,Diag,textCallback_DiagAdj_menuItem_VALUE,\r\n'
                % (name, text, name, info, name))
    t = entry('DiagMenuAdj_gameplay', 'Gameplay Adjustments', 'Adjust the goals of the rounds.')
    t += entry('DiagMenuAdj_debug', 'Debug Adjustments', 'Adjust debugging settings.')
    t += entry('DiagMenuAdj_debug_lastSecond', 'Last Second', 'Extra time at the last second.')
    for n, text in (('nj', 'Difficulty'), ('setDifficulty', 'Difficulty'), ('streakmeterround2', 'Targets in Round 1'),
                    ('streakmeterbonus', 'Targets in Round 2'), ('numdumplingsEasy', 'Dumplings (Easy)'),
                    ('numdumplingsMEasy', 'Dumplings (Medium Easy)'), ('numdumplingsMed', 'Dumplings (Medium)'),
                    ('numdumplingsMHard', 'Dumplings (Medium Hard)'), ('numdumplingsHard', 'Dumplings (Hard)')):
        t += entry('DiagMenuAdj_gameplay_' + n, text, 'Adjust the goal.')
    return t


# Files a sister game has at the same size, but not the same: Big Buck's.
CHANCE = ('attract/atorder.txt',)


def own_files(data):
    own = {'headers/game_rtdt_datatypes.h': GAME_RTDT, 'headers/game_statemachine_datatypes.h': GAME_SM,
           'attract/atorder.txt': '# the attract pages, in order\n' + '\n'.join(ATORDER) + '\n',
           'conf/gameconf.txt': '# format is:\n# key = value\n\n# speed of the panda\'s movements\ngmotion_scale = 1.0\n',
           'conf/perm_assets.txt': perm_assets(data),
           'conf/fog/arena_heavy.txt': 'density = 0.200000\nred = 0.650909\nclamp = 0.000000\nfar = 2800.280029\n'
                                       'near = 254.545456\nblue = 0.825455\ngreen = 0.756364\n',
           'conf/fog/arena_light.txt': 'density = 0.200000\nred = 0.650909\nclamp = 0.300000\nfar = 5600.000000\n'
                                       'near = 500.000000\nblue = 0.825455\ngreen = 0.756364\n',
           'aud/defs/game/TgtHistory.txt': 'name                    = TgtHistory\nversion                 = 0\n'
                                           'datatype                = TgtHistoryAudit\n',
           'locales/spgen.txt': '# RTDT Data Type Locale\nname = Spanish\npathname = spgen\ncountryCode = 34\n'
                                'onlineStatus = 0\nlanguage[0].string = spanish\n',
           'cpmgui/layouts/gameplay.xml': GAMEPLAY, 'cpmgui/layouts/rackup.xml': RACKUP,
           'cpmgui/layouts/attract.xml': ATTRACT, 'cpmgui/layouts/coinpage.xml': COINPAGE,
           'cpmgui/layouts/jackpotmode.xml': jackpot(), 'cpmgui/layouts/diag_game.xml': diag_game(),
           'cpmgui/layouts/arabic/gameplay.xml': GAMEPLAY, 'cpmgui/layouts/arabic/attract.xml': ATTRACT}
    for name, text in ADJ.items():
        own['adj/game/defs/%s.txt' % name] = text
    for name, time in ATPAGES.items():
        own['attract/atpages/%s.txt' % name] = atpage(name, time)
    for language in LANGUAGES:
        for name, text in CSV.items():
            own['translation/%s/%s.csv' % (language, name)] = text().encode('utf-16')
    return own


class Donor:
    def __init__(self, root):
        self.root, self.files = root, {}
        self.keys = bom.secrets(os.path.join(root, 'hasp'))
        for d, dirs, files in os.walk(root):
            if d.endswith(os.sep + 'prod') and 'headers' in dirs:
                self.prod = d
                for e, _, names in os.walk(d):
                    for f in names:
                        path = os.path.join(e, f)
                        self.files[os.path.relpath(path, d)] = os.path.getsize(path)
                return
        sys.exit('%s: no data/prod' % root)

    def read(self, rel):
        path = os.path.relpath(os.path.join(self.prod, rel), self.root).replace(os.sep, '/')
        return bom.decrypt(self.root, path, *self.keys)


def nearest(donors, rel, size):
    """The sister games' file for rel: another language's or place's last."""
    parts = rel.split('/')
    others = [rel]
    if parts[0] == 'translation':
        others.append('/'.join([parts[0], 'english'] + parts[2:]))
    elif len(parts) > 2 and parts[-2] in LANGUAGES:
        others += ['/'.join(parts[:-2] + [p, parts[-1]]) for p in ('spanish', 'russian')] \
            + ['/'.join(parts[:-2] + parts[-1:])]
    for other in others:
        found = [d for d in donors if other in d.files]
        for d in sorted(found, key=lambda d: abs(d.files[other] - size)):
            try:
                return d.read(other)
            except (ValueError, AssertionError, OSError, KeyError):
                continue
    return None


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    source, game = sys.argv[1:3]
    donors = [Donor(d) for d in sys.argv[3:]]
    data = os.path.join(game, 'g6', 'kungfu', 'data')
    prod = os.path.join(data, 'prod')
    own, count, missing = own_files(data), collections.Counter(), []

    for d, _, files in os.walk(source):
        for f in sorted(files):
            path = os.path.join(d, f)
            rel, size = os.path.relpath(path, source).replace(os.sep, '/'), os.path.getsize(path)
            text, how = None, 'same size'
            for donor in donors:
                if donor.files.get(rel) == size:
                    try:
                        text = donor.read(rel)
                        break
                    except (ValueError, AssertionError, OSError, KeyError):
                        pass
            if rel in own and (text is None or rel in CHANCE):
                text, how = own[rel], 'written'
            if text is None:
                text, how = nearest(donors, rel, size), 'nearest'
            if text is None:
                missing.append(rel)
                continue
            if f in ('diag_adj.csv', 'diag_aud.csv') and text[:2] == b'\xff\xfe':
                # another game's: this one's menu has its texts at half height
                text = re.sub(r'(,myriad36,[LCR],T,1),1,', r'\1,0.5,', text.decode('utf-16'))
                if f == 'diag_adj.csv':
                    text += adj_names()
                text = text.encode('utf-16')
            count[how] += 1
            if how == 'nearest':
                print('nearest:', rel)
            out = os.path.join(prod, rel)
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, 'wb') as o:
                o.write(text.encode() if isinstance(text, str) else text)

    # The game does not create its save folders.
    user = os.path.join(game, 'g6', 'kungfu', 'pmuser')
    for part in ('core', 'game', 'redemption'):
        defs = os.path.join(prod, 'adj', part, 'defs')
        for f in os.listdir(defs):
            if os.path.isdir(os.path.join(defs, f)):
                os.makedirs(os.path.join(user, 'adj', 'save', f), exist_ok=True)
    os.makedirs(os.path.join(user, 'aud', 'save'), exist_ok=True)
    print(dict(count))
    if missing:
        sys.exit('no source for: ' + ' '.join(missing))


if __name__ == '__main__':
    main()
