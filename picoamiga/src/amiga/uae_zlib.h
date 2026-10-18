// uae_zlib.h -- stands in for <zlib.h> in the vendored uae4all core. The core only uses zlib to
// pack chip RAM in its save states and its .ads disk-change files; the P4 has no zlib, and RAM
// compression buys nothing on a 32 MB PSRAM / SD card machine. So "compression" here is a plain
// copy: files stay readable by this build, they are just not smaller.
#ifndef PICOAMIGA_UAE_ZLIB_H
#define PICOAMIGA_UAE_ZLIB_H

#include <string.h>

typedef unsigned char Bytef;
typedef unsigned long uLongf;
typedef unsigned long uLong;

#define Z_OK               0
#define Z_BUF_ERROR      (-5)
#define Z_BEST_COMPRESSION 9

static inline int uae_zcopy(Bytef *dst, uLongf *dstLen, const Bytef *src, uLong srcLen) {
  if (srcLen > *dstLen) return Z_BUF_ERROR;
  memcpy(dst, src, srcLen);
  *dstLen = srcLen;
  return Z_OK;
}
static inline int compress2(Bytef *dst, uLongf *dstLen, const Bytef *src, uLong srcLen, int) {
  return uae_zcopy(dst, dstLen, src, srcLen);
}
static inline int uncompress(Bytef *dst, uLongf *dstLen, const Bytef *src, uLong srcLen) {
  return uae_zcopy(dst, dstLen, src, srcLen);
}

#endif
