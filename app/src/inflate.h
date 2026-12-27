#ifndef GAR_INFLATE_H
#define GAR_INFLATE_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Raw DEFLATE decompression (RFC 1951). Returns bytes produced (>=0) or negative on error.
   dest must have room for the full decompressed size. */
long puff_inflate(unsigned char *dest, unsigned long destlen, const unsigned char *source, unsigned long sourcelen);
#ifdef __cplusplus
}
#endif
#endif
