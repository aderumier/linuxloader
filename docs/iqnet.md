# IQnet (IGS, M106CNC)

IQ乐园 网络版 1.5 (Ez-Net, 2011, network patch S00216): IQ Paradise 2008 online.
Same platform: Geode GX3 (software Cimarron, `igsCimarron.c`), A27 board answered
in the loader (`igsIq2008.c`), MicroTouch serial touch screen, 800x600.

## The dump

`iqnet_m106cnc.chd`: hda2 the IGS rofs root, hda9 (`/ddimg`) 27 game images
(squashfs 2.0 behind the IGS superblock, `tools/igs-extract.py`'s
`shfs_to_squashfs`) mounted as `mount.lst` lists them, hda5 `gamereserved/`.
The game folder is `/tsgcd` with the images at their mount points, `tsg ->
exec/tsg` (CRC 0x76449e9a) and `lib/` from the disk (libstdc++.so.5,
libncurses.so.5, libbz2, libvorbisfile/libvorbis/libogg). The board's program
is not on the disk. The food3 image is listed but missing; the `/tsgcd` copy
shows instead.

## What the loader does

- `/dev/tdcr`, IGS's RC4 driver: `ioctl(fd, 1, block)` sets the key (bytes from
  +4, length at +0x104), `read()` ciphers the buffer in place.
- The network: `ifconfig eth0` answered (an address, link up), the raw ICMP
  socket of its ping a dead local one. IGS's servers are gone: the game starts
  on its "未连线" (not connected) page; touch 关闭 (Close).
- `cp -rfu ./<dir> /ramdisk` is not run: `/ramdisk/<dir>` is read from the
  game's own `<dir>` (its demos, help and loading pictures).
- The board leads the mini-games (as in IQ Paradise 2008): the game names
  itself (register 0) and the board sends its commands. Ids are shared by
  several games (0x83, 0x90, 0x91), so the loader tells them apart by the
  call of the game's GameStart (0x08183330) on the stack, each with its
  director. IQnet's quit state is 0x29 (IQ Paradise 2008 tests 0x17).

## Controls

Mouse: the touch screen. 5 coin, 1 start, F1 service, F2 test menu.
In the menu, 牌类 (bottom left) lists the card games; 开始游戏 starts the one
picked.

## State

Boots to the menu, coins counted, mini-games start (RunFast checked to its
play); most directors come from the game's code and are not played through.

Run: `scripts/linux/runiqnet.sh` (`GAME_DIR` the game folder).
