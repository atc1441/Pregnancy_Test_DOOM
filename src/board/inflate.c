/* Raw deflate (wbits -15) for the AT45 blob, table driven.

   Why this exists: puff decodes one bit at a time and walks the canonical code
   lengths for every symbol. Measured on this device that is about 5.7 ms per
   2048 byte block, roughly 178 cycles per output byte, and with ~88 cache
   misses in a Doom view it was 620 ms of a 751 ms frame. Everything else in
   the frame together is ~130 ms, so this is the frame time.

   Two changes: a 32 bit bit buffer instead of refilling a byte at a time, and
   a direct lookup table for codes no longer than ROOT bits. Longer codes fall
   back to the same canonical walk puff uses, so correctness does not depend on
   the table being complete.

   The tables sit in BSS. They fit because dropping puff gave back 716 bytes;
   before that the core had 52 bytes of slack and they had to be squeezed into
   the tail of the caller's input buffer. Measured on the real blob, a root of
   8 bits decodes 93 percent of symbols in one lookup, 7 bits only 78.

   Verified before it ever ran on the device: every one of the 1526 blocks in
   doomblob.bin, byte for byte against zlib. See src/tools/inftest.py. */
#include <stdint.h>
#include <string.h>

#include "inflate.h"

#define MAXBITS 15
#define LROOT 8                 /* literal/length fast table bits */
#define DROOT 6                 /* distance fast table bits */
#define LSIZE (1 << LROOT)
#define DSIZE (1 << DROOT)
#define NLIT 288
#define NDIST 30

struct inf {
    const uint8_t *in;
    uint32_t inlen, incnt;
    uint32_t bitbuf;
    int bitcnt;
    uint8_t *out;
    uint32_t outlen, outcnt;
    int err;
};

struct huff {
    const int16_t *count;       /* symbols of each bit length, [0..MAXBITS] */
    const int16_t *symbol;      /* symbols in canonical order */
    const uint16_t *fast;       /* (symbol << 4) | len, 0 = not a short code */
    const int32_t *first;       /* first canonical code of each length */
    const int32_t *index;       /* where that length starts in symbol[] */
    int root;
};

/* Reversing a byte costs a flash lookup and no RAM. Deflate sends codes least
   significant bit first, so a peeked window has to be turned around before it
   can be compared against canonical codes. */
static const uint8_t rev8[256] = {
0x00,0x80,0x40,0xC0,0x20,0xA0,0x60,0xE0,0x10,0x90,0x50,0xD0,0x30,0xB0,0x70,0xF0,
0x08,0x88,0x48,0xC8,0x28,0xA8,0x68,0xE8,0x18,0x98,0x58,0xD8,0x38,0xB8,0x78,0xF8,
0x04,0x84,0x44,0xC4,0x24,0xA4,0x64,0xE4,0x14,0x94,0x54,0xD4,0x34,0xB4,0x74,0xF4,
0x0C,0x8C,0x4C,0xCC,0x2C,0xAC,0x6C,0xEC,0x1C,0x9C,0x5C,0xDC,0x3C,0xBC,0x7C,0xFC,
0x02,0x82,0x42,0xC2,0x22,0xA2,0x62,0xE2,0x12,0x92,0x52,0xD2,0x32,0xB2,0x72,0xF2,
0x0A,0x8A,0x4A,0xCA,0x2A,0xAA,0x6A,0xEA,0x1A,0x9A,0x5A,0xDA,0x3A,0xBA,0x7A,0xFA,
0x06,0x86,0x46,0xC6,0x26,0xA6,0x66,0xE6,0x16,0x96,0x56,0xD6,0x36,0xB6,0x76,0xF6,
0x0E,0x8E,0x4E,0xCE,0x2E,0xAE,0x6E,0xEE,0x1E,0x9E,0x5E,0xDE,0x3E,0xBE,0x7E,0xFE,
0x01,0x81,0x41,0xC1,0x21,0xA1,0x61,0xE1,0x11,0x91,0x51,0xD1,0x31,0xB1,0x71,0xF1,
0x09,0x89,0x49,0xC9,0x29,0xA9,0x69,0xE9,0x19,0x99,0x59,0xD9,0x39,0xB9,0x79,0xF9,
0x05,0x85,0x45,0xC5,0x25,0xA5,0x65,0xE5,0x15,0x95,0x55,0xD5,0x35,0xB5,0x75,0xF5,
0x0D,0x8D,0x4D,0xCD,0x2D,0xAD,0x6D,0xED,0x1D,0x9D,0x5D,0xDD,0x3D,0xBD,0x7D,0xFD,
0x03,0x83,0x43,0xC3,0x23,0xA3,0x63,0xE3,0x13,0x93,0x53,0xD3,0x33,0xB3,0x73,0xF3,
0x0B,0x8B,0x4B,0xCB,0x2B,0xAB,0x6B,0xEB,0x1B,0x9B,0x5B,0xDB,0x3B,0xBB,0x7B,0xFB,
0x07,0x87,0x47,0xC7,0x27,0xA7,0x67,0xE7,0x17,0x97,0x57,0xD7,0x37,0xB7,0x77,0xF7,
0x0F,0x8F,0x4F,0xCF,0x2F,0xAF,0x6F,0xEF,0x1F,0x9F,0x5F,0xDF,0x3F,0xBF,0x7F,0xFF};

/* Refilling may legitimately reach past the last byte: decode PEEKS root bits
   before it knows how many the code actually uses, and near the end of the
   stream fewer than that remain. Zero padding is therefore normal and must not
   be an error -- four blocks of the real blob decode correctly and were being
   rejected for it. A genuinely truncated stream still shows up, because it
   needs far more than a buffer's worth of padding before it can finish. */
static void need(struct inf *s, int n)
{
    while (s->bitcnt < n) {
        uint32_t b = 0;
        if (s->incnt < s->inlen)
            b = s->in[s->incnt++];
        else
            s->err++;
        s->bitbuf |= b << s->bitcnt;
        s->bitcnt += 8;
    }
}

static uint32_t bits(struct inf *s, int n)
{
    uint32_t v;
    if (n == 0)
        return 0;
    need(s, n);
    v = s->bitbuf & ((1u << n) - 1u);
    s->bitbuf >>= n;
    s->bitcnt -= n;
    return v;
}

/* Running these two from SRAM was tried: 1.88 -> 1.82 us per byte, three
   percent. The prefetch buffer evidently covers this loop well enough, and at
   2048 byte blocks the .ramfunc would not fit under the frame anyway. */
static int decode(struct inf *s, const struct huff *h)
{
    int len;
    if (h->fast) {
        uint16_t e;
        need(s, h->root);
        e = h->fast[s->bitbuf & (uint32_t)((1 << h->root) - 1)];
#ifdef INF_PROFILE
        { extern unsigned long p_sym, p_fast; p_sym++; if (e) p_fast++; }
#endif
        if (e) {
            len = e & 15;
            s->bitbuf >>= len;
            s->bitcnt -= len;
            return e >> 4;
        }
    }
#ifdef INF_PROFILE
    { extern unsigned long p_slow, p_hdrsym, p_sym; p_slow++;
      if (!h->fast) { p_sym++; p_hdrsym++; } }
#endif
    /* Long code, or a tree with no table (the code-length tree). puff walks
       this bit by bit, refilling as it goes, which is what made it slow. Peek
       the whole window once instead, turn it around -- deflate sends codes
       least significant bit first -- and test each remaining length directly.
       At most 15 - root comparisons, no refill inside the loop. */
    {
        uint32_t v, r15;
        need(s, MAXBITS);
        v = s->bitbuf & 0x7FFFu;
        r15 = (((uint32_t)rev8[v & 0xFFu] << 8) | rev8[(v >> 8) & 0xFFu]) >> 1;
        /* With a table in play the short codes are already handled; without
           one (or for the code-length tree) every length has to be tried. */
        for (len = h->fast ? h->root + 1 : 1; len <= MAXBITS; len++) {
            int c = (int)(r15 >> (MAXBITS - len));
            if (c >= h->first[len] && c < h->first[len] + h->count[len]) {
                s->bitbuf >>= len;
                s->bitcnt -= len;
                return h->symbol[h->index[len] + (c - h->first[len])];
            }
        }
    }
    return -1;
}

/* Fill the direct table. Deflate codes arrive least significant bit first, so
   each canonical code is bit reversed and then stamped into every slot that
   shares its prefix. */
static void build_fast(const int16_t *count, const int16_t *symbol,
                       uint16_t *tbl, int root)
{
    int len, first = 0, index = 0, size = 1 << root, i;
    for (i = 0; i < size; i++)
        tbl[i] = 0;
    for (len = 1; len <= MAXBITS; len++) {
        int n = count[len], j;
        if (len <= root) {
            for (j = 0; j < n; j++) {
                int code = first + j, sym = symbol[index + j];
                int rev = 0, b, c = code;
                for (b = 0; b < len; b++) {
                    rev = (rev << 1) | (c & 1);
                    c >>= 1;
                }
                for (b = rev; b < size; b += 1 << len)
                    tbl[b] = (uint16_t)((sym << 4) | len);
            }
        }
        index += n;
        first = (first + n) << 1;
    }
}

/* count[] and symbol[] from a list of code lengths. Returns 0 for a complete
   code, >0 for an incomplete one (legal for a single distance code), <0 for
   an over subscribed one. */
static int construct(int16_t *count, int16_t *symbol, const int16_t *length, int n,
                     int32_t *first, int32_t *index)
{
    int sym, len, left, offs[MAXBITS + 1];
    for (len = 0; len <= MAXBITS; len++)
        count[len] = 0;
    for (sym = 0; sym < n; sym++)
        count[length[sym]]++;
    if (count[0] == n)
        return 0;
    left = 1;
    for (len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= count[len];
        if (left < 0)
            return left;
    }
    offs[1] = 0;
    for (len = 1; len < MAXBITS; len++)
        offs[len + 1] = offs[len] + count[len];
    for (sym = 0; sym < n; sym++)
        if (length[sym] != 0)
            symbol[offs[length[sym]]++] = (int16_t)sym;
    if (first) {
        first[0] = index[0] = 0;
        first[1] = index[1] = 0;
        for (len = 1; len < MAXBITS; len++) {
            first[len + 1] = (first[len] + count[len]) << 1;
            index[len + 1] = index[len] + count[len];
        }
    }
    return left;
}

static const int16_t lbase[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
    67, 83, 99, 115, 131, 163, 195, 227, 258};
static const int16_t lext[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
    4, 4, 4, 4, 5, 5, 5, 5, 0};
static const int16_t dbase[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513,
    769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const int16_t dext[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8,
    9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/* The whole hot loop runs on locals. struct inf lives in inflate_raw and its
   address is handed to decode(), so every s->bitbuf and s->bitcnt touch is a
   memory access the compiler is not allowed to keep in a register -- roughly
   100 cycles per output byte, where a table hit should cost 30. Here the bit
   state is pulled into locals and only written back when a long code forces a
   real call into decode(), which is 17 percent of symbols. */
static int codes(struct inf *s, const struct huff *lc, const struct huff *dc)
{
    uint8_t *restrict out = s->out;
    const uint8_t *in = s->in;
    const uint16_t *lfast = lc->fast, *dfast = dc->fast;
    const int lroot = lc->root, droot = dc->root;
    const uint32_t inlen = s->inlen, outlen = s->outlen;
    uint32_t outcnt = s->outcnt, incnt = s->incnt, bb = s->bitbuf, err = 0;
    int bc = s->bitcnt, rc = 0;

#define LOAD(n)                                                               \
    while (bc < (int)(n)) {                                                   \
        uint32_t b_ = 0;                                                      \
        if (incnt < inlen) b_ = in[incnt++]; else err++;                      \
        bb |= b_ << bc;                                                       \
        bc += 8;                                                              \
    }
#define DROP(n) do { bb >>= (n); bc -= (int)(n); } while (0)
#define SPILL() do { s->bitbuf = bb; s->bitcnt = bc; s->incnt = incnt;        \
                     s->err += err; err = 0; } while (0)
#define FILL()  do { bb = s->bitbuf; bc = s->bitcnt; incnt = s->incnt; } while (0)
#define GETB(n, v) do {                                                       \
        if (n) { LOAD(n); (v) = bb & ((1u << (n)) - 1u); DROP(n); }           \
        else (v) = 0;                                                         \
    } while (0)
#define DEC(h, fast, root, sym) do {                                          \
        if (fast) {                                                           \
            uint16_t e_;                                                      \
            LOAD(root);                                                       \
            e_ = (fast)[bb & (uint32_t)((1 << (root)) - 1)];                  \
            if (e_) { DROP(e_ & 15); (sym) = (int)(e_ >> 4); break; }         \
        }                                                                     \
        SPILL();                                                              \
        (sym) = decode(s, (h));                                               \
        FILL();                                                               \
    } while (0)

    for (;;) {
        int sym;
        DEC(lc, lfast, lroot, sym);
        if (sym < 0) {
            rc = -1;
            break;
        }
        if (sym < 256) {
            if (outcnt == outlen) {
                rc = -2;
                break;
            }
            out[outcnt++] = (uint8_t)sym;
        } else if (sym == 256) {
            break;
        } else {
            uint32_t len, dist, extra;
            uint8_t *d;
            const uint8_t *f;
            sym -= 257;
            if (sym >= 29) {
                rc = -3;
                break;
            }
            GETB(lext[sym], extra);
            len = (uint32_t)lbase[sym] + extra;
            DEC(dc, dfast, droot, sym);
            if (sym < 0 || sym >= NDIST) {
                rc = -4;
                break;
            }
            GETB(dext[sym], extra);
            dist = (uint32_t)dbase[sym] + extra;
            if (dist > outcnt) {
                rc = -5;
                break;
            }
            if (outcnt + len > outlen) {
                rc = -2;
                break;
            }
            /* 82 percent of the output arrives through here, so it is worth
               not going byte at a time. Overlapping copies (dist < 4) must
               stay byte wise, that is what makes them repeat. */
            d = out + outcnt;
            f = d - dist;
            outcnt += len;
            if (dist >= 4u) {
                while (len >= 4u) {
                    d[0] = f[0]; d[1] = f[1]; d[2] = f[2]; d[3] = f[3];
                    d += 4; f += 4; len -= 4u;
                }
            }
            while (len--)
                *d++ = *f++;
        }
    }
    SPILL();
    s->outcnt = outcnt;
    return rc;
#undef LOAD
#undef DROP
#undef SPILL
#undef FILL
#undef GETB
#undef DEC
}

static int stored(struct inf *s)
{
    uint32_t len;
    s->bitbuf = 0;
    s->bitcnt = 0;
    if (s->incnt + 4 > s->inlen)
        return -6;
    len = (uint32_t)s->in[s->incnt] | ((uint32_t)s->in[s->incnt + 1] << 8);
    if (s->in[s->incnt + 2] != (~len & 0xFFu) ||
        s->in[s->incnt + 3] != ((~len >> 8) & 0xFFu))
        return -7;
    s->incnt += 4;
    if (s->incnt + len > s->inlen || s->outcnt + len > s->outlen)
        return -2;
    memcpy(s->out + s->outcnt, s->in + s->incnt, len);
    s->incnt += len;
    s->outcnt += len;
    return 0;
}

static uint16_t ltab[LSIZE];
static uint16_t dtab[DSIZE];

int inflate_raw(uint8_t *out, uint32_t outlen, const uint8_t *in, uint32_t inlen,
                int use_tables)
{
    struct inf s;
    int16_t lcnt[MAXBITS + 1], dcnt[MAXBITS + 1];
    int16_t lsym[NLIT], dsym[NDIST];
    int16_t length[NLIT + NDIST];
    int32_t lfirst[MAXBITS + 2], lindex[MAXBITS + 2];
    int32_t dfirst[MAXBITS + 2], dindex[MAXBITS + 2];
    struct huff lc, dc;
    uint16_t *ltbl = 0, *dtbl = 0;
    int last, rc = 0;

    if (use_tables) {
        ltbl = ltab;
        dtbl = dtab;
    }
    s.in = in;
    s.inlen = inlen;
    s.incnt = 0;
    s.bitbuf = 0;
    s.bitcnt = 0;
    s.out = out;
    s.outlen = outlen;
    s.outcnt = 0;
    s.err = 0;

    do {
        int type;
        last = (int)bits(&s, 1);
        type = (int)bits(&s, 2);
        if (type == 0) {
            rc = stored(&s);
        } else if (type == 3) {
            rc = -8;
        } else {
            int nlen, ndist, ncode, i, sym;
            static const int16_t ord[19] = {
                16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            if (type == 1) {
                for (i = 0; i < 144; i++) length[i] = 8;
                for (; i < 256; i++) length[i] = 9;
                for (; i < 280; i++) length[i] = 7;
                for (; i < NLIT; i++) length[i] = 8;
                nlen = NLIT;
                ndist = NDIST;
                for (i = 0; i < NDIST; i++) length[NLIT + i] = 5;
            } else {
                nlen = (int)bits(&s, 5) + 257;
                ndist = (int)bits(&s, 5) + 1;
                ncode = (int)bits(&s, 4) + 4;
                if (nlen > NLIT || ndist > NDIST)
                    return -9;
                for (i = 0; i < 19; i++) length[i] = 0;
                for (i = 0; i < ncode; i++)
                    length[ord[i]] = (int16_t)bits(&s, 3);
                if (construct(lcnt, lsym, length, 19, lfirst, lindex) != 0)
                    return -10;
                lc.count = lcnt; lc.symbol = lsym; lc.fast = 0;
                lc.first = lfirst; lc.index = lindex; lc.root = 0;
                i = 0;
                while (i < nlen + ndist) {
                    int16_t len;
                    sym = decode(&s, &lc);
                    if (sym < 0)
                        return -11;
                    if (sym < 16) {
                        length[i++] = (int16_t)sym;
                        continue;
                    }
                    if (sym == 16) {
                        if (i == 0)
                            return -12;
                        len = length[i - 1];
                        sym = 3 + (int)bits(&s, 2);
                    } else if (sym == 17) {
                        len = 0;
                        sym = 3 + (int)bits(&s, 3);
                    } else {
                        len = 0;
                        sym = 11 + (int)bits(&s, 7);
                    }
                    if (i + sym > nlen + ndist)
                        return -13;
                    while (sym--)
                        length[i++] = len;
                }
                if (length[256] == 0)
                    return -14;
            }
            if (construct(lcnt, lsym, length, nlen, lfirst, lindex) != 0 && !(type == 1))
                return -15;
            if (construct(dcnt, dsym, length + nlen, ndist, dfirst, dindex) < 0)
                return -16;
            lc.count = lcnt; lc.symbol = lsym; lc.fast = 0;
            lc.first = lfirst; lc.index = lindex; lc.root = LROOT;
            dc.count = dcnt; dc.symbol = dsym; dc.fast = 0;
            dc.first = dfirst; dc.index = dindex; dc.root = DROOT;
            if (ltbl) {
                build_fast(lcnt, lsym, ltbl, LROOT);
                build_fast(dcnt, dsym, dtbl, DROOT);
                lc.fast = ltbl;
                dc.fast = dtbl;
            }
            rc = codes(&s, &lc, &dc);
        }
        if (rc)
            return rc;
    } while (!last);
    if (s.err > 4)
        return -17;
    return (int)s.outcnt == (int)outlen ? 0 : -18;
}
