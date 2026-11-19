# Runtime libraries of the Linux release (32-bit)

Shipped beside the loader in linuxloader-linux.tar.gz (scripts/linux/make-batocera.sh),
for hosts whose 32-bit library set lacks them (Batocera v43):

- libSDL-1.2.so.0: sdl12-compat (zlib licence), SDL 1.2 on SDL2, for the games that link
  SDL 1.2 without their own copy (Temple Run, Speed Driver, Rockin' Bowl-O-Rama).
- libvorbisfile.so.3: libvorbisfile (BSD licence), for the IGS games that load it without
  their own copy (Panda Family).
- libsndfile.so.1: libsndfile (LGPL-2.1), needed by the 32-bit libpulse: without it no
  32-bit game has sound.
