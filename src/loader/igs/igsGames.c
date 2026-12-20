// IGS game descriptors (see igsGame.h).

#include <stddef.h>

#include "igsGame.h"
#include "../config/config.h"
#include "igsA36Keys.h"
#include "igsOnline.h"

// Speed Driver 4's cipher masks, one for each 64 KiB of a file (from the
// scripts; local_rank.lua.enc, the largest, has 16).
static const uint8_t sd4ChunkMasks[][16] = {
    {0xd0, 0x5e, 0x9a, 0xbf, 0xd7, 0xd2, 0xb8, 0x15, 0x92, 0x1d, 0x58, 0x85, 0x63, 0xb0, 0xe4, 0x9b},
    {0x75, 0xe5, 0x99, 0xad, 0xde, 0x6a, 0x1e, 0x96, 0x0c, 0xb5, 0x80, 0x2b, 0x46, 0x18, 0xde, 0x87},
    {0x46, 0xca, 0xd5, 0xa4, 0x52, 0xdf, 0x15, 0x1a, 0x12, 0xb8, 0xea, 0x4d, 0x0d, 0xef, 0x23, 0x3a},
    {0x46, 0x87, 0x22, 0x92, 0x81, 0xe3, 0x6e, 0x56, 0x57, 0x0b, 0xde, 0x60, 0x1e, 0x5b, 0xe2, 0xbf},
    {0x0a, 0x46, 0xef, 0xc3, 0x26, 0xd3, 0xe1, 0xc7, 0x3d, 0x38, 0x1d, 0xfe, 0x91, 0x06, 0x51, 0x9e},
    {0x11, 0x28, 0x7e, 0xb9, 0xc4, 0xfd, 0x2f, 0x42, 0x2e, 0xeb, 0x87, 0xd7, 0x85, 0xdd, 0x9a, 0x6f},
    {0xfb, 0x0c, 0x3a, 0xfd, 0xdf, 0xec, 0xfa, 0xfa, 0x60, 0x2b, 0x07, 0x04, 0x2c, 0xb4, 0xe8, 0x1d},
    {0xdb, 0x30, 0xcf, 0x72, 0x5d, 0xc1, 0x58, 0x9e, 0xcc, 0x07, 0xb4, 0x5c, 0x0f, 0xd6, 0x35, 0x00},
    {0xde, 0x0f, 0xe4, 0xc7, 0xfd, 0x5b, 0xc6, 0x27, 0xb4, 0xbb, 0x85, 0xc8, 0x29, 0x50, 0x6d, 0xec},
    {0x09, 0x2b, 0xae, 0x00, 0xc8, 0x90, 0xec, 0x18, 0x27, 0x26, 0x15, 0xb9, 0xcb, 0x62, 0x6d, 0x7e},
    {0x2a, 0xae, 0xb3, 0xfa, 0x18, 0xd3, 0xc1, 0x58, 0x8f, 0xb9, 0x45, 0xd9, 0x6e, 0xc1, 0x7a, 0x20},
    {0x07, 0x2e, 0x2d, 0xc3, 0xa8, 0x63, 0xac, 0x5a, 0x95, 0x30, 0x70, 0x1f, 0x63, 0xcf, 0x4e, 0xa2},
    {0x5a, 0x7e, 0x22, 0x05, 0xe7, 0xa6, 0x50, 0xe0, 0x38, 0x74, 0x30, 0x34, 0x66, 0x45, 0x26, 0xe0},
    {0x23, 0x00, 0x2a, 0xef, 0xc6, 0xcc, 0x6d, 0x6d, 0x9b, 0x02, 0x05, 0xe9, 0xeb, 0x56, 0xd0, 0xc6},
    {0x33, 0xb0, 0x2d, 0xe4, 0xc1, 0x71, 0x8e, 0xbb, 0x0f, 0x7e, 0x77, 0x7c, 0xbf, 0x10, 0xd8, 0x9c},
    {0x38, 0x07, 0x82, 0x04, 0xdc, 0xd6, 0x19, 0xd4, 0x1c, 0x71, 0x25, 0x96, 0x0f, 0xe4, 0x8d, 0x26},
};

// Crazy Shoot's dongle file 0xfff5 (the layout of Fish Hunter SKL 2's,
// below): the packet keys its firmware sets (0x1000ad64) and its seed.
static const uint8_t crazyShootHasp[40] = {
    [0x10] = 0x63, 0x93, 0x97, 0x79, // 0x79979363
    [0x14] = 0x97, 0x78, 0x04, 0x02, // 0x02047897
    [0x18] = 0x41, 0x38, 0x00, 0x00, // 0x3841, the packets' checksum seed (0x1000af44)
    // what the board runs on the PC's command 0x30 (0x1000b838): its three
    // trampolines into the handlers it installs (0x10000244, 0x278, 0x298)
    [0x1c] = 0x44, 0x02, 0x00, 0x10,
    [0x20] = 0x78, 0x02, 0x00, 0x10,
    [0x24] = 0x98, 0x02, 0x00, 0x10,
};

// Fish Hunter SKL 2's dongle file 0xfff5 as the game uses it: the FPGA user
// key (0-15), the PC's and the board's first packet keys (0x10, 0x14), the
// packets' checksum seed (0x18), the three words the board answers
// (0x1c-0x24).
static const uint8_t fishHunterHasp[40] = {
    [0x10] = 0x64, 0xa4, 0x1a, 0x0d, // 0x0d1aa464, the firmware's own
    [0x14] = 0x63, 0xb4, 0x3f, 0x54, // 0x543fb463, the firmware's own
    [0x18] = 0x51, 0x0e, 0x80, 0x11, // 0x11800e51, the firmware's own
    // what the board answers (packet 46)
    [0x1c] = 0x94, 0x03, 0x00, 0x10, // 0x10000394
    [0x20] = 0xb4, 0x03, 0x00, 0x10, // 0x100003b4
    [0x24] = 0xd4, 0x03, 0x00, 0x10, // 0x100003d4
};

// Percussion Master 3's chart keys (its board's table, AES::pbRecvAESKeyFrom36)
// and their masks: each chart (media/script_AES/*.enccut, its first 16 bytes
// the board's) starts "#------ BASE DATA", known plaintext for every key.
static const uint8_t pm3ChartKeys[10][2][16] = {
    {{0x4e, 0x67, 0xd5, 0x98, 0xe7, 0x3e, 0x6a, 0x6f, 0x67, 0x1d, 0x87, 0xcd, 0xa7, 0x13, 0xb2, 0x7c},
     {0x4c, 0x3c, 0x3e, 0x2c, 0x19, 0x38, 0xa7, 0xbc, 0xbd, 0x41, 0xf5, 0xb0, 0x10, 0xa7, 0x74, 0xa3}},
    {{0x33, 0x2d, 0x47, 0x3d, 0x27, 0x11, 0x02, 0x72, 0xee, 0xf7, 0xa5, 0x18, 0xe5, 0x1e, 0x4a, 0x62},
     {0x69, 0x9e, 0xe2, 0xc1, 0x6c, 0x03, 0x31, 0xec, 0xaf, 0x42, 0xa5, 0xd5, 0xc2, 0xde, 0x63, 0x20}},
    {{0x66, 0x11, 0x8f, 0xad, 0x67, 0x03, 0x12, 0x8c, 0x5a, 0x2d, 0xff, 0xb2, 0x5c, 0x72, 0x1e, 0x5e},
     {0x1b, 0x0e, 0x46, 0x07, 0xc4, 0x4a, 0x46, 0x83, 0x8c, 0xd3, 0xc1, 0x14, 0x72, 0xd2, 0x9f, 0x2b}},
    {{0x3e, 0x07, 0x55, 0x48, 0x07, 0xae, 0x5a, 0x1f, 0x3a, 0x9d, 0x3e, 0x22, 0x78, 0x91, 0x2e, 0x0e},
     {0x55, 0x8e, 0x5a, 0x8e, 0x8b, 0x7a, 0xa4, 0xd9, 0x78, 0xde, 0xc5, 0x84, 0x72, 0xbf, 0x08, 0x4a}},
    {{0x3a, 0x8d, 0x7e, 0x52, 0x77, 0xa2, 0xce, 0x3e, 0x9e, 0x68, 0x75, 0x98, 0xe6, 0xee, 0xca, 0x2f},
     {0x2b, 0xcb, 0xdd, 0xc0, 0x4a, 0xab, 0x19, 0xb4, 0x75, 0x72, 0xe5, 0x6c, 0x33, 0xdd, 0xc6, 0x4a}},
    {{0x45, 0x57, 0x85, 0x93, 0x07, 0x5e, 0x67, 0x5f, 0xc4, 0x7d, 0xf9, 0x32, 0x79, 0x02, 0x9e, 0x36},
     {0x25, 0x1b, 0x02, 0x07, 0x1d, 0x6f, 0xae, 0xf2, 0xa2, 0xd0, 0x82, 0xd4, 0x16, 0x57, 0x3c, 0xe3}},
    {{0xe7, 0x4d, 0x67, 0xce, 0xd7, 0x1b, 0xb3, 0x6c, 0x43, 0x62, 0x85, 0x38, 0xef, 0x3b, 0x2a, 0x66},
     {0x52, 0x9f, 0xa5, 0x01, 0x8c, 0x13, 0x25, 0xd4, 0x9f, 0xf1, 0xa4, 0xf0, 0xd3, 0xe4, 0xff, 0x92}},
    {{0x60, 0x8f, 0x87, 0x54, 0x65, 0x44, 0x75, 0x3d, 0x57, 0x5d, 0x87, 0xfd, 0x37, 0x13, 0x42, 0x74},
     {0x4c, 0xe8, 0xe6, 0xed, 0x4d, 0x0c, 0x37, 0x96, 0x96, 0xd0, 0xd4, 0xf5, 0x5c, 0xe7, 0x54, 0x8f}},
    {{0x62, 0xed, 0x67, 0xfd, 0xaf, 0x63, 0x22, 0xbc, 0xc2, 0xed, 0xf6, 0x3e, 0xcc, 0x62, 0x43, 0xae},
     {0xab, 0xdc, 0x8a, 0x67, 0xcc, 0x0a, 0x5d, 0xe4, 0x8d, 0xc4, 0x65, 0xd2, 0x77, 0xd2, 0xdb, 0xca}},
    {{0x60, 0x60, 0x3e, 0x59, 0x81, 0x94, 0x75, 0xd3, 0xc0, 0x0d, 0x7e, 0x92, 0x76, 0x99, 0x47, 0xce},
     {0x23, 0x9c, 0x12, 0xcb, 0xe7, 0xee, 0x34, 0x13, 0xe4, 0x4c, 0x4e, 0x23, 0x6b, 0xf3, 0x34, 0x86}},
};

// We Dancing Online 2's Lua 5.1 and SQLite, linked in (igsOnline.h's WEDO_*)
static const uint32_t wedoOnlineApi[] = {
    0x084ce6c0, 0x084cffb4, 0x084ce5ed, 0x084c2034, 0x084c1aa2, 0x084c1b54, 0x084c15aa, 0x084c164b,
    0x084c16c7, 0x084c1186, 0x084c13bc, 0x084c9503, 0x084c09b0, 0x084aab00, 0x08489a90, 0x0848a050,
    0x08489fc0, 0x084892a0, 0x084bf400,
};

// Percussion Master 3's sample boards and tickers (igsOnline.h's PM3_*)
static const uint32_t pm3OnlineApi[] = {
    0x0953ff50, 0x0953ff80, 0x0953fcec, 0x0953fd50, 0x0953fdac, 0x0953fe18,
    0x0953fe84, 0x0953ff14, 0x0953ff28, 0x0953ff3c, 0x09529640,
};

static const IgsGame games[] = {
    {
        // Gold Captain (GoldCaptian-E2000-v1-e65, March 12, 2009).
        .crc32 = GOLD_CAPTAIN_IGS,
        .fileCrc32 = 0xd05b6728,
        .rootPath = "/GoldCaptain",
        .dataDirs = {"/fec_data", "/rf_data", NULL},
        .biosBoard = 5,
        .biosCheck = 0x0813b760,
        .setVideoMode = 0x080fd910,
        .frameWidth = 640,
        .frameHeight = 480,
        .keyLeft = 0x02,
        .keyRight = 0x04,
        .keyTest = 0x08,
        .keyService = 0x10,
        .helmMax = 512,
        .plxDeviceFind = 0x080ce840,
        .plxDeviceOpen = 0x0813ce10,
        .plxBarMap = 0x0813d250,
        .mcuExchange = 0x080cd1f0,
        .mcuProcess = 0x080ccea0,
        .mcuIn = 0x08691f00,
        .pcOut = 0x0868df00,
        .pendingCommand = 0x08695f10,
        .pendingArgument = 0x08695f14,
        .sodObjectDepth = 0x08597848,
        .sodObjects = 0x280,
        .sodObjectSize = 0x5f8,
        .stage = 0x086cff20,
        .segmentFight = 5,
        .fightTime = 0x086cff68,
        .segment = 0x086cff74,
        .segmentCount = 0x086d17e0,
        .fightSetups = {0x08087ce0, 0x08088dc0, 0x0808a000},
        .fightRelease = 0x08088d00,
        .fightReleaseFlag = 0x08595ce8,
        .weaponsRelease = 0x080bfda0,
    },
    {
        // Pirate Revenge (M-101CN, IGS-Linux of August 2008). Each fight
        // frees what it loaded (a fight whose time is up and continued plays
        // again): none of Gold Captain's fight fixes.
        .crc32 = PIRATE_REVENGE_IGS,
        .fileCrc32 = 0x16f1257a,
        .rootPath = "/pr/linux",
        .dataDirs = {"/fec_data", "/rf_data", NULL},
        .biosBoard = 5,
        .biosCheck = 0x0813a4d0,
        .setVideoMode = 0x080fc680,
        .frameWidth = 640,
        .frameHeight = 480,
        .keyLeft = 0x02,
        .keyRight = 0x01,
        .keyBomb = 0x04,
        .keyTest = 0x20,
        .keyService = 0x40,
        .helmMax = 1024,
        .helmReversed = 1,
        .helmSpeed = 0.08,
        .helmCalibration = 0x08797018,
        .helmCalibrationWord = 0x2e6,
        .keyboardReads = {0x0806a6f0, 0x0806a700, 0x0806a710},
        .plxDeviceFind = 0x080cd5b0,
        .plxDeviceOpen = 0x0813bb80,
        .plxBarMap = 0x0813bfc0,
        .mcuExchange = 0x080cd4f0,
        .mcuProcess = 0x080cd250,
        .mcuIn = 0x08758340,
        .pcOut = 0x08754340,
        .pendingCommand = 0x0875c350,
        .pendingArgument = 0x0875c354,
        .sodObjectDepth = 0x0865dd08,
        .sodObjects = 0x280,
        .sodObjectSize = 0x5f8,
        .stage = 0x08796340,
    },
    {
        // Speed Driver (2003): the A27 board, its ROM in the dump's roms/.
        .crc32 = SPEED_DRIVER_IGS,
        .fileCrc32 = 0x2336a62b,
        .dataDirs = {"/sd", NULL},
        .frameWidth = 1280,
        .frameHeight = 480,
        .a27Rom = "roms/speeddriver_eprom.bin",
    },
    {
        // Panda Family (2008): the IGS036 board behind a PLX9030, its PLX
        // SDK imported from libIGS_API.so, SDL 1.2 imported; its firmware
        // decrypted in the dump (tools/igs036-firmware.py). Its I/O board
        // (buttons, coin) on the board's USART0; its settings in the
        // board's SRAM (pf_data/igs036.nv here).
        .crc32 = PANDA_FAMILY_IGS,
        .fileCrc32 = 0xfd1a2824,
        .frameWidth = 848, // (wide: it asks for 848x480)
        .frameHeight = 480,
        .a36Rom = "roms/pandafamily_eprom.bin", // decrypted
        // its internal ROM (not in the package) here, its own entry points
        .a36Rf5Services = 2,
        // its I/O board on USART0
        .a36Stm32Usart = 1,
        .a36FishBoard = 9,
        .a36Sdl = 1,
        .a36PlxImports = 1,
        // its doorbell (BAR3 + 0xe, 1 written)
        .a36PlxDoorbell = 0x0804e360,
        .a36PlxDoorbellByte = 1,
        // its command ports cleared after the board's reset: kept (the
        // board's first reply in them)
        .a36PlxDone = {0x0804e370},
    },
    {
        // Vibraphone (2009): the IGS036 board behind a PLX9030, its small
        // firmware (plain, its own vectors at 0x10000000) a link to the
        // cabinet's FPGA; the PLX SDK linked in (Rock Fever 5's); two linked
        // cabinets (TCP), -p0 the first.
        .crc32 = VIBRAPHONE_IGS,
        .fileCrc32 = 0xedbf9bc9,
        .arguments = "-p0",
        .frameWidth = 848,
        .frameHeight = 480,
        .a36Rom = "system/VibesA36.rom", // the cabinet's, encrypted
        .a36RomKey = vibraphoneKey,
        .a36Sdl = 1,
        .a36PlxOpen = 0x081373c0,
        .a36PlxBarMap = 0x08137800,
        .a36PlxDone = {0x08136db0, 0x08136ec0, 0x08137520, 0x08137da0, 0x08137e10},
        .a36PlxDoorbell = 0x0804cc10,
        .a36PlxDoorbellByte = 1,
        .a36PlxSdkFind = 0x08137560,
        .a36ExternalVectors = 1,
        // its FPGA on USART1
        .a36Stm32Usart = 2,
        .a36FishBoard = 10,
        // its own keys (its debug's: the bars a s d f j k l, 4 a coin per
        // frame, 5 6 7 service, test, select): none
        .keyboardReads = {0x0804cf80, 0x0804cf90, 0x0804cfb0},
        .systemMkdir = 1, // (its data/p0: its records, settings)
    },
    {
        // EZ Touch (Shou Zhi Zhi, 2005): the A27 board on /dev/pccard0, its
        // external ROM decrypted beforehand (its xor table from its internal
        // ROM), uClibc (as Percussion Master Kids), the AMD Geode GX2 driven
        // through the same Durango library (stripped here, found by
        // Percussion Master Kids' code), a MicroTouch touch screen.
        .crc32 = EZ_TOUCH_IGS,
        .fileCrc32 = 0x693b06f5,
        .frameWidth = 640,
        .frameHeight = 480,
        .a27Rom = "roms/szz_v116cn.rom", // encrypted (MAME's eztouch names)
        .a27Crypt = {{7, 10, 17, 0xfd}, {2, 9, 16, 0x10}, {4, 5, 17, 0x02}, {1, 6, 9, 0xf7}, {0, 7, 17, 0xc0}, {2, 13, 16, 0xfd}, {0, 8, 15, 0x3f}, {3, 9, 16, 0x10}},
        .a27InternalRom = "roms/szz_027a.rom",
        .a27Eeprom = "a27eeprom.bin",
        // (its board answers each access, reads too: a5 and 5a in turn)
        .a27RawWindow = 3,
        .a27Touch = 1,
        .a27TouchCalibration = 0x082814f0,
        // (its switches: one byte, the coin bit 0)
        .a27Matrix = 4,
        // its Geode GX2 (igsGeode.c; no CRT enable call)
        .geode = {0x08050984, 0x0804c15c, 0, 0x0804c32c, 0x0804bc04, 0x0804a1d0, 0x08049fe0, 0x08049fac,
                  0x0804ab38, 0x0804ab48, 0x0804ab78, 0x0804abb0, 0x0804abc0, 0x0804ac4c, 0x0804b484, 0x0804b664,
                  0x0804b828, 0x08053e78, 0x081a1020, 0x081a1030, 0x081a1034, 0x081a1028, 0x081a1024, 0x083a695c,
                  0x08053850, 0x08050d40, 0x082364a4},
    },
    {
        // IQ Paradise Part 4 (IQ乐园 Part 4, EZ Touch V306, China, 2008,
        // about 45 games): as EZ Touch above, its Durango library and
        // globals found by EZ Touch's code (stripped).
        .crc32 = IQ_PARADISE_4_IGS,
        .fileCrc32 = 0xd84c7b0b,
        .frameWidth = 640,
        .frameHeight = 480,
        .a27Rom = "roms/szz_v116cn.rom", // EZ Touch's (MAME's eztouch names), encrypted
        .a27Crypt = {{7, 10, 17, 0xfd}, {2, 9, 16, 0x10}, {4, 5, 17, 0x02}, {1, 6, 9, 0xf7}, {0, 7, 17, 0xc0}, {2, 13, 16, 0xfd}, {0, 8, 15, 0x3f}, {3, 9, 16, 0x10}},
        .a27InternalRom = "roms/szz_027a.rom",
        .a27Eeprom = "a27eeprom.bin",
        .a27RawWindow = 3,
        .a27Touch = 1,
        .a27TouchCalibration = 0x0848c190,
        .a27Matrix = 4,
        // its board version check (0x080794fc: its board's version / 100
        // must be 3; here EZ Touch's board ROM): both its requests kept
        // (the link's scrambling follows them), their answers taken
        .a27CodePatches = {0x08079583, 0xeb,                               // je -> jmp
                           0x08079592, 0x39, 0x08079593, 0xdb, 0x08079594, 0x90}, // cmp %ebx,%ebx
        .geode = {0x08050c78, 0x0804c450, 0, 0x0804c620, 0x0804bef8, 0x0804a4c4, 0x0804a2d4, 0x0804a2a0,
                  0x0804ae2c, 0x0804ae3c, 0x0804ae6c, 0x0804aea4, 0x0804aeb4, 0x0804af40, 0x0804b778, 0x0804b958,
                  0x0804bb1c, 0x080547fc, 0x08398020, 0x08398030, 0x08398034, 0x08398028, 0x08398024, 0x088540fc,
                  0x080541d4, 0x08051034, 0x08432de4},
    },
    {
        // IQ Paradise 2008 (IQ乐园 2008, M408CNC, China, 2008, about 45
        // games): as EZ Touch, on a Geode LX, its DirectDraw layer on AMD's
        // Cimarron (stripped; its functions found from Cimarron's source),
        // glibc built.
        .crc32 = IQ_PARADISE_2008_IGS,
        .fileCrc32 = 0xdbcb68df,
        .biosCheck = 0x080b5f50, // (asked for board 6)
        .frameWidth = 640,
        .frameHeight = 480,
        .a27Rom = "roms/iqparadise2008_eprom.bin", // decrypted
        .a27InternalRom = "roms/iqparadise2008_internal_rom.bin",
        .a27Eeprom = "a27eeprom.bin",
        .a27RawWindow = 4,
        .a27ComPort = {0x087ff644, 0x08605f60},
        .a27Touch = 1,
        .a27TouchCalibration = 0x085ac770,
        .a27Matrix = 4,
        .cimarron = {
            [IGS_CIM_INIT] = 0x08055f00,
            [IGS_CIM_GP_PTR] = 0x084cae04,
            [IGS_CIM_FB_PTR] = 0x084cae08,
            [IGS_CIM_CMD_BASE_PTR] = 0x084cae0c,
            [IGS_CIM_VID_PTR] = 0x084cae14,
            [IGS_CIM_VIP_PTR] = 0x084cae18,
            [IGS_CIM_VG_PTR] = 0x084cae1c,
            [IGS_CIM_BASES] = 0x085433fc,
            [IGS_CIM_VMM_SIZE] = 0x08543414,
            [IGS_CIM_SET_MODE] = 0x0804d200,
            [IGS_CIM_SET_PITCH] = 0x0804f330,
            [IGS_CIM_GET_PITCH] = 0x08050db0,
            [IGS_CIM_SET_OFFSET] = 0x0804f2f0,
            [IGS_CIM_WAIT_VBLANK] = 0x0804f610,
            [IGS_CIM_SET_BPP] = 0x08049db0,
            [IGS_CIM_DECLARE_BLT] = 0x08049e40,
            [IGS_CIM_WRITE_PARAMETERS] = 0x0804a010,
            [IGS_CIM_SET_RASTER_OPERATION] = 0x0804a040,
            [IGS_CIM_SET_ALPHA_OPERATION] = 0x0804a0b0,
            [IGS_CIM_SET_SOLID_PATTERN] = 0x0804a150,
            [IGS_CIM_SET_SOURCE_TRANSPARENCY] = 0x0804a440,
            [IGS_CIM_SET_STRIDES] = 0x0804a670,
            [IGS_CIM_SET_SOURCE_FORMAT] = 0x0804a6a0,
            [IGS_CIM_PATTERN_FILL] = 0x0804a6d0,
            [IGS_CIM_SCREEN_TO_SCREEN] = 0x0804a790,
            [IGS_CIM_SCREEN_TO_SCREEN_CONVERT] = 0x0804a9a0,
            [IGS_CIM_COLOR_BITMAP_TO_SCREEN] = 0x0804aae0,
            [IGS_CIM_COLOR_CONVERT] = 0x0804ae60,
            [IGS_CIM_MONO_BITMAP_TO_SCREEN] = 0x0804b790,
            [IGS_CIM_REFRESH] = 0x0805a8c0,
            [IGS_CIM_DD] = 0x084caed8,
        },
    },
    {
        // IQnet (M106CNC, Ez-Net, 2011): IQ Paradise 2008 online, the same
        // Geode GX3 platform and A27 board (answered at its port, no ROM on
        // its disk); addresses re-found from IQ Paradise 2008's by byte match.
        .crc32 = IQNET_IGS,
        .fileCrc32 = 0x76449e9a,
        .biosCheck = 0x080c4a00, // (asked for board 6)
        .frameWidth = 800,
        .frameHeight = 600,
        .a27Rom = "roms/iqnet_eprom.bin", // (none: the board answered here)
        .a27Eeprom = "a27eeprom.bin",
        .a27RawWindow = 4,
        .a27ComPort = {0x09b0fe84, 0x08b3fe80},
        .a27Touch = 1,
        .a27TouchCalibration = 0x08ae2f90,
        .a27Matrix = 4,
        .cimarron = {
            [IGS_CIM_INIT] = 0x08061050,
            [IGS_CIM_GP_PTR] = 0x089d1cd8,
            [IGS_CIM_FB_PTR] = 0x089d1cdc,
            [IGS_CIM_CMD_BASE_PTR] = 0x089d1ce0,
            [IGS_CIM_VID_PTR] = 0x089d1ce8,
            [IGS_CIM_VIP_PTR] = 0x089d1cec,
            [IGS_CIM_VG_PTR] = 0x089d1cf0,
            [IGS_CIM_BASES] = 0x08a4bb5c,
            [IGS_CIM_VMM_SIZE] = 0x08a4bb74,
            [IGS_CIM_SET_MODE] = 0x08058350,
            [IGS_CIM_SET_PITCH] = 0x0805a480,
            [IGS_CIM_GET_PITCH] = 0x0805bf00,
            [IGS_CIM_SET_OFFSET] = 0x0805a440,
            [IGS_CIM_WAIT_VBLANK] = 0x0805a760,
            [IGS_CIM_SET_BPP] = 0x08054f00,
            [IGS_CIM_DECLARE_BLT] = 0x08054f90,
            [IGS_CIM_WRITE_PARAMETERS] = 0x08055160,
            [IGS_CIM_SET_RASTER_OPERATION] = 0x08055190,
            [IGS_CIM_SET_ALPHA_OPERATION] = 0x08055200,
            [IGS_CIM_SET_SOLID_PATTERN] = 0x080552a0,
            [IGS_CIM_SET_SOURCE_TRANSPARENCY] = 0x08055590,
            [IGS_CIM_SET_STRIDES] = 0x080557c0,
            [IGS_CIM_SET_SOURCE_FORMAT] = 0x080557f0,
            [IGS_CIM_PATTERN_FILL] = 0x08055820,
            [IGS_CIM_SCREEN_TO_SCREEN] = 0x080558e0,
            [IGS_CIM_SCREEN_TO_SCREEN_CONVERT] = 0x08055af0,
            [IGS_CIM_COLOR_BITMAP_TO_SCREEN] = 0x08055c30,
            [IGS_CIM_COLOR_CONVERT] = 0x08055fb0,
            [IGS_CIM_MONO_BITMAP_TO_SCREEN] = 0x080568e0,
            [IGS_CIM_REFRESH] = 0x08066390,
            [IGS_CIM_DD] = 0x089d1db8,
        },
    },
    {
        // Percussion Master Kids M105CN (2005, pkids of 2006-01-12): the A27
        // board on /dev/pccard0, as Rock Fever 4's; its external ROM
        // decrypted in the dump (whole), its internal ROM Rock Fever 4's
        // with its key; uClibc built (glibc with runtime/'s libc.so.0),
        // SDL 1.2 imported.
        .crc32 = PERCUSSION_MASTER_KIDS_IGS,
        .fileCrc32 = 0x5f8a7c44,
        .frameWidth = 640,
        .frameHeight = 480,
        .a27Rom = "roms/pmkids_eprom.bin", // decrypted
        .a27InternalRom = "roms/pmkids_internal_rom.bin",
        .a27Eeprom = "a27eeprom.bin",
        // (its reply's place: 1 KiB pages and words)
        .a27RawWindow = 2,
        // its internal ROM's identity services (0x0800fe08), Rock Fever 4's
        // internal ROM's
        .a27RomPatches = {0xfe08, 0x318, 0xfe0c, 0x324, 0xfe10, 0x330},
        .a27Matrix = 3,
        // its Geode GX2 (igsGeode.c)
        .geode = {0x08071f48, 0x08077184, 0x08078b94, 0x08077344, 0x08076c40, 0x08075214, 0x08075024, 0x08074ff0,
                  0x08075b7c, 0x08075b8c, 0x08075bbc, 0x08075bf4, 0x08075c04, 0x08075c90, 0x080764c0, 0x080766a0,
                  0x08076864, 0x0804bb00, 0x08097140, 0x08097150, 0x08097154, 0x08097148, 0x08097144, 0x08485a78,
                  0x0804d894, 0x08072254, 0x08485984},
    },
    {
        // Percussion Master (2004): the A27 board on /dev/pccard0, its
        // external ROM's first 512 KiB decrypted beforehand (Percussion
        // Master Plus's key: its internal ROM too), SDL 1.2 imported.
        .crc32 = PERCUSSION_MASTER_IGS,
        .fileCrc32 = 0xffe94fb2,
        // its static SDL 1.2's SDL_SetVideoMode: full screen at the
        // screen's size, the picture scaled (no mode switch)
        .setVideoMode = 0x080d2330,
        .frameWidth = 640,
        .frameHeight = 480,
        .a27Rom = "roms/pm_eprom.bin", // encrypted
        .a27Crypt = {{0, 7, 10, 0xf3}, {0, 3, 14, 0xc0}, {0, 4, 5, 0x0c}, {1, 6, 9, 0xf7}, {0, 1, 2, 0x00}, {2, 13, 17, 0xfd}, {11, 12, 16, 0xef}, {0, 5, 11, 0xc0}},
        .a27XorUpload = 0x1b4,
        .a27InternalRom = "roms/pm_internal_rom.bin",
        .a27RawWindow = 1,
        // (its board PLX-linked, as Percussion Master 2's)
        .a27PlxBoard = 1,
        // the drums on the switch matrix (Percussion Master 2008's)
        .a27Matrix = 1,
    },
    {
        // Percussion Master 2 (2003): the A27 board, its external ROM in
        // roms/ (its first 512 KiB decrypted beforehand, as Rock Fever
        // 4's dump ships it; the charts above are plain).
        .crc32 = PERCUSSION_MASTER_2_IGS,
        .fileCrc32 = 0xb5496bc9,
        // its static SDL 1.2's SDL_SetVideoMode: full screen at the
        // screen's size, the picture scaled (no mode switch)
        .setVideoMode = 0x08101e70,
        .frameWidth = 640,
        .frameHeight = 480,
        .a27Rom = "roms/pm2_eprom.bin", // encrypted
        .a27Crypt = {{0, 1, 7, 0x0f}, {0, 3, 14, 0xc0}, {0, 4, 5, 0x0c}, {0, 1, 6, 0x3f}, {0, 1, 2, 0x00}, {0, 2, 13, 0xf3}, {11, 12, 16, 0xef}, {0, 5, 11, 0xc0}},
        .a27XorUpload = 0x1b4,
        // (none dumped: Rock Fever 4's, the game's own xor table in it)
        .a27InternalRom = "roms/pm2_internal_rom.bin",
        // its PLX SDK (PlxPciDeviceOpen, PlxPciBarMap, chip type, interrupt,
        // close, register read) and doorbell
        .a36PlxOpen = 0x081419c0,
        .a36PlxBarMap = 0x08141e00,
        .a36PlxDone = {0x081413b0, 0x081414c0, 0x08141b20, 0x081423a0},
        .a36PlxDoorbell = 0x08083700,
        // about 30 of its 48 songs' music is missing from the dumps around
        .songList = 0x0809c650,
        .songCharts = 0x083a1500,
    },
    {
        // Percussion Master Plus (2006): as Percussion Master 2.
        .crc32 = PERCUSSION_MASTER_PLUS_IGS,
        .fileCrc32 = 0x851fa679,
        // its SDL 1.2 linked in (its symbols exported, the calls its own):
        // SDL_SetVideoMode, full screen at the screen's size, scaled
        .setVideoMode = 0x08110820,
        .frameWidth = 640,
        .frameHeight = 480,
        .a27Rom = "roms/pmplus_eprom.bin", // encrypted
        .a27Crypt = {{0, 7, 10, 0xf3}, {0, 3, 14, 0xc0}, {0, 4, 5, 0x0c}, {1, 6, 9, 0xf7}, {0, 1, 2, 0x00}, {2, 13, 17, 0xfd}, {11, 12, 16, 0xef}, {0, 5, 11, 0xc0}},
        .a27XorUpload = 0x1b4,
        // (none dumped: Rock Fever 4's, the game's own xor table in it)
        .a27InternalRom = "roms/pmplus_internal_rom.bin",
        .a36PlxOpen = 0x0814f300,
        .a36PlxBarMap = 0x0814f740,
        .a36PlxDone = {0x0814ecf0, 0x0814ee00, 0x0814f460, 0x0814fce0},
        .a36PlxDoorbell = 0x0808ef25,
    },
    {
        // We Dancing Online 2 (2009): SDL 1.2 imported, its IGS036 board
        // answered at its mailbox (its symbols kept).
        .crc32 = WE_DANCING_ONLINE_2_IGS,
        .fileCrc32 = 0x20c322b3,
        .frameWidth = 848,
        .frameHeight = 480,
        // hPCICardOpen, pcicard_vPciCardWrite, pcicard_vPciCardRead, the
        // payload, main_iPrintf, main_iSystemExit, procect_pvRc4malloc,
        // m_pcDatatemp
        .wedoBoard = {0x0807b8e0, 0x0807b790, 0x0807b7d0, 0x0877f548, 0x08056dc0, 0x08056dd0, 0x0807d440, 0x0877f3e8},
        // its online service (210.5.22.168:10000), answered in the loader
        .online = IGS_ONLINE_WEDO,
        .onlineApi = wedoOnlineApi,
    },
    {
        // Go Go Ball 2 DX (GoGoBall2-E2000-v1-e63, 2008): balls thrown at
        // the screen, seen by the board's infrared sensors (a light gun
        // here); static SDL 1.2, GL imported, its A27 board answered at
        // its mailbox (igsGgb.c).
        .crc32 = GO_GO_BALL_2_DX_IGS,
        .fileCrc32 = 0xfe8758a6,
        .rootPath = "/GoGoBall2",
        .dataDirs = {"/rf_data", NULL},
        .biosBoard = 5,
        .biosCheck = 0x081a1b10,
        .setVideoMode = 0x08163cc0,
        .frameWidth = 800,
        .frameHeight = 600,
        // the card's open, pcicard_vPciCardWrite, pcicard_vPciCardRead, the payload
        .ggbBoard = {0x0806ad40, 0x0806a8a0, 0x0806a960, 0x08582108},
    },
    {
        .crc32 = SPEED_DRIVER_2_IGS,
        .fileCrc32 = 0x8f4020d5,
        .dataDirs = {"/data", NULL},
        .frameWidth = 640,
        .frameHeight = 480,
        .sd2Rom = "roms/sd2_eprom.bin", // decrypted
    },
    {
        // Speed Rider (M109): the cabinet runs from bin_linux/ (its Ogre and
        // plugins there), beside data/ and its save partition (/rewrite).
        .crc32 = SPEED_RIDER_IGS,
        .fileCrc32 = 0x2770c27e,
        .besideDirs = {"/rewrite", NULL},
        .frameWidth = 848,
        .frameHeight = 480,
        .sr1Rom = "../roms/sr_eprom.bin", // decrypted
        .ogreConfig = "../data/Ogre.cfg",
        .ogreAutoTextureMatrix = 0x400,
    },
    {
        // Speed Driver 3 (2010): the A36 board, its firmware in the dump's
        // roms/ (the packager's game/).
        .crc32 = SPEED_DRIVER_3_IGS,
        .fileCrc32 = 0x760014aa,
        .arguments = "24836 7056 3728",
        .frameWidth = 1360,
        .frameHeight = 768,
        .a36Rom = "roms/sd3_eprom.bin",
#ifdef _WIN32
        // The dump's libcasmcard (the packager's virtual reader) makes Linux
        // system calls of its own (int 0x80): on Windows, Hero of Robots'
        // stand-in (igsCard.c: a reader, no card; the no-card route).
        .casCard = 1,
#endif
        .a36Idle = {0x10002798, 0x100027ac},
        .a36Loader = {0x08fffc00, 0x09000310, 0x08fffbc0, 0x08fffc70},
        .a36ReplyPublish = 0x08b9ccb1,
        .oisScanJoys = 0x08ccb0c0,
        .luabindGetErrorCallback = 0x08cbaea0,
        .luaToLString = 0x08c81fe0,
        .luaPCall = 0x08c80000,
        .serialIo = {0x08aa8e80, 0x08aa9390, 0x08aaa8b0, 0x08aa9690},
        .ogreAutoTextureMatrix = 0x4c0,
    },
    {
        // Speed Driver 4 (olympus, UPX unpacked): Speed Driver 3's cabinet
        // and A36 board; its firmware, embedded in olympus, decrypted to
        // game/roms (tools/igs036-firmware.py).
        .crc32 = SPEED_DRIVER_4_IGS,
        .fileCrc32 = 0x7c88fcdb,
        .arguments = "24636 9344 2016",
        .frameWidth = 1366,
        .frameHeight = 768,
        .a36Rom = "olympus", // its embedded firmware
        .a36RomOffset = 0xfe8600,
        .a36RomFpgaMask = speedDriver4A36Mask,
        .a36RomKey = speedDriver4A36Key,
        .a36Loader = {0x088bfa40, 0x088bfad0, 0x088bfa00, 0x088bfca0},
        .a36Idle = {0x100029f0, 0x10002a04},
        .a36ReplyPublish = 0x08719301,
        // Speed Rider 2's internal-ROM services, another SRAM table
        .a36Services = 0x0200f300,
        .oisScanJoys = 0x08808500,
        .luabindGetErrorCallback = 0x087f7940,
        .luaToLString = 0x08792600,
        .luaPCall = 0x0878fb50,
        .serialIo = {0x08611940, 0x08611ad0, 0x086154e0, 0x08611840},
        // found from the scripts (frequency analysis, as Speed Rider 2's)
        .a36CipherMask = {0xd0, 0x5e, 0x9a, 0xbf, 0xd7, 0xd2, 0xb8, 0x15,
                          0x92, 0x1d, 0x58, 0x85, 0x63, 0xb0, 0xe4, 0x9b},
        .a36CipherChunkMasks = sd4ChunkMasks,
        .a36CipherChunks = sizeof(sd4ChunkMasks) / sizeof(sd4ChunkMasks[0]),
    },
    {
        // Power Truck (pt): Speed Driver 3's cabinet and A36 board, run from
        // The packager's game/ beside ../data; its firmware in roms/.
        .crc32 = POWER_TRUCK_IGS,
        .fileCrc32 = 0x699ae32a,
        .arguments = "25020 7056 10080",
        .frameWidth = 1366,
        .frameHeight = 768,
        .a36Rom = "pt", // its embedded firmware
        .a36RomOffset = 0x20d25c0,
        .a36RomFpgaMask = powerTruckA36Mask,
        .a36RomKey = powerTruckA36Key,
        .a36Loader = {0x098b51f0, 0x098b5430, 0x098b5270, 0x098b5b30},
        .a36Idle = {0x1000288c, 0x100028a0},
        // Speed Rider 2's internal-ROM services and table
        .a36Services = 0x0200f000,
        .oisScanJoys = 0x09580ee0,
        .luabindGetErrorCallback = 0x09570b70,
        .luaToLString = 0x09551820,
        .luaPCall = 0x0954f820,
        .luabindByteCastFailed = 0x08daf9c4,
        .serialIo = {0x0930e2c6, 0x0930e0fc, 0x0931042c, 0x0930dab4},
        .serialIoGearLever = 1,
        .ogreAutoTextureMatrix = 0x4c0,
        .ogreKeepArchives = 1,
        // found from the scripts (frequency analysis, as Speed Rider 2's)
        .a36CipherMask = {0xe6, 0x88, 0x37, 0xed, 0x73, 0x50, 0xdc, 0xfe,
                          0x4f, 0x16, 0xef, 0x54, 0xd2, 0x3b, 0x10, 0x7e},
    },
    {
        // Power Truck S: Power Truck's newer version, its pt repaired
        // (tools/igs-pts-repair.py: the packager stripped its imports); its
        // firmware another build, with Speed Driver 4's internal-ROM table.
        .crc32 = POWER_TRUCK_S_IGS,
        .fileCrc32 = 0xb450a566,
        .arguments = "24828 7056 10080",
        .frameWidth = 1366,
        .frameHeight = 768,
        .a36Rom = "pt", // its embedded firmware
        .a36RomOffset = 0x20e65c0,
        .a36RomFpgaMask = powerTruckSA36Mask,
        .a36RomKey = powerTruckSA36Key,
        .a36Loader = {0x098b8a30, 0x098b8f60, 0x098b8aa0, 0x098b9900},
        .a36Idle = {0x1000122c, 0x10001234},
        .a36Services = 0x0200f300,
        .oisScanJoys = 0x095845b0,
        .luabindGetErrorCallback = 0x09574240,
        .luaToLString = 0x09554ef0,
        .luaPCall = 0x09552ef0,
        .luabindByteCastFailed = 0x08db5d08,
        .serialIo = {0x09310bae, 0x093109e4, 0x09312d14, 0x0931039c},
        .serialIoGearLever = 1,
        .ogreAutoTextureMatrix = 0x4c0,
        // found from the scripts (frequency analysis, as Power Truck's)
        .a36CipherMask = {0xd6, 0x9c, 0xa4, 0x6f, 0x70, 0x38, 0xc5, 0x5f,
                          0xd6, 0x2b, 0x3b, 0x94, 0x13, 0x21, 0xb6, 0x3c},
    },
    {
        // Percussion Master 2008 (PM2008v2, the prepared package): an IGS036
        // behind a PLX9030 (its PC side's names say A27), its decrypted
        // firmware and its internal ROM; run from game/.
        .crc32 = PERCUSSION_MASTER_2008_IGS,
        .fileCrc32 = 0x8567b838,
        // its SDL 1.2's SDL_SetVideoMode (full screen: the X server
        // switched to 640x480, and left so)
        .setVideoMode = 0x08121830,
        .frameWidth = 640,
        .frameHeight = 480,
        .a36Rom = "roms/pm2008_eprom.bin",
        .a36InternalRom = "roms/pm2008_internal_rom.bin",
        // its PLX SDK: PlxPciDeviceOpen, PlxPciBarMap; chip type,
        // PlxPciDeviceClose, the interrupt and register calls; the doorbell
        .a36PlxOpen = 0x08161440,
        .a36PlxBarMap = 0x08161880,
        .a36PlxDone = {0x08160e30, 0x08160f40, 0x081615a0, 0x08161e20},
        .a36PlxDoorbell = 0x080983bd,
        // Its attract loop starts its card reader's timer in its mode 1 only,
        // but stops and reads it whenever the reader is there: else with the
        // stack's leftover as its index (a crash on Windows, the loader's
        // reader there). Started whenever the reader is there (jne -> nops).
        .a27CodePatches = {0x080a5aab, 0x90, 0x080a5aac, 0x90},
    },
    {
        // Rock Fever 5 (RF5v2): the same board and cabinet; its doorbell
        // writes 1. Its package has no internal ROM: Percussion Master
        // 2008's.
        .crc32 = ROCK_FEVER_5_IGS,
        .fileCrc32 = 0x39386fac,
        .setVideoMode = 0x08150c70,
        .frameWidth = 640,
        .frameHeight = 480,
        .a36Rom = "roms/rf5_eprom.bin",
        .a36PlxOpen = 0x081903b0,
        .a36PlxBarMap = 0x081907f0,
        .a36PlxDone = {0x0818fda0, 0x0818feb0, 0x08190510, 0x08190d90, 0x08190e00},
        .a36PlxDoorbell = 0x080978d7,
        .a36PlxFind = 0x080976b0,
        .a36Rf5Services = 1,
        .a36PlxDoorbellByte = 1,
    },
    {
        // Fish Hunter SKL 2 (FHSKLv2-8p, 2012): the E2200, its A36 board's
        // firmware embedded in the executable (decrypted to roms/ by
        // tools/igs036-firmware.py), its dongle's API linked in.
        .crc32 = FISH_HUNTER_SKL2_IGS,
        .fileCrc32 = 0x12dbf836,
        .rootPath = "/FishSKLv2-8p",
        .dataDirs = {NULL},
        // its picture, scaled to a larger screen
        .frameWidth = 1280,
        .frameHeight = 720,
        .a36Rom = "FHSKLv2-8p", // its embedded firmware
        .a36RomOffset = 0x29cd20,
        .a36RomFpgaMask = fishHunterSkl2A36Mask,
        .a36RomKey = fishHunterSkl2A36Key,
        // the upload (P2A_LoaderAdv_iLoadData's of a buffer)
        .a36Loader = {0, 0, 0, 0x08095940},
        .a36Sdl = 1,
        // Speed Driver 4's internal-ROM services and table
        .a36Services = 0x0200f300,
        // the control board, on USART1
        .a36Stm32Usart = 2,
        .a36FishBoard = 1,
        // the upload's header (the firmware checks it at start)
        .a36Project = "FishHunterSKL28P",
        .a36ProjectArea = "FishSKL28P_E2200",
        .a36ProjectVersion = 0x24 << 5 | 2,
        // the assets' (the mask from their known plaintext, moved as the
        // cipher's bits are: the game asks for encryption)
        .a36CipherMask = {0xe4, 0xe1, 0x5d, 0x82, 0xe5, 0xa6, 0x01, 0x28,
                          0xfe, 0x7b, 0x75, 0x1a, 0x34, 0xd1, 0xd7, 0xbd},
        .soundLoad = 0x08064450,
        .soundSlot = 0x08064180,
        .soundRead = 0x080678c0,
        .soundTable = 0x084800c8,
        .haspApi = {0x08214880, 0x08214820, 0x08213750, 0x082136a0, 0x08214700, 0x08214780},
        .haspFile = 0xfff5,
        .haspMemory = fishHunterHasp,
        .haspMemorySize = sizeof(fishHunterHasp),
    },
    {
        // Ocean Party (OceanParty, 2011): the E2100, its A36 board's firmware
        // embedded in the executable (0x08257c00, decrypted to roms/ by
        // tools/igs036-firmware.py; the game reads asic36.bin, then sends
        // the embedded one).
        .crc32 = OCEAN_PARTY_IGS,
        .fileCrc32 = 0x16a7235e,
        .rootPath = "/OceanParty",
        .dataDirs = {NULL},
        .a36Rom = "OceanParty", // its embedded firmware
        .a36RomOffset = 0x20fc00,
        .a36RomFpgaMask = oceanPartyA36Mask,
        .a36RomKey = oceanPartyA36Key,
        // the upload (P2A_LoaderAdv_iLoadData's of a buffer)
        .a36Loader = {0, 0, 0, 0x082152e0},
        .a36Sdl = 1,
        // the internal ROM's services' table (0x1001cb30 calls it)
        .a36Services = 0x0200f000,
        // all OFF: switch 1 the gold shark mode (ON: the overlord shark's)
        .a36E2100Dips = 1,
        // 65 MHz (the firmware's baud rates, 0x10014530)
        .a36TimerClock = 65000000,
        // its main loop polls (no idle loop): its time kept to the clock
        .a36CatchUp = 1,
        // the control board (RS485), on USART0
        .a36Stm32Usart = 1,
        .a36FishBoard = 4,
        // the assets' (the encrypted zero block, moved as the cipher's bits
        // are: the game asks for encryption)
        .a36CipherMask = {0x5b, 0xc9, 0x59, 0x14, 0x4a, 0xe9, 0x34, 0x11,
                          0x30, 0xbe, 0x78, 0x37, 0xef, 0xec, 0x78, 0x93},
    },
    {
        // Demon Hunter (zombie, M202CN, 2011): the E2100, its A36 board's
        // firmware embedded in the executable (0x08246be0, decrypted to
        // roms/; the asic36.bin beside it unused).
        .crc32 = DEMON_HUNTER_IGS,
        .fileCrc32 = 0xd3ab8aa8,
        .rootPath = "/Zombie",
        .dataDirs = {NULL},
        // its picture: 1280x720, whatever the screen
        .frameWidth = 1280,
        .frameHeight = 720,
        .a36AsksScreen = 1,
        .a36Rom = "zombie", // its embedded firmware
        .a36RomOffset = 0x1febe0,
        .a36RomFpgaMask = demonHunterA36Mask,
        .a36RomKey = demonHunterA36Key,
        // the upload (P2A_LoaderAdv_iLoadData's of a buffer)
        .a36Loader = {0, 0, 0, 0x0808a040},
        .a36Sdl = 1,
        // the internal ROM's services' table (0x1001236c)
        .a36Services = 0x0200f000,
        .a36TimerClock = 65000000,
        .a36CatchUp = 1,
        // the assets' (the encrypted zero block, moved as the cipher's bits
        // are: the game asks for encryption)
        .a36CipherMask = {0x42, 0x44, 0x1f, 0xc3, 0xdb, 0x08, 0xf3, 0x47,
                          0xe1, 0x25, 0xb1, 0xe6, 0xd1, 0xf1, 0xc3, 0x26},
        // its sound loader takes the size before its reader gives it (as
        // Fish Hunter SKL 2's): replaced
        .soundLoad = 0x080630f0,
        .soundSlot = 0x08062e10,
        .soundRead = 0x08066490,
        .soundTable = 0x083dea88,
        // the control board (RS485)
        .a36Stm32Usart = 2,
        .a36FishBoard = 5,
    },
    {
        // Scratch (SWIN, M101CN, 2011): the E2100, its A36 board's firmware
        // embedded in the executable (0x0817e900, decrypted to roms/; the
        // asic36.bin beside it unused); its Flash pictures and Ogg sounds
        // plain.
        .crc32 = SCRATCH_IGS,
        .fileCrc32 = 0x31b33103,
        .rootPath = "/Scratch",
        .dataDirs = {NULL},
        // its picture
        .frameWidth = 1920,
        .frameHeight = 1080,
        .a36Rom = "SWIN", // its embedded firmware
        .a36RomOffset = 0x135900,
        .a36RomFpgaMask = scratchA36Mask,
        .a36RomKey = scratchA36Key,
        // the upload (P2A_LoaderAdv_iLoadData's of a buffer)
        .a36Loader = {0, 0, 0, 0x0814e620},
        .a36Sdl = 1,
        // its picture shader's "precision lowp float;"
        .glesPrecision = {0x0815ebb8},
        // the control board (RS485), Demon Hunter's (its fire button takes
        // a ticket: no free play)
        .a36Stm32Usart = 2,
        .a36FishBoard = 6,
        // its lamp board, on the PC's /dev/ttyS0
        .ttyZero = 1,
        // the internal ROM's services' table (0x1000f300)
        .a36Services = 0x0200f000,
        .a36TimerClock = 65000000,
        .a36CatchUp = 1,
    },
    {
        // SangoMario (2011): the E2100, never dumped: carved from the older
        // filesystem in Westtrip MD018CN's free space. Its A36 board's
        // firmware embedded in the executable (0x082a2020, decrypted to
        // roms/; the asic36.bin beside it another game's).
        .crc32 = SANGO_MARIO_IGS,
        .fileCrc32 = 0x93fd12a5,
        .rootPath = "/SangoMario",
        .dataDirs = {NULL},
        // its lost banks (the loading screen, the twelve wins' animations):
        // the test mark, as the game cannot start without them
        .lostFiles = {"action/Loading.rom", "action/Award", NULL},
        .lostStandIn = "action/TestMark.rom",
        .a36Rom = "SangoMario", // its embedded firmware
        .a36RomOffset = 0x259020,
        .a36RomFpgaMask = sangoMarioA36Mask,
        .a36RomKey = sangoMarioA36Key,
        // the upload (P2A_LoaderAdv_iLoadData's of a buffer)
        .a36Loader = {0, 0, 0, 0x08246af0},
        .a36Sdl = 1,
        .a36Services = 0x0200f000,
        .a36TimerClock = 65000000,
        .a36CatchUp = 1,
        // the assets' (the encrypted zero block, moved as the cipher's bits
        // are: the game asks for encryption)
        // (the same as the firmware's upload's)
        // the six seats' control board (RS485, Ocean Party's frames), on
        // USART0
        .a36Stm32Usart = 1,
        .a36FishBoard = 11,
        .a36CipherMask = {0xca, 0x9d, 0x12, 0xa3, 0x6b, 0x53, 0xae, 0xd1,
                          0x9a, 0xab, 0xba, 0xbf, 0xbd, 0x44, 0x78, 0x69},
    },
    {
        // Crazy Shoot (CrazyShoot, 2013): the E2100, a Unity 4.1 player run
        // from the dump's game/ (its ShootRope_Data also as
        // CrazyShoot_Data, the cabinet's link); its A36 board's firmware
        // (the plugin's A36ROM image, decrypted to roms/) and upload, and
        // the HASP dongle's API, in its plugin libPcShareram.so.
        .crc32 = CRAZY_SHOOT_IGS,
        .fileCrc32 = 0x0f8f5ede,
        .rootPath = "/CrazyShoot",
        .dataDirs = {NULL},
        .frameWidth = 1920,
        .frameHeight = 1080,
        .a36Rom = "CrazyShoot_Data/Plugins/libPcShareram.so", // its embedded firmware
        .a36RomOffset = 0xcf500,
        .a36RomFpgaMask = crazyShootA36Mask,
        .a36RomKey = crazyShootA36Key,
        .a36Library = "libPcShareram.so",
        // its I/O board, on USART1
        .a36Stm32Usart = 2,
        .a36FishBoard = 8,
        // the internal ROM's services (Speed Driver 4's table)
        .a36Services = 0x0200f300,
        // the upload's header (the firmware checks it at start, 0x1000ac2c)
        .a36Project = "CrazyShootCN",
        .a36ProjectArea = "CrazyShootCN_E21",
        .a36ProjectVersion = 0x2e << 5 | 1,
        .haspFile = 0xfff5,
        .haspMemory = crazyShootHasp,
        .haspMemorySize = sizeof(crazyShootHasp),
    },
    {
        // Hero of Robots (child_linux, M100FA): the E2100, Ogre; its A36
        // board's firmware embedded in the executable (0x09d45d80, decrypted
        // to ../roms/), run from the dump's game/exe.
        .crc32 = HERO_OF_ROBOTS_IGS,
        .fileCrc32 = 0xd1319e55,
        .rootPath = "/Robots",
        .dataDirs = {NULL},
        .frameWidth = 1280,
        .frameHeight = 720,
        .a36Rom = "child_linux", // its embedded firmware
        .a36RomOffset = 0x1cfcd80,
        .a36RomFpgaMask = heroOfRobotsA36Mask,
        .a36RomKey = heroOfRobotsA36Key,
        // the upload (P2A_Loader iInit, iReset, iUnInit, LoaderAdv
        // iLoadDataPointer, iWaitINT: the board's link set up before it)
        .a36Loader = {0x098ef8ba, 0x098efaf6, 0x098ef952, 0x098f098e, 0x098efed4},
        // its firmware's RAM: up to 0x20ff0a94
        .a36RamSize = 0x1000000,
        .a36ExtSramSize = 0x1000000,
        // its card reader: there, no card in it
        .casCard = 1,
        // the operator's chip (prepaid plays): there, with credit
        .casChip = {0x08cd9b40, 0x08cd6800},
        // its card dispenser and QR scanner, on serial ports
        .rs232Initialize = 0x089208f0,
        .rs232Dispenser = {0x0884a540, 0x0884b810},
        .rs232Qr = {0x08917a20, 0x08918df0},
        // its I/O board, on USART1 (the game's packets relayed)
        .a36Stm32Usart = 2,
        .a36FishBoard = 7,
        .a36Stm32ByteCycles = 8600,
        .a36Services = 0x0200f000,
        .loadingEnds = 0x088248c0,
        // (timers on the 20 MHz default: its watchdog's 10000 ticks outlast
        // the loading screen, its LED blinks at 1 Hz)
    },
    {
        // MuziBox (mb, the prepared package): the A36 board, run from game/
        // (its relative paths), its firmware in roms/.
        .crc32 = MUZIBOX_IGS,
        .fileCrc32 = 0x233690da,
        .a36Rom = "mb", // its embedded firmware
        .a36RomOffset = 0x4d45c0,
        .a36RomFpgaMask = muziBoxA36Mask,
        .a36RomKey = muziBoxA36Key,
        // P2A_Loader iInit, iReset, iUnInit, LoaderAdv iLoadDataPointer (its
        // embedded firmware), the wait
        .a36Loader = {0x0847befa, 0x0847c136, 0x0847bf92, 0x0847cfce, 0x0847c514},
        .a36Sdl = 1,
        .a36FrameTurn = 1,
        .a36Offline = 1,
        // isDefaultStoreName (storeName from info/setting.cfg starts with
        // "MuziBox"): not, booting to attract
        .returnZero = 0x081d5a60,
        // its I/O board (switches, lamps) on USART1
        .a36Stm32Usart = 2,
        .a36FishBoard = 2,
        // Speed Rider 2's internal-ROM services and table
        .a36Services = 0x0200f000,
        // its scripts' (Lua 5.1 bytecode: from opening.mba's header), moved
        // as the cipher's bits are: the game asks for encryption
        .a36CipherMask = {0x04, 0x1b, 0x59, 0x25, 0xbb, 0xc4, 0x26, 0xdf,
                          0x50, 0x7f, 0x76, 0x15, 0xc4, 0x61, 0xec, 0x7c},
    },
    {
        // Percussion Master 3 (pm3, the prepared package): the A36 board,
        // Ogre 1.6.1; run from game/exe beside ../data, ../media and
        // ../rewrite, its firmware in game/roms.
        .crc32 = PERCUSSION_MASTER_3_IGS,
        .fileCrc32 = 0x841880de,
        // its online service (pm3.igs-game.com, rewrite/netGame.cfg), answered in the loader
        .online = IGS_ONLINE_PM3,
        .onlineApi = pm3OnlineApi,
        .frameWidth = 1280,
        .frameHeight = 720,
        .a36Rom = "pm3", // its embedded firmware
        .a36RomOffset = 0x18596a0,
        .a36RomFpgaMask = percussionMaster3A36Mask,
        .a36RomKey = percussionMaster3A36Key,
        // P2A_Loader iInit, iReset, iUnInit, LoaderAdv iLoadDataPointer (its
        // embedded firmware), iWaitINT
        .a36Loader = {0x0952797a, 0x09527bb6, 0x09527a12, 0x09528a4e, 0x09527f94},
        // Speed Rider 2's internal-ROM services and table
        .a36Services = 0x0200f000,
        .a36Stm32Usart = 2,
        .a36FishBoard = 3,
        // its song lists and charts' (SongList.enc, *.enccut: CSV text after
        // a 4-byte header; from the characters' frequencies), moved as the
        // cipher's bits are: the game asks for encryption
        .a36CipherMask = {0x44, 0x19, 0x74, 0x0c, 0x0b, 0x98, 0x27, 0xb4,
                          0xed, 0x10, 0xc5, 0xb4, 0x50, 0x2f, 0x64, 0x2a},
        .a36CipherKeys = pm3ChartKeys,
        .a36CipherKeyCount = 10,
        // init_videoIn, uvcGrab, close_v4l2
        .camera = {0x0895a340, 0x08959b70, 0x08959aa0},
    },
    {
        // Speed Rider 2: the A36 board, run from the packager's game/bin_linux
        // beside ../data; its decrypted firmware in ../roms.
        .crc32 = SPEED_RIDER_2_IGS,
        .fileCrc32 = 0xf10a20c0,
        .a36Rom = "speedrider2", // its embedded firmware
        .a36RomOffset = 0x13996c0,
        .a36RomFpgaMask = speedRider2A36Mask,
        .a36RomKey = speedRider2A36Key,
        .a36Loader = {0x09091250, 0x09091490, 0x090912d0, 0x09091b90},
        .a36ReplyPublish = 0x0890fc59,
        .a36Idle = {0x10002e0c, 0x10002e5c},
        .a36Services = 0x0200f000,
        .a36Stm32Usart = 2,
        // Lean; a brake, the throttle, a brake, which read 1023 released.
        .a36Stm32Pots = {{12, 512, 1012}, {1023, 0, 0}, {1023, 0, 0}, {1023, 0, 0}},
        .a36Stm32Throttle = 2,
        .ogrePlugins = "../data/general/plugins.cfg",
        // found from the scripts (SD3's key, recovered from SR2's Lua)
        .a36CipherMask = {0xf2, 0x14, 0x52, 0x80, 0x62, 0x8f, 0x0d, 0x3a,
                          0xb5, 0xf0, 0x14, 0xe8, 0xe5, 0x06, 0xb8, 0x38},
    },
};

const IgsGame *igsGetGame(uint32_t crc32)
{
    for (size_t i = 0; i < sizeof(games) / sizeof(games[0]); i++)
        if (games[i].crc32 == crc32)
            return &games[i];
    return NULL;
}

const IgsGame *igsGetGameByFileCrc(uint32_t fileCrc32)
{
    for (size_t i = 0; i < sizeof(games) / sizeof(games[0]); i++)
        if (games[i].fileCrc32 == fileCrc32)
            return &games[i];
    return NULL;
}
