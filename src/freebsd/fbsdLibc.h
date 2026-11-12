#ifndef FBSD_LIBC_H
#define FBSD_LIBC_H

#include <stdint.h>

// FreeBSD's libc functions whose ABI is not glibc's (flags, structures,
// errno, pthread objects, the cabinet's devices): the shim standing in for
// one, or NULL (the host's own does).
void *fbsdShim(const char *name);

// A symbol of the game's own symbol table (fbsdRunner.c), 0 if none.
uint32_t fbsdGameSymbol(const char *name);

#endif // FBSD_LIBC_H
