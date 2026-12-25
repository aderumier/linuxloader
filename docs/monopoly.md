# Monopoly Arcade (Raw Thrills / PlayMechanix g5, v5.6, Feb 12 2015)

Run with `scripts/linux/runmono.sh` (the game folder is `$GAMES_DIR/Monopoly Arcade`).

## Game folder

The data/prod files are dongle-encrypted and no dongle recording exists, so
the folder is assembled from three sources:

1. **The full dump** (`Monopoly Arcade.7z`, 2586 files). The older copy on
   the share lacks 139 files (scene XMLs such as `scenes/coinpage/coinpage.xml`,
   `.g5` assets, sounds, adjustment defs): without them every attract scene
   fails to load and the screen stays black after the boot text.
2. **A decrypted `data/prod`** (524 files) in place of the encrypted
   one. Its RTDT headers `core_rtdt_datatypes.h` /
   `core_statemachines_datatypes.h` are reconstructions; `game_*`/`rdm_*`
   headers stay encrypted (the game runs without them). Its shaders are not
   used as they are, see below.
3. **Local additions:**
   - `g5/monopoly/pmuser/` with `adj/save/<group>` and `aud/save`: the game
     does not create its save folders.
   - `AdjValStore` appended to `prod/headers/core_rtdt_datatypes.h` (missing
     from the reconstruction: every adjustment save failed):
     ```c
     typedef struct {
      char name[64];
      int version;
      time_t time_set;
      int val;
     } AdjValStore;
     ```
   - `lib/`: libcsv.so, libglut.so.3, libesd.so.0, PhysX 2.8.1.
   - **Shaders: Jurassic Park's.** The decrypted set is partly encrypted
     (26 shaders fail) and partly rewritten for an older engine generation
     (no `uShadMapData`/`uLightData` blocks: no shadow maps). Monopoly's
     engine is Jurassic Park's generation (its uniform names), so every
     `shaders/` file Jurassic Park's dump has
     (`g5/g5engine/.../shaders`, the 2015 one, not Cruis'n Blast's newer
     14-light set) replaces Monopoly's; the 13 it lacks are kept.
     Then:
     - `shader100b.shader` gets `VertShader: include/common_matrix.gls`
       before `shared/vert_pos_tex_clr.gls` (missing in Jurassic Park's too).
     - `shaderProjShad` / `shaderProjShad_sk` (Monopoly's planar drop
       shadow under dice, tokens and plaques, `SET_PROJSHAD` in
       `programs/gameloop`) exist in no other dump: written for the port
       (`shaderProjShad/{vert,frag}.gls`, `shaderProjShad_sk/vert.gls`)
       from the uniforms the engine sets at 0x80fe790 (mat4
       uProjShadRotScale/uProjShadShear, vec3 uProjShadTrans/uProjShadDir/
       uShad_color, float uProjShadY).

     - `shader100/frag.gls`, `shader100b/frag.gls`: the raw Theora videos
       (skyline_bg, RTlogo) are uploaded as one packed texture on unit 0
       (r = Y, g = U, b = V), not as three planes: sampling uTexU/uTexV
       turned the "Pick your piece" skyline cyan. Both read the packed
       texture; shader100b rewritten in the 1.40 style.

     - `include/common_light.gls`, `include/vert_light.gls`: the lit shaders
       (`shader3`, `shader5`) took `pow(0, 0)` = NaN on NVIDIA (a zero
       `nDotHV` with a zero `uSpecExponent`, or a zero spot dot), which turned
       every lit object black (the "Pick your piece" tokens). The base is
       clamped: `pow(max(nDotHV, 0.0001), max(uSpecExponent, 0.0001))` (4
       calls) and `pow(max(spotdot, 0.0001), uLights[i].pos.a)` (2 calls).

     All shaders then load (no "Failed to load shader" in gamelog.txt).
   - `prod/headers/core_statemachines_datatypes.h`: the decrypted one is a
     reconstruction with 80 of its 103 param structs as
     `char unresolved_fields[4096]` placeholders (those program commands
     are dropped: the "Pick your piece" hover box, SCALE_BOUNDS
     unresolved, grew until the screen was yellow). Replaced by Jurassic
     Park's real header (`g5/g5engine/src/g5/`), with the reconstruction's
     31 Monopoly-only structs appended before its `#endif`.

     A placeholder does not just lose the arguments: the program line is
     dropped at load (no exec, no log), so the command never runs. The dice
     were the proof: `DICE_SPLINE` and `SET_PROJSHAD` (diceL/diceR.txt) were
     dropped, the dice actors were created but never moved, sat at the
     origin with a 0.56 bounding sphere and were frustum-culled, so no dice
     ever drew. Real layouts, read from the handlers (the command table at
     0x8ac4b0..: name, the parameter struct name 0x20 after it, the handler
     pointer 0x68 after the name) and the programs' arguments, for the
     placeholders the data uses:

     ```c
     typedef struct { char spline1[64]; char spline2[64]; char spline3[64]; char spline4[64]; float speed; int loop; int gcol; int pkill; } SM_DiceSpline_Params;
     typedef struct { int enable; float a; float b; float c; float d; } SM_SetProjShad_Params;
     typedef struct { char hop1[64]; char hop2[64]; char hop3[64]; char hop4[64]; char corner[64]; char land[64]; float speed; float blendFrames; int loop; int blendOut; int snap; int sync; int realtime; } SM_AnimPiece_Params;
     typedef struct { float speed; char label[64]; } SM_ArrowHead_Params;
     typedef struct { int a; int b; } SM_AttractInit_Params;
     typedef struct { char label1[64]; char label2[64]; char label3[64]; } SM_BrOnMonopType_Params;
     typedef struct { int numGames; char label[64]; } SM_BrOnNumGames_Params;
     typedef struct { char label1[64]; char label2[64]; char label3[64]; char label4[64]; char label5[64]; } SM_BrOnNumHouses_Params;
     typedef struct { char label1[64]; char label2[64]; char label3[64]; } SM_BrOnZipType_Params;
     typedef struct { int a; int b; } SM_DbgPlaceTick_Params;
     typedef struct { int value; } SM_DbgPointer_Params;
     typedef struct { int a; int b; int c; int d; int e; float f; int g; } SM_GameSndDuckChannel_Params;
     typedef struct { int on; int off; } SM_SetGlowTrig_Params;
     typedef struct { int a; int b; } SM_ShowResultTrig_Params;
     ```

     The other placeholders (AttachToTxtActor, BttnThrob, ConfItem,
     GameCommon, RunProgWithParamsPtr, Swipe2/3, TextSize, Travel,
     UseSolidTex, VideoLoop) are used by no program and stay as they are.

## Loader side (rtMono.c, rtGames.c)

- File crypto: FileKeyInit, CheckFileIntegrity and DiagCheckAllFiles answer
  0; the opener's file type test (0x80a16f9) makes every file plain.
- Shaders: the engine's source prefix `#version 150 core` becomes
  `#version 140` (the shaders use texture2D/gl_FragColor and uniform
  blocks).
- RIO: the RIO library is stubbed as connected (RIO_Connect/Ex,
  RIO_Connected, RIO_SendReport, RIO_SampleInput); io_rio_loop feeds the
  switches (coin 0x14c/0x14d, test 0x150, service 0x151, volume
  0x152/0x153, start 0x154).
- Spinner (USB, libusb): its backend fails to open and drops out;
  SpinnerConnected answers 1 and rtMonoIoFrame writes the wheel's counts
  into its analog slot (0x8964960): a push is one notch (21 counts), held
  150 ms it spins (up to 10 counts a frame), and let go it coasts down
  (70% of its speed a frame): the roll (0x8074cc0) waits for the wheel to
  slow down (3 frames slower but still turning), so a wheel that stops
  dead only rolls on the countdown. The left stick, the left/right arrows
  (d-pad) and the mouse's horizontal motion. (The product id 0x1122
  checks change nothing: both branches run the same loop.)

A game is $1.00, a coin $0.25: four coins, then start. `[Emulation] FREEPLAY`
(1 on, 0 off) answers the game's own free play adjustment (playerCost/freeplay,
read at 0x807fc30); not set, the operator menu's setting applies.

Keys: 5 / pad Back coin, 1 / pad Start or A start, F2 test, F1 service, up/down volume,
left/right (stick, mouse) spinner: hold a moment and let go to roll.
