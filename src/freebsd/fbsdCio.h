#ifndef FBSD_CIO_H
#define FBSD_CIO_H

#include <sys/types.h>

// Coastal Amusements' "cio" serial I/O board (Sea Wolf, fbsdCio.c): its
// port opened (a descriptor of its own; -2 for another path), its bytes
// written and read.
int fbsdCioOpen(const char *path);
int fbsdCioIsOpen(void);
int fbsdCioIsFd(int fd);
ssize_t fbsdCioWrite(const void *buf, size_t count);
ssize_t fbsdCioRead(void *buf, size_t count);
void fbsdCioClose(void);

#endif // FBSD_CIO_H
