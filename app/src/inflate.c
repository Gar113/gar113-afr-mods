/* puff-style raw inflate (RFC 1951), written for GAR113 PatchKu.
   Handles stored, fixed and dynamic Huffman blocks. */
#include "inflate.h"

typedef struct {
    const unsigned char *next;
    const unsigned char *end;
    unsigned int val;
    int len;
    int overrun;
} bits_t;

static int getbits(bits_t *s, int need) {
    unsigned int val = s->val;
    while (s->len < need) {
        if (s->next >= s->end) { s->overrun = 1; return 0; }
        val |= (unsigned int)(*s->next++) << s->len;
        s->len += 8;
    }
    s->val = val >> need;
    s->len -= need;
    return (int)(val & ((1u << need) - 1u));
}

typedef struct {
    short count[16];
    short symbol[320];
} huffman_t;

static int construct(huffman_t *h, const short *length, int n) {
    int len, left = 1;
    for (len = 0; len < 16; len++) h->count[len] = 0;
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    h->count[0] = 0;
    for (len = 1; len <= 15; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return -1; /* over-subscribed */
    }
    short offs[16];
    offs[1] = 0;
    for (len = 1; len < 15; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (int i = 0; i < n; i++)
        if (length[i] != 0) h->symbol[offs[length[i]]++] = (short)i;
    return 0;
}

static int decode(bits_t *s, const huffman_t *h) {
    int len, code = 0, first = 0, index = 0;
    for (len = 1; len <= 15; len++) {
        code |= getbits(s, 1);
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -100;
}

static const short LEN_BASE[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const short LEN_EXT[29]  = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const short DIST_BASE[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const short DIST_EXT[30]  = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

static long inflate_block(bits_t *s, unsigned char *dest, unsigned long destlen, unsigned long *pos,
                          const huffman_t *lit, const huffman_t *dist) {
    for (;;) {
        int sym = decode(s, lit);
        if (s->overrun || sym < 0) return -1;
        if (sym == 256) return 0;
        if (sym < 256) {
            if (*pos >= destlen) return -2;
            dest[(*pos)++] = (unsigned char)sym;
        } else {
            sym -= 257;
            if (sym >= 29) return -3;
            int length = LEN_BASE[sym] + (LEN_EXT[sym] ? getbits(s, LEN_EXT[sym]) : 0);
            int dsym = decode(s, dist);
            if (s->overrun || dsym < 0 || dsym >= 30) return -4;
            int distv = DIST_BASE[dsym] + (DIST_EXT[dsym] ? getbits(s, DIST_EXT[dsym]) : 0);
            if (s->overrun) return -5;
            if ((unsigned long)distv > *pos) return -6;
            if (*pos + (unsigned long)length > destlen) return -7;
            unsigned long from = *pos - (unsigned long)distv;
            for (int i = 0; i < length; i++) dest[(*pos)++] = dest[from++];
        }
    }
}

long puff_inflate(unsigned char *dest, unsigned long destlen, const unsigned char *source, unsigned long sourcelen) {
    bits_t s;
    s.next = source; s.end = source + sourcelen; s.val = 0; s.len = 0; s.overrun = 0;
    unsigned long pos = 0;
    int last;
    do {
        last = getbits(&s, 1);
        int type = getbits(&s, 2);
        if (s.overrun) return -10;
        if (type == 0) {
            /* stored: discard bits to byte boundary */
            int drop = s.len & 7;
            s.val >>= drop; s.len -= drop;
            int szlen = getbits(&s, 8) | (getbits(&s, 8) << 8);
            int nszlen = getbits(&s, 8) | (getbits(&s, 8) << 8);
            if (s.overrun) return -11;
            if (szlen != (int)(~nszlen & 0xffff)) return -12;
            if (pos + (unsigned long)szlen > destlen) return -13;
            for (int i = 0; i < szlen; i++) {
                int b = getbits(&s, 8);
                if (s.overrun) return -14;
                dest[pos++] = (unsigned char)b;
            }
        } else if (type == 1 || type == 2) {
            huffman_t lit, dist;
            short lengths[320];
            if (type == 1) {
                for (int i = 0; i < 288; i++) lengths[i] = (short)(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
                for (int i = 0; i < 32; i++) lengths[288 + i] = 5;
                if (construct(&lit, lengths, 288) < 0) return -15;
                if (construct(&dist, lengths + 288, 32) < 0) return -16;
            } else {
                int hlit = getbits(&s, 5) + 257;
                int hdist = getbits(&s, 5) + 1;
                int hclen = getbits(&s, 4) + 4;
                if (s.overrun || hlit > 288 || hdist > 32) return -17;
                static const short order[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
                short clen[19];
                for (int i = 0; i < 19; i++) clen[i] = 0;
                for (int i = 0; i < hclen; i++) clen[order[i]] = (short)getbits(&s, 3);
                if (s.overrun) return -18;
                huffman_t chuff;
                if (construct(&chuff, clen, 19) < 0) return -19;
                int index = 0, total = hlit + hdist;
                while (index < total) {
                    int sym = decode(&s, &chuff);
                    if (s.overrun || sym < 0) return -20;
                    if (sym < 16) {
                        lengths[index++] = (short)sym;
                    } else if (sym == 16) {
                        if (index == 0) return -21;
                        int rep = 3 + getbits(&s, 2);
                        short prev = lengths[index - 1];
                        if (index + rep > total) return -22;
                        while (rep--) lengths[index++] = prev;
                    } else if (sym == 17) {
                        int rep = 3 + getbits(&s, 3);
                        if (index + rep > total) return -23;
                        while (rep--) lengths[index++] = 0;
                    } else {
                        int rep = 11 + getbits(&s, 7);
                        if (index + rep > total) return -24;
                        while (rep--) lengths[index++] = 0;
                    }
                }
                if (s.overrun) return -25;
                if (lengths[256] == 0) return -26;
                /* pad distance lengths to 32 with a valid code if fewer were given */
                for (int i = hdist; i < 32; i++) lengths[hlit + i] = 0;
                if (construct(&lit, lengths, hlit) < 0) return -27;
                if (construct(&dist, lengths + hlit, hdist) < 0) return -28;
            }
            long r = inflate_block(&s, dest, destlen, &pos, &lit, &dist);
            if (r < 0) return r;
        } else {
            return -30;
        }
    } while (!last);
    if (s.overrun) return -31;
    return (long)pos;
}
