/*
 * Lattice C interpreter
 * ---------------------
 * A self-contained C11 implementation of the Lattice language:
 * hand-written UTF-8 lexer, recursive-descent parser, static checks,
 * imperative interpreter and finite-domain constraint solver.
 *
 * No parser generator, no runtime script, no host document and no
 * third-party library are used by this file.
 */

#include "lattice.h"
#include "examples_embed.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LATTICE_SEARCH_LIMIT 10000000ULL
#define LATTICE_LOOP_LIMIT 1000000LL
#define LATTICE_RECURSION_LIMIT 1000
#define LATTICE_OUTPUT_LIMIT (16u * 1024u * 1024u)
#define LATTICE_DOMAIN_LIMIT 1000000LL
#define LATTICE_MAX_VARS 512
#define LATTICE_MAX_TOTAL_VALUES 8000000ULL
#define LATTICE_LINE_CAPTURE 800

/* ------------------------------------------------------------------------- */
/* Arena and small utilities                                                 */
/* ------------------------------------------------------------------------- */

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t used;
    size_t cap;
    unsigned char data[];
} ArenaBlock;

typedef struct {
    ArenaBlock *head;
} Arena;

static void lattice_oom(void)
{
    fputs("Lattice-fout: geheugen tekort\n", stderr);
    exit(2);
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p)
        lattice_oom();
    return p;
}

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q)
        lattice_oom();
    return q;
}

static void *arena_alloc(Arena *a, size_t n)
{
    size_t need = (n + 15u) & ~(size_t)15u;
    ArenaBlock *b = a->head;
    if (!b || need > b->cap - b->used) {
        size_t cap = need > 65536u ? need : 65536u;
        if (b && b->cap > cap)
            cap = b->cap;
        b = xmalloc(sizeof(*b) + cap);
        b->next = a->head;
        b->used = 0;
        b->cap = cap;
        a->head = b;
    }
    void *p = b->data + b->used;
    b->used += need;
    memset(p, 0, need);
    return p;
}

/* The old block stays alive: arena memory is freed together at the end. */
static void *arena_grow(Arena *a, const void *old, size_t oldbytes, size_t newbytes)
{
    void *p = arena_alloc(a, newbytes);
    if (old && oldbytes)
        memcpy(p, old, oldbytes);
    return p;
}

static void arena_free(Arena *a)
{
    ArenaBlock *b = a->head;
    while (b) {
        ArenaBlock *next = b->next;
        free(b);
        b = next;
    }
    a->head = NULL;
}

static char *arena_strndup(Arena *a, const char *s, size_t n)
{
    char *p = arena_alloc(a, n + 1);
    if (n)
        memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

typedef struct {
    int line;
    char msg[512];
} Error;

static int error_set(Error *e, int line, const char *fmt, ...)
{
    va_list ap;
    e->line = line;
    va_start(ap, fmt);
    vsnprintf(e->msg, sizeof(e->msg), fmt, ap);
    va_end(ap);
    return -1;
}

/* Simple growable byte buffer used for source strings and output. */
typedef struct {
    char *data;
    size_t len;
    size_t cap;
} ByteBuf;

static void bb_init(ByteBuf *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void bb_reserve(ByteBuf *b, size_t extra)
{
    if (b->len + extra + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 128;
        while (cap < b->len + extra + 1)
            cap *= 2;
        b->data = xrealloc(b->data, cap);
        b->cap = cap;
    }
}

static void bb_put(ByteBuf *b, const char *s, size_t n)
{
    bb_reserve(b, n);
    if (n)
        memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void bb_putc(ByteBuf *b, char c)
{
    bb_reserve(b, 1);
    b->data[b->len++] = c;
    b->data[b->len] = '\0';
}

static void bb_free(ByteBuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

/* ------------------------------------------------------------------------- */
/* UTF-8                                                                     */
/* ------------------------------------------------------------------------- */

static int utf8_next(const unsigned char *s, size_t n, size_t *pos, uint32_t *cp)
{
    size_t i = *pos;
    if (i >= n)
        return 0;
    unsigned c = s[i];
    uint32_t v;
    size_t need;
    if (c < 0x80) {
        *cp = c;
        *pos = i + 1;
        return 1;
    } else if (c >= 0xC2 && c <= 0xDF) {
        v = c & 0x1F;
        need = 1;
    } else if (c >= 0xE0 && c <= 0xEF) {
        v = c & 0x0F;
        need = 2;
    } else if (c >= 0xF0 && c <= 0xF4) {
        v = c & 0x07;
        need = 3;
    } else {
        return 0;
    }
    if (i + need >= n)
        return 0;
    for (size_t k = 1; k <= need; k++) {
        unsigned c2 = s[i + k];
        if ((c2 & 0xC0) != 0x80)
            return 0;
        v = (v << 6) | (c2 & 0x3F);
    }
    if ((need == 2 && v < 0x800) || (need == 3 && v < 0x10000) ||
        v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF))
        return 0;
    *cp = v;
    *pos = i + need + 1;
    return 1;
}

static int utf8_valid_with_nul(const char *s, size_t n, int allow_nul)
{
    size_t pos = 0;
    uint32_t cp;
    while (pos < n) {
        if (!utf8_next((const unsigned char *)s, n, &pos, &cp))
            return 0;
        if (cp == 0 && !allow_nul)
            return 0; /* source code may not contain an embedded NUL */
    }
    return 1;
}

static int utf8_valid(const char *s, size_t n)
{
    return utf8_valid_with_nul(s, n, 0);
}

/*
 * Common Unicode letter ranges.  This covers the Latin, Greek, Cyrillic,
 * Hebrew, Arabic, Indic, South-East Asian, CJK and Hangul scripts, which is
 * far more than the Dutch identifiers the language needs.  Combining marks
 * U+0300..U+036F are accepted as continuation characters, as in the
 * reference lexer.
 */
static int cp_is_alpha(uint32_t c)
{
    static const uint32_t ranges[][2] = {
        {0x00AA, 0x00AA}, {0x00B5, 0x00B5}, {0x00BA, 0x00BA},
        {0x00C0, 0x00D6}, {0x00D8, 0x00F6}, {0x00F8, 0x02C1},
        {0x02C6, 0x02D1}, {0x02E0, 0x02E4}, {0x02EC, 0x02EC},
        {0x02EE, 0x02EE}, {0x0370, 0x0374}, {0x0376, 0x0377},
        {0x037A, 0x037D}, {0x037F, 0x037F}, {0x0386, 0x0386},
        {0x0388, 0x038A}, {0x038C, 0x038C}, {0x038E, 0x03A1},
        {0x03A3, 0x03F5}, {0x03F7, 0x0481}, {0x048A, 0x052F},
        {0x0531, 0x0556}, {0x0559, 0x0559}, {0x0560, 0x0588},
        {0x05D0, 0x05EA}, {0x05EF, 0x05F2}, {0x0620, 0x064A},
        {0x066E, 0x066F}, {0x0671, 0x06D3}, {0x06D5, 0x06D5},
        {0x06E5, 0x06E6}, {0x06EE, 0x06EF}, {0x06FA, 0x06FC},
        {0x06FF, 0x06FF}, {0x0710, 0x0710}, {0x0712, 0x072F},
        {0x074D, 0x07A5}, {0x07B1, 0x07B1}, {0x07CA, 0x07EA},
        {0x0800, 0x0815}, {0x0840, 0x0858}, {0x08A0, 0x08B4},
        {0x08E2, 0x08E2}, {0x0904, 0x0939}, {0x093D, 0x093D},
        {0x0950, 0x0950}, {0x0958, 0x0961}, {0x0971, 0x0980},
        {0x0985, 0x098C}, {0x098F, 0x0990}, {0x0993, 0x09A8},
        {0x09AA, 0x09B0}, {0x09B2, 0x09B2}, {0x09B6, 0x09B9},
        {0x09BD, 0x09BD}, {0x09CE, 0x09CE}, {0x09DC, 0x09DD},
        {0x09DF, 0x09E1}, {0x09F0, 0x09F1}, {0x0A05, 0x0A0A},
        {0x0A0F, 0x0A10}, {0x0A13, 0x0A28}, {0x0A2A, 0x0A30},
        {0x0A32, 0x0A33}, {0x0A35, 0x0A36}, {0x0A38, 0x0A39},
        {0x0A59, 0x0A5C}, {0x0A5E, 0x0A5E}, {0x0A72, 0x0A74},
        {0x0A85, 0x0A8D}, {0x0A8F, 0x0A91}, {0x0A93, 0x0AA8},
        {0x0AAA, 0x0AB0}, {0x0AB2, 0x0AB3}, {0x0AB5, 0x0AB9},
        {0x0ABD, 0x0ABD}, {0x0AD0, 0x0AD0}, {0x0AE0, 0x0AE1},
        {0x0AF9, 0x0AF9}, {0x0B05, 0x0B0C}, {0x0B0F, 0x0B10},
        {0x0B13, 0x0B28}, {0x0B2A, 0x0B30}, {0x0B32, 0x0B33},
        {0x0B35, 0x0B39}, {0x0B3D, 0x0B3D}, {0x0B5C, 0x0B5D},
        {0x0B5F, 0x0B61}, {0x0B71, 0x0B71}, {0x0B83, 0x0B83},
        {0x0B85, 0x0B8A}, {0x0B8E, 0x0B90}, {0x0B92, 0x0B95},
        {0x0B99, 0x0B9A}, {0x0B9C, 0x0B9C}, {0x0B9E, 0x0B9F},
        {0x0BA3, 0x0BA4}, {0x0BA8, 0x0BAA}, {0x0BAE, 0x0BB9},
        {0x0BD0, 0x0BD0}, {0x0C05, 0x0C0C}, {0x0C0E, 0x0C10},
        {0x0C12, 0x0C28}, {0x0C2A, 0x0C39}, {0x0C3D, 0x0C3D},
        {0x0C58, 0x0C5A}, {0x0C60, 0x0C61}, {0x0C80, 0x0C80},
        {0x0C85, 0x0C8C}, {0x0C8E, 0x0C90}, {0x0C92, 0x0CA8},
        {0x0CAA, 0x0CB3}, {0x0CB5, 0x0CB9}, {0x0CBD, 0x0CBD},
        {0x0CDE, 0x0CDE}, {0x0CE0, 0x0CE1}, {0x0CF1, 0x0CF2},
        {0x0D05, 0x0D0C}, {0x0D0E, 0x0D10}, {0x0D12, 0x0D3A},
        {0x0D3D, 0x0D3D}, {0x0D4E, 0x0D4E}, {0x0D54, 0x0D56},
        {0x0D5F, 0x0D61}, {0x0D7A, 0x0D7F}, {0x0D85, 0x0D96},
        {0x0D9A, 0x0DB1}, {0x0DB3, 0x0DBB}, {0x0DBD, 0x0DBD},
        {0x0DC0, 0x0DC6}, {0x0E01, 0x0E30}, {0x0E32, 0x0E33},
        {0x0E40, 0x0E46}, {0x0E81, 0x0E82}, {0x0E84, 0x0E84},
        {0x0E87, 0x0E88}, {0x0E8A, 0x0E8A}, {0x0E8D, 0x0E8D},
        {0x0E94, 0x0E97}, {0x0E99, 0x0E9F}, {0x0EA1, 0x0EA3},
        {0x0EA5, 0x0EA5}, {0x0EA7, 0x0EA7}, {0x0EAA, 0x0EAB},
        {0x0EAD, 0x0EB0}, {0x0EB2, 0x0EB3}, {0x0EBD, 0x0EBD},
        {0x0EC0, 0x0EC4}, {0x0EC6, 0x0EC6}, {0x0EDC, 0x0EDF},
        {0x0F00, 0x0F00}, {0x0F40, 0x0F47}, {0x0F49, 0x0F6C},
        {0x0F88, 0x0F8C}, {0x1000, 0x102A}, {0x103F, 0x103F},
        {0x1050, 0x1055}, {0x105A, 0x105D}, {0x1061, 0x1061},
        {0x1065, 0x1066}, {0x106E, 0x1070}, {0x1075, 0x1081},
        {0x108E, 0x108E}, {0x10A0, 0x10C5}, {0x10C7, 0x10C7},
        {0x10CD, 0x10CD}, {0x10D0, 0x10FA}, {0x10FC, 0x1248},
        {0x124A, 0x124D}, {0x1250, 0x1256}, {0x1258, 0x1258},
        {0x125A, 0x125D}, {0x1260, 0x1288}, {0x128A, 0x128D},
        {0x1290, 0x12B0}, {0x12B2, 0x12B5}, {0x12B8, 0x12BE},
        {0x12C0, 0x12C0}, {0x12C2, 0x12C5}, {0x12C8, 0x12D6},
        {0x12D8, 0x1310}, {0x1312, 0x1315}, {0x1318, 0x135A},
        {0x1380, 0x138F}, {0x13A0, 0x13F5}, {0x13F8, 0x13FD},
        {0x1401, 0x166C}, {0x166F, 0x167F}, {0x1681, 0x169A},
        {0x16A0, 0x16EA}, {0x16F1, 0x16F8}, {0x1700, 0x170C},
        {0x170E, 0x1711}, {0x1720, 0x1731}, {0x1740, 0x1751},
        {0x1760, 0x176C}, {0x176E, 0x1770}, {0x1780, 0x17B3},
        {0x17D7, 0x17D7}, {0x17DC, 0x17DC}, {0x1820, 0x1878},
        {0x1880, 0x1884}, {0x1887, 0x18A8}, {0x18AA, 0x18AA},
        {0x18B0, 0x18F5}, {0x1900, 0x191E}, {0x1950, 0x196D},
        {0x1970, 0x1974}, {0x1980, 0x19AB}, {0x19B0, 0x19C9},
        {0x1A00, 0x1A16}, {0x1A20, 0x1A54}, {0x1AA7, 0x1AA7},
        {0x1B05, 0x1B33}, {0x1B45, 0x1B4B}, {0x1B83, 0x1BA0},
        {0x1BAE, 0x1BAF}, {0x1BBA, 0x1BE5}, {0x1C00, 0x1C23},
        {0x1C4D, 0x1C4F}, {0x1C5A, 0x1C7D}, {0x1C80, 0x1C88},
        {0x1C90, 0x1CBA}, {0x1CBD, 0x1CBF}, {0x1CE9, 0x1CEC},
        {0x1CEE, 0x1CF3}, {0x1CF5, 0x1CF6}, {0x1D00, 0x1DBF},
        {0x1E00, 0x1F15}, {0x1F18, 0x1F1D}, {0x1F20, 0x1F45},
        {0x1F48, 0x1F4D}, {0x1F50, 0x1F57}, {0x1F59, 0x1F59},
        {0x1F5B, 0x1F5B}, {0x1F5D, 0x1F5D}, {0x1F5F, 0x1F7D},
        {0x1F80, 0x1FB4}, {0x1FB6, 0x1FBC}, {0x1FBE, 0x1FBE},
        {0x1FC2, 0x1FC4}, {0x1FC6, 0x1FCC}, {0x1FD0, 0x1FD3},
        {0x1FD6, 0x1FDB}, {0x1FE0, 0x1FEC}, {0x1FF2, 0x1FF4},
        {0x1FF6, 0x1FFC}, {0x2071, 0x2071}, {0x207F, 0x207F},
        {0x2090, 0x209C}, {0x2102, 0x2102}, {0x2107, 0x2107},
        {0x210A, 0x2113}, {0x2115, 0x2115}, {0x2119, 0x211D},
        {0x2124, 0x2124}, {0x2126, 0x2126}, {0x2128, 0x2128},
        {0x212A, 0x212D}, {0x212F, 0x2139}, {0x213C, 0x213F},
        {0x2145, 0x2149}, {0x214E, 0x214E}, {0x2183, 0x2184},
        {0x2C00, 0x2C2E}, {0x2C30, 0x2C5E}, {0x2C60, 0x2CE4},
        {0x2CEB, 0x2CEE}, {0x2CF2, 0x2CF3}, {0x2D00, 0x2D25},
        {0x2D27, 0x2D27}, {0x2D2D, 0x2D2D}, {0x2D30, 0x2D67},
        {0x2D6F, 0x2D6F}, {0x2D80, 0x2D96}, {0x2DA0, 0x2DA6},
        {0x2DA8, 0x2DAE}, {0x2DB0, 0x2DB6}, {0x2DB8, 0x2DBE},
        {0x2DC0, 0x2DC6}, {0x2DC8, 0x2DCE}, {0x2DD0, 0x2DD6},
        {0x2DD8, 0x2DDE}, {0x2E2F, 0x2E2F}, {0x3005, 0x3006},
        {0x3031, 0x3035}, {0x303B, 0x303C}, {0x3041, 0x3096},
        {0x309D, 0x309F}, {0x30A1, 0x30FA}, {0x30FC, 0x30FF},
        {0x3105, 0x312F}, {0x3131, 0x318E}, {0x31A0, 0x31BF},
        {0x31F0, 0x31FF}, {0x3400, 0x4DBF}, {0x4E00, 0x9FFF},
        {0xA000, 0xA48C}, {0xA4D0, 0xA4FD}, {0xA500, 0xA60C},
        {0xA610, 0xA61F}, {0xA62A, 0xA62B}, {0xA640, 0xA66E},
        {0xA67F, 0xA69D}, {0xA6A0, 0xA6E5}, {0xA717, 0xA71F},
        {0xA722, 0xA788}, {0xA78B, 0xA7BF}, {0xA7C2, 0xA7CA},
        {0xA7D0, 0xA7D9}, {0xA7F5, 0xA801}, {0xA803, 0xA805},
        {0xA807, 0xA80A}, {0xA80C, 0xA822}, {0xA840, 0xA873},
        {0xA882, 0xA8B3}, {0xA8F2, 0xA8F7}, {0xA8FB, 0xA8FB},
        {0xA8FD, 0xA8FE}, {0xA90A, 0xA925}, {0xA930, 0xA946},
        {0xA960, 0xA97C}, {0xA984, 0xA9B2}, {0xA9CF, 0xA9CF},
        {0xA9E0, 0xA9E4}, {0xA9E6, 0xA9EF}, {0xA9FA, 0xA9FE},
        {0xAA00, 0xAA28}, {0xAA40, 0xAA42}, {0xAA44, 0xAA4B},
        {0xAA60, 0xAA76}, {0xAA7A, 0xAA7A}, {0xAA7E, 0xAAAF},
        {0xAAB1, 0xAAB1}, {0xAAB5, 0xAAB6}, {0xAAB9, 0xAABD},
        {0xAAC0, 0xAAC0}, {0xAAC2, 0xAAC2}, {0xAADB, 0xAADD},
        {0xAAE0, 0xAAEA}, {0xAAF2, 0xAAF4}, {0xAB01, 0xAB06},
        {0xAB09, 0xAB0E}, {0xAB11, 0xAB16}, {0xAB20, 0xAB26},
        {0xAB28, 0xAB2E}, {0xAB30, 0xAB5A}, {0xAB5C, 0xAB69},
        {0xAB70, 0xABE2}, {0xAC00, 0xD7A3}, {0xD7B0, 0xD7C6},
        {0xD7CB, 0xD7FB}, {0xF900, 0xFA6D}, {0xFA70, 0xFAD9},
        {0xFB00, 0xFB06}, {0xFB13, 0xFB17}, {0xFB1D, 0xFB1D},
        {0xFB1F, 0xFB28}, {0xFB2A, 0xFB36}, {0xFB38, 0xFB3C},
        {0xFB3E, 0xFB3E}, {0xFB40, 0xFB41}, {0xFB43, 0xFB44},
        {0xFB46, 0xFBB1}, {0xFBD3, 0xFD3D}, {0xFD50, 0xFD8F},
        {0xFD92, 0xFDC7}, {0xFDF0, 0xFDFB}, {0xFE70, 0xFE74},
        {0xFE76, 0xFEFC}, {0xFF21, 0xFF3A}, {0xFF41, 0xFF5A},
        {0xFF66, 0xFFBE}, {0xFFC2, 0xFFC7}, {0xFFCA, 0xFFCF},
        {0xFFD2, 0xFFD7}, {0xFFDA, 0xFFDC}
    };
    if (c < 128)
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
    size_t lo = 0, hi = sizeof(ranges) / sizeof(ranges[0]);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (c < ranges[mid][0])
            hi = mid;
        else if (c > ranges[mid][1])
            lo = mid + 1;
        else
            return 1;
    }
    return 0;
}

static int cp_is_ident_start(uint32_t c)
{
    return c == '_' || cp_is_alpha(c);
}

static int cp_is_ident_continue(uint32_t c)
{
    return c == '_' || (c >= '0' && c <= '9') || cp_is_alpha(c) ||
           (c >= 0x0300 && c <= 0x036F);
}

/* ------------------------------------------------------------------------- */
/* Tokens and lexer                                                          */
/* ------------------------------------------------------------------------- */

typedef enum {
    T_EOF = 0,
    T_IDENT, T_INT, T_STR,
    T_DOMAIN, T_VARIABLE, T_IN, T_CONSTRAINT, T_SOLVE, T_PRINT,
    T_LET, T_STEL, T_IF, T_ELSE, T_WHILE, T_FUNC, T_RETURN, T_READ,
    T_AND, T_OR, T_NOT, T_TRUE, T_FALSE,
    T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PERCENT,
    T_EQEQ, T_NOTEQ, T_LT, T_LE, T_GT, T_GE, T_ASSIGN,
    T_LPAREN, T_RPAREN, T_LBRACE, T_RBRACE, T_COMMA, T_DOTDOT
} TokKind;

typedef struct {
    TokKind kind;
    int line;
    long long ival;
    const char *sval;
    size_t slen;
} Token;

static const char *token_name(TokKind k)
{
    switch (k) {
    case T_DOMAIN: return "domein";
    case T_VARIABLE: return "variabele";
    case T_IN: return "in";
    case T_CONSTRAINT: return "beperking";
    case T_SOLVE: return "oplossen";
    case T_PRINT: return "toon";
    case T_LET: return "laat";
    case T_STEL: return "stel";
    case T_IF: return "als";
    case T_ELSE: return "anders";
    case T_WHILE: return "zolang";
    case T_FUNC: return "functie";
    case T_RETURN: return "geef";
    case T_READ: return "lees";
    case T_AND: return "en";
    case T_OR: return "of";
    case T_NOT: return "niet";
    case T_TRUE: return "waar";
    case T_FALSE: return "onwaar";
    case T_PLUS: return "+";
    case T_MINUS: return "-";
    case T_STAR: return "*";
    case T_SLASH: return "/";
    case T_PERCENT: return "%";
    case T_EQEQ: return "==";
    case T_NOTEQ: return "!=";
    case T_LT: return "<";
    case T_LE: return "<=";
    case T_GT: return ">";
    case T_GE: return ">=";
    case T_ASSIGN: return "=";
    case T_LPAREN: return "(";
    case T_RPAREN: return ")";
    case T_LBRACE: return "{";
    case T_RBRACE: return "}";
    case T_COMMA: return ",";
    case T_DOTDOT: return "..";
    case T_EOF: return "<einde>";
    default: return "";
    }
}

static void token_describe(const Token *t, char *buf, size_t n)
{
    if (t->kind == T_IDENT)
        snprintf(buf, n, "identificatie '%s'", t->sval);
    else if (t->kind == T_INT)
        snprintf(buf, n, "geheel getal %lld", t->ival);
    else if (t->kind == T_STR)
        snprintf(buf, n, "tekenreeks");
    else if (t->kind == T_EOF)
        snprintf(buf, n, "einde invoer");
    else
        snprintf(buf, n, "'%s'", token_name(t->kind));
}

typedef struct {
    Token *items;
    int n;
    int cap;
} TokenVec;

static void token_push(Arena *a, TokenVec *v, Token t)
{
    if (v->n == v->cap) {
        int cap = v->cap ? v->cap * 2 : 64;
        v->items = arena_grow(a, v->items, (size_t)v->n * sizeof(Token),
                              (size_t)cap * sizeof(Token));
        v->cap = cap;
    }
    v->items[v->n++] = t;
}

static TokKind keyword_kind(const char *s)
{
    struct { const char *word; TokKind kind; } tab[] = {
        {"domein", T_DOMAIN}, {"variabele", T_VARIABLE}, {"in", T_IN},
        {"beperking", T_CONSTRAINT}, {"oplossen", T_SOLVE}, {"toon", T_PRINT},
        {"laat", T_LET}, {"stel", T_STEL}, {"als", T_IF}, {"anders", T_ELSE},
        {"zolang", T_WHILE}, {"functie", T_FUNC}, {"geef", T_RETURN},
        {"lees", T_READ}, {"en", T_AND}, {"of", T_OR}, {"niet", T_NOT},
        {"waar", T_TRUE}, {"onwaar", T_FALSE}
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (strcmp(s, tab[i].word) == 0)
            return tab[i].kind;
    return T_IDENT;
}

static int lex_source(Arena *arena, const char *src, size_t len,
                      TokenVec *out, Error *err)
{
    out->items = NULL;
    out->n = 0;
    out->cap = 0;
    if (!utf8_valid(src, len))
        return error_set(err, 1, "broncode is geen geldige UTF-8");

    size_t i = 0;
    int line = 1;
    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\n') {
            line++;
            i++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            i++;
            continue;
        }
        if (c == '#') {
            while (i < len && src[i] != '\n')
                i++;
            continue;
        }
        if (c >= '0' && c <= '9') {
            size_t start = i;
            unsigned long long acc = 0;
            int overflow = 0;
            while (i < len && src[i] >= '0' && src[i] <= '9') {
                unsigned d = (unsigned)(src[i] - '0');
                if (acc > ((unsigned long long)LLONG_MAX - d) / 10)
                    overflow = 1;
                else if (!overflow)
                    acc = acc * 10 + d;
                i++;
            }
            if (overflow)
                return error_set(err, line, "geheel getal '%.*s' valt buiten het bereik",
                                 (int)(i - start), src + start);
            Token t = {T_INT, line, (long long)acc, NULL, 0};
            token_push(arena, out, t);
            continue;
        }
        uint32_t cp = 0;
        size_t after = i;
        if (utf8_next((const unsigned char *)src, len, &after, &cp) &&
            cp_is_ident_start(cp)) {
            size_t start = i;
            i = after;
            while (i < len) {
                uint32_t cc = 0;
                size_t next = i;
                if (!utf8_next((const unsigned char *)src, len, &next, &cc))
                    break;
                if (!cp_is_ident_continue(cc))
                    break;
                i = next;
            }
            char *word = arena_strndup(arena, src + start, i - start);
            Token t = {keyword_kind(word), line, 0, word, i - start};
            token_push(arena, out, t);
            continue;
        }
        if (c == '"') {
            int start_line = line;
            i++;
            ByteBuf b;
            bb_init(&b);
            for (;;) {
                if (i >= len) {
                    bb_free(&b);
                    return error_set(err, start_line, "niet-afgesloten tekenreeks");
                }
                unsigned char ch = (unsigned char)src[i];
                if (ch == '"') {
                    i++;
                    break;
                }
                if (ch == '\\') {
                    i++;
                    if (i >= len) {
                        bb_free(&b);
                        return error_set(err, start_line,
                                         "niet-afgesloten escape in tekenreeks");
                    }
                    char esc = src[i];
                    switch (esc) {
                    case 'n': bb_putc(&b, '\n'); break;
                    case 't': bb_putc(&b, '\t'); break;
                    case 'r': bb_putc(&b, '\r'); break;
                    case '"': bb_putc(&b, '"'); break;
                    case '\\': bb_putc(&b, '\\'); break;
                    default: {
                        uint32_t bad = 0;
                        size_t at = i;
                        if (!utf8_next((const unsigned char *)src, len, &at, &bad))
                            bad = (unsigned char)esc;
                        char glyph[8];
                        if (bad < 128)
                            snprintf(glyph, sizeof(glyph), "%c", (int)bad);
                        else {
                            size_t k = at - i;
                            if (k >= sizeof(glyph))
                                k = sizeof(glyph) - 1;
                            memcpy(glyph, src + i, k);
                            glyph[k] = '\0';
                        }
                        bb_free(&b);
                        return error_set(err, line,
                                         "onbekende escape-reeks '\\%s'", glyph);
                    }
                    }
                    i++;
                } else if (ch == '\n') {
                    bb_free(&b);
                    return error_set(err, start_line, "niet-afgesloten tekenreeks");
                } else {
                    bb_putc(&b, (char)ch);
                    i++;
                }
            }
            Token t = {T_STR, start_line, 0, NULL, b.len};
            t.sval = b.data ? arena_strndup(arena, b.data, b.len) : "";
            bb_free(&b);
            token_push(arena, out, t);
            continue;
        }
        TokKind kind;
        size_t adv = 1;
        switch (c) {
        case '=':
            if (i + 1 < len && src[i + 1] == '=') { kind = T_EQEQ; adv = 2; }
            else kind = T_ASSIGN;
            break;
        case '!':
            if (i + 1 < len && src[i + 1] == '=') { kind = T_NOTEQ; adv = 2; }
            else return error_set(err, line,
                                  "onverwacht teken '!'; gebruik '!=' voor ongelijkheid");
            break;
        case '<':
            if (i + 1 < len && src[i + 1] == '=') { kind = T_LE; adv = 2; }
            else kind = T_LT;
            break;
        case '>':
            if (i + 1 < len && src[i + 1] == '=') { kind = T_GE; adv = 2; }
            else kind = T_GT;
            break;
        case '.':
            if (i + 1 < len && src[i + 1] == '.') { kind = T_DOTDOT; adv = 2; }
            else return error_set(err, line,
                                  "onverwacht '.'; gebruik '..' voor een inclusief geheel bereik");
            break;
        case '+': kind = T_PLUS; break;
        case '-': kind = T_MINUS; break;
        case '*': kind = T_STAR; break;
        case '/': kind = T_SLASH; break;
        case '%': kind = T_PERCENT; break;
        case '(': kind = T_LPAREN; break;
        case ')': kind = T_RPAREN; break;
        case '{': kind = T_LBRACE; break;
        case '}': kind = T_RBRACE; break;
        case ',': kind = T_COMMA; break;
        default: {
            uint32_t bad = 0;
            size_t at = i;
            if (!utf8_next((const unsigned char *)src, len, &at, &bad)) {
                return error_set(err, line, "onverwacht teken");
            }
            return error_set(err, line, "onverwacht teken '%.*s'",
                             (int)(at - i), src + i);
        }
        }
        Token t = {kind, line, 0, NULL, 0};
        token_push(arena, out, t);
        i += adv;
    }
    Token eof = {T_EOF, line, 0, NULL, 0};
    token_push(arena, out, eof);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Abstract syntax tree and recursive-descent parser                         */
/* ------------------------------------------------------------------------- */

typedef enum {
    E_INT, E_STR, E_BOOL, E_VAR, E_UNARY, E_BINARY, E_CALL
} ExprKind;

typedef enum {
    B_ADD, B_SUB, B_MUL, B_DIV, B_MOD,
    B_EQ, B_NE, B_LT, B_LE, B_GT, B_GE, B_AND, B_OR
} BinOp;

typedef enum { U_NEG, U_NOT } UnOp;

typedef struct Expr Expr;
struct Expr {
    ExprKind kind;
    int line;
    union {
        long long i;
        struct { const char *data; size_t len; } str;
        int b;
        const char *name;
        struct { UnOp op; Expr *inner; } unary;
        struct { BinOp op; Expr *left; Expr *right; } binary;
        struct { const char *name; Expr **args; int nargs; int cap; } call;
    } u;
};

typedef struct Stmt Stmt;
typedef enum {
    S_PRINT, S_DECLARE, S_ASSIGN, S_EXPR, S_IF, S_WHILE, S_RETURN, S_SOLVE
} StmtKind;

typedef struct {
    Stmt **items;
    int n;
    int cap;
} StmtList;

typedef struct {
    const char **items;
    int n;
    int cap;
} StrList;

typedef struct {
    long long *items;
    int n;
    int cap;
} LongList;

struct Stmt {
    StmtKind kind;
    int line;
    union {
        Expr *expr; /* PRINT, EXPR and RETURN */
        struct { const char *name; Expr *expr; int mutable; } declare;
        struct { const char *name; Expr *expr; } assign;
        struct { Expr *cond; StmtList then_body; StmtList else_body; } ifs;
        struct { Expr *cond; StmtList body; } whiles;
        StmtList body; /* SOLVE */
    } u;
};

static void call_arg_push(Arena *a, Expr *call, Expr *arg)
{
    if (call->u.call.nargs == call->u.call.cap) {
        int cap = call->u.call.cap ? call->u.call.cap * 2 : 4;
        call->u.call.args = arena_grow(
            a, call->u.call.args, (size_t)call->u.call.nargs * sizeof(Expr *),
            (size_t)cap * sizeof(Expr *));
        call->u.call.cap = cap;
    }
    call->u.call.args[call->u.call.nargs++] = arg;
}

static void stmt_list_push(Arena *a, StmtList *v, Stmt *s)
{
    if (v->n == v->cap) {
        int cap = v->cap ? v->cap * 2 : 4;
        v->items = arena_grow(a, v->items, (size_t)v->n * sizeof(Stmt *),
                              (size_t)cap * sizeof(Stmt *));
        v->cap = cap;
    }
    v->items[v->n++] = s;
}

static void str_list_push(Arena *a, StrList *v, const char *s)
{
    if (v->n == v->cap) {
        int cap = v->cap ? v->cap * 2 : 4;
        v->items = arena_grow(a, v->items, (size_t)v->n * sizeof(const char *),
                              (size_t)cap * sizeof(const char *));
        v->cap = cap;
    }
    v->items[v->n++] = s;
}

static void long_list_push(Arena *a, LongList *v, long long value)
{
    if (v->n == v->cap) {
        int cap = v->cap ? v->cap * 2 : 8;
        v->items = arena_grow(a, v->items, (size_t)v->n * sizeof(long long),
                              (size_t)cap * sizeof(long long));
        v->cap = cap;
    }
    v->items[v->n++] = value;
}

typedef enum { I_DOMAIN, I_VAR, I_CONSTRAINT, I_FUNCTION, I_STMT } ItemKind;

typedef struct {
    ItemKind kind;
    int line;
    union {
        struct { const char *name; LongList values; } domain;
        struct { const char *name; const char *domain; } var;
        Expr *expr; /* CONSTRAINT */
        struct { const char *name; StrList params; StmtList body; } func;
        Stmt *stmt; /* STMT */
    } u;
} Item;

typedef struct {
    Item **items;
    int n;
    int cap;
} Program;

typedef struct {
    Arena *arena;
    Token *toks;
    int ntoks;
    int pos;
    Error *err;
} Parser;

static const Token *pk(const Parser *p, int off)
{
    int i = p->pos + off;
    if (i < 0 || i >= p->ntoks)
        return NULL;
    return &p->toks[i];
}

static TokKind pkind(const Parser *p)
{
    const Token *t = pk(p, 0);
    return t ? t->kind : T_EOF;
}

static int pline(const Parser *p)
{
    const Token *t = pk(p, 0);
    return t ? t->line : 1;
}

static int peat(Parser *p, TokKind k)
{
    if (pkind(p) == k) {
        p->pos++;
        return 1;
    }
    return 0;
}

static int pexpect(Parser *p, TokKind k, const char *what)
{
    if (pkind(p) == k) {
        p->pos++;
        return 0;
    }
    char found[300];
    const Token *t = pk(p, 0);
    token_describe(t, found, sizeof(found));
    return error_set(p->err, t->line, "expected %s, found %s", what, found);
}

static const char *pexpect_ident(Parser *p, const char *what)
{
    const Token *t = pk(p, 0);
    if (t->kind == T_IDENT) {
        p->pos++;
        return t->sval;
    }
    char found[300];
    token_describe(t, found, sizeof(found));
    error_set(p->err, t->line, "expected %s, found %s", what, found);
    return NULL;
}

static Expr *new_expr(Parser *p, ExprKind kind, int line)
{
    Expr *e = arena_alloc(p->arena, sizeof(*e));
    e->kind = kind;
    e->line = line;
    return e;
}

static Stmt *new_stmt(Parser *p, StmtKind kind, int line)
{
    Stmt *s = arena_alloc(p->arena, sizeof(*s));
    s->kind = kind;
    s->line = line;
    return s;
}

static Expr *parse_expr(Parser *p);
static Stmt *parse_stmt(Parser *p);

static Expr *make_binary(Parser *p, BinOp op, Expr *left, Expr *right, int line)
{
    Expr *e = new_expr(p, E_BINARY, line);
    e->u.binary.op = op;
    e->u.binary.left = left;
    e->u.binary.right = right;
    return e;
}

static Expr *parse_and(Parser *p);
static Expr *parse_or(Parser *p)
{
    Expr *left = parse_and(p);
    while (left && pkind(p) == T_OR) {
        int line = pline(p);
        p->pos++;
        Expr *right = parse_and(p);
        if (!right)
            return NULL;
        left = make_binary(p, B_OR, left, right, line);
    }
    return left;
}

static Expr *parse_not(Parser *p);
static Expr *parse_comparison(Parser *p);
static Expr *parse_additive(Parser *p);
static Expr *parse_multiplicative(Parser *p);
static Expr *parse_unary(Parser *p);
static Expr *parse_primary(Parser *p);

static Expr *parse_and(Parser *p)
{
    Expr *left = parse_not(p);
    while (left && pkind(p) == T_AND) {
        int line = pline(p);
        p->pos++;
        Expr *right = parse_not(p);
        if (!right)
            return NULL;
        left = make_binary(p, B_AND, left, right, line);
    }
    return left;
}

static Expr *parse_not(Parser *p)
{
    if (pkind(p) == T_NOT) {
        int line = pline(p);
        p->pos++;
        Expr *inner = parse_not(p);
        if (!inner)
            return NULL;
        Expr *e = new_expr(p, E_UNARY, line);
        e->u.unary.op = U_NOT;
        e->u.unary.inner = inner;
        return e;
    }
    return parse_comparison(p);
}

static Expr *parse_comparison(Parser *p)
{
    Expr *left = parse_additive(p);
    if (!left)
        return NULL;
    for (;;) {
        BinOp op;
        switch (pkind(p)) {
        case T_EQEQ: op = B_EQ; break;
        case T_NOTEQ: op = B_NE; break;
        case T_LT: op = B_LT; break;
        case T_LE: op = B_LE; break;
        case T_GT: op = B_GT; break;
        case T_GE: op = B_GE; break;
        default: return left;
        }
        int line = pline(p);
        p->pos++;
        Expr *right = parse_additive(p);
        if (!right)
            return NULL;
        left = make_binary(p, op, left, right, line);
    }
}

static Expr *parse_additive(Parser *p)
{
    Expr *left = parse_multiplicative(p);
    if (!left)
        return NULL;
    for (;;) {
        BinOp op;
        if (pkind(p) == T_PLUS)
            op = B_ADD;
        else if (pkind(p) == T_MINUS)
            op = B_SUB;
        else
            return left;
        int line = pline(p);
        p->pos++;
        Expr *right = parse_multiplicative(p);
        if (!right)
            return NULL;
        left = make_binary(p, op, left, right, line);
    }
}

static Expr *parse_multiplicative(Parser *p)
{
    Expr *left = parse_unary(p);
    if (!left)
        return NULL;
    for (;;) {
        BinOp op;
        if (pkind(p) == T_STAR)
            op = B_MUL;
        else if (pkind(p) == T_SLASH)
            op = B_DIV;
        else if (pkind(p) == T_PERCENT)
            op = B_MOD;
        else
            return left;
        int line = pline(p);
        p->pos++;
        Expr *right = parse_unary(p);
        if (!right)
            return NULL;
        left = make_binary(p, op, left, right, line);
    }
}

static Expr *parse_unary(Parser *p)
{
    if (pkind(p) == T_MINUS) {
        int line = pline(p);
        p->pos++;
        Expr *inner = parse_unary(p);
        if (!inner)
            return NULL;
        Expr *e = new_expr(p, E_UNARY, line);
        e->u.unary.op = U_NEG;
        e->u.unary.inner = inner;
        return e;
    }
    return parse_primary(p);
}

static Expr *parse_call(Parser *p, const char *name, int line)
{
    Expr *e = new_expr(p, E_CALL, line);
    e->u.call.name = name;
    if (!peat(p, T_RPAREN)) {
        for (;;) {
            Expr *arg = parse_expr(p);
            if (!arg)
                return NULL;
            call_arg_push(p->arena, e, arg);
            if (peat(p, T_COMMA))
                continue;
            if (pexpect(p, T_RPAREN, "')' om de aanroep te sluiten"))
                return NULL;
            break;
        }
    }
    return e;
}

static Expr *parse_primary(Parser *p)
{
    const Token *t = pk(p, 0);
    int line = pline(p);
    switch (t->kind) {
    case T_INT: {
        p->pos++;
        Expr *e = new_expr(p, E_INT, line);
        e->u.i = t->ival;
        return e;
    }
    case T_STR: {
        p->pos++;
        Expr *e = new_expr(p, E_STR, line);
        e->u.str.data = t->sval;
        e->u.str.len = t->slen;
        return e;
    }
    case T_TRUE: {
        p->pos++;
        Expr *e = new_expr(p, E_BOOL, line);
        e->u.b = 1;
        return e;
    }
    case T_FALSE: {
        p->pos++;
        Expr *e = new_expr(p, E_BOOL, line);
        e->u.b = 0;
        return e;
    }
    case T_READ: {
        p->pos++;
        if (pexpect(p, T_LPAREN, "'(' na 'lees'"))
            return NULL;
        Expr *arg = parse_expr(p);
        if (!arg)
            return NULL;
        if (pexpect(p, T_RPAREN, "')' na het pad van 'lees'"))
            return NULL;
        Expr *e = new_expr(p, E_CALL, line);
        e->u.call.name = "lees";
        call_arg_push(p->arena, e, arg);
        return e;
    }
    case T_IDENT: {
        const char *name = t->sval;
        p->pos++;
        if (peat(p, T_LPAREN))
            return parse_call(p, name, line);
        Expr *e = new_expr(p, E_VAR, line);
        e->u.name = name;
        return e;
    }
    case T_LPAREN: {
        p->pos++;
        Expr *e = parse_expr(p);
        if (!e)
            return NULL;
        if (pexpect(p, T_RPAREN, "')' om de expressie te sluiten"))
            return NULL;
        return e;
    }
    default: {
        char found[300];
        token_describe(t, found, sizeof(found));
        error_set(p->err, line, "verwacht een expressie, maar vond %s", found);
        return NULL;
    }
    }
}

static Expr *parse_expr(Parser *p)
{
    return parse_or(p);
}

static int parse_signed_int(Parser *p, const char *what, long long *out)
{
    int neg = peat(p, T_MINUS);
    const Token *t = pk(p, 0);
    if (t->kind == T_INT) {
        p->pos++;
        *out = neg ? -t->ival : t->ival;
        return 0;
    }
    char found[300];
    token_describe(t, found, sizeof(found));
    return error_set(p->err, t->line,
                     "verwacht een geheel getal %s, maar vond %s", what, found);
}

static int parse_domain_values(Parser *p, int decl_line, LongList *values)
{
    if (peat(p, T_LBRACE)) {
        if (peat(p, T_RBRACE))
            return 0;
        for (;;) {
            long long v;
            if (parse_signed_int(p, "binnen een domeinverzameling", &v))
                return -1;
            long_list_push(p->arena, values, v);
            if (peat(p, T_COMMA)) {
                if (peat(p, T_RBRACE))
                    break;
                continue;
            }
            if (pexpect(p, T_RBRACE, "'}' om de domeinverzameling te sluiten"))
                return -1;
            break;
        }
        return 0;
    }
    long long lo, hi;
    if (parse_signed_int(p, "als ondergrens van het domein", &lo))
        return -1;
    if (pexpect(p, T_DOTDOT, "'..' tussen de domeingrenzen"))
        return -1;
    if (parse_signed_int(p, "als bovengrens van het domein", &hi))
        return -1;
    if (lo > hi)
        return 0;
    unsigned __int128 count =
        (unsigned __int128)(__int128)hi - (__int128)lo + 1;
    if (count > (unsigned __int128)LATTICE_DOMAIN_LIMIT) {
        char cnt[64];
        if (count > (unsigned __int128)ULLONG_MAX)
            snprintf(cnt, sizeof(cnt), ">%llu", (unsigned long long)ULLONG_MAX);
        else
            snprintf(cnt, sizeof(cnt), "%llu",
                     (unsigned long long)count);
        return error_set(p->err, decl_line,
                         "domeinbereik heeft %s waarden, boven de limiet van %lld",
                         cnt, LATTICE_DOMAIN_LIMIT);
    }
    int n = (int)count;
    long long v = lo;
    for (int i = 0; i < n; i++) {
        long_list_push(p->arena, values, v);
        if (v != hi)
            v++;
    }
    return 0;
}

static int parse_block(Parser *p, StmtList *body, const char *what)
{
    char opening[160];
    snprintf(opening, sizeof(opening), "'{' om %s te openen", what);
    if (pexpect(p, T_LBRACE, opening))
        return -1;
    while (pkind(p) != T_RBRACE) {
        if (pkind(p) == T_EOF)
            return error_set(p->err, pline(p),
                             "niet-gesloten %s; verwacht '}'", what);
        Stmt *s = parse_stmt(p);
        if (!s)
            return -1;
        stmt_list_push(p->arena, body, s);
    }
    p->pos++;
    return 0;
}

static Stmt *parse_stmt(Parser *p)
{
    const Token *t = pk(p, 0);
    int line = pline(p);
    switch (t->kind) {
    case T_PRINT: {
        p->pos++;
        Expr *e = parse_expr(p);
        if (!e)
            return NULL;
        Stmt *s = new_stmt(p, S_PRINT, line);
        s->u.expr = e;
        return s;
    }
    case T_LET:
    case T_STEL: {
        TokKind kind = t->kind;
        p->pos++;
        const char *name = pexpect_ident(p, kind == T_LET
                              ? "een bindingsnaam na 'laat'"
                              : "een variabelenaam na 'stel'");
        if (!name)
            return NULL;
        if (pexpect(p, T_ASSIGN, kind == T_LET
                    ? "'=' in een laat-binding"
                    : "'=' in een stel-binding"))
            return NULL;
        Expr *e = parse_expr(p);
        if (!e)
            return NULL;
        Stmt *s = new_stmt(p, S_DECLARE, line);
        s->u.declare.name = name;
        s->u.declare.expr = e;
        s->u.declare.mutable = kind == T_STEL;
        return s;
    }
    case T_IF: {
        p->pos++;
        Expr *cond = parse_expr(p);
        if (!cond)
            return NULL;
        StmtList then_body = {0};
        StmtList else_body = {0};
        if (parse_block(p, &then_body, "als-blok"))
            return NULL;
        if (peat(p, T_ELSE)) {
            if (pkind(p) == T_IF) {
                Stmt *inner = parse_stmt(p);
                if (!inner)
                    return NULL;
                stmt_list_push(p->arena, &else_body, inner);
            } else if (parse_block(p, &else_body, "anders-blok")) {
                return NULL;
            }
        }
        Stmt *s = new_stmt(p, S_IF, line);
        s->u.ifs.cond = cond;
        s->u.ifs.then_body = then_body;
        s->u.ifs.else_body = else_body;
        return s;
    }
    case T_WHILE: {
        p->pos++;
        Expr *cond = parse_expr(p);
        if (!cond)
            return NULL;
        StmtList body = {0};
        if (parse_block(p, &body, "zolang-blok"))
            return NULL;
        Stmt *s = new_stmt(p, S_WHILE, line);
        s->u.whiles.cond = cond;
        s->u.whiles.body = body;
        return s;
    }
    case T_RETURN: {
        p->pos++;
        Expr *e = parse_expr(p);
        if (!e)
            return NULL;
        Stmt *s = new_stmt(p, S_RETURN, line);
        s->u.expr = e;
        return s;
    }
    case T_SOLVE: {
        p->pos++;
        StmtList body = {0};
        if (parse_block(p, &body, "oplosblok"))
            return NULL;
        Stmt *s = new_stmt(p, S_SOLVE, line);
        s->u.body = body;
        return s;
    }
    case T_READ: {
        Expr *e = parse_expr(p);
        if (!e)
            return NULL;
        Stmt *s = new_stmt(p, S_EXPR, line);
        s->u.expr = e;
        return s;
    }
    case T_IDENT: {
        const char *name = t->sval;
        const Token *next = pk(p, 1);
        if (next && next->kind == T_ASSIGN) {
            p->pos += 2;
            Expr *e = parse_expr(p);
            if (!e)
                return NULL;
            Stmt *s = new_stmt(p, S_ASSIGN, line);
            s->u.assign.name = name;
            s->u.assign.expr = e;
            return s;
        }
        if (next && next->kind == T_LPAREN) {
            Expr *e = parse_expr(p);
            if (!e)
                return NULL;
            Stmt *s = new_stmt(p, S_EXPR, line);
            s->u.expr = e;
            return s;
        }
        return (error_set(p->err, line,
                          "verwacht '=' of '(' na '%s'; een losse expressie is geen instructie (top-level verwacht 'domein', 'variabele', 'beperking' of 'functie')",
                          name), NULL);
    }
    default: {
        char found[300];
        token_describe(t, found, sizeof(found));
        error_set(p->err, line,
                  "verwacht een instructie ('toon', 'laat', 'stel', 'als', 'zolang', 'geef' of 'oplossen'), maar vond %s",
                  found);
        return NULL;
    }
    }
}

static Item *new_item(Parser *p, ItemKind kind, int line)
{
    Item *it = arena_alloc(p->arena, sizeof(*it));
    it->kind = kind;
    it->line = line;
    return it;
}

static void program_push(Arena *a, Program *prog, Item *it)
{
    if (prog->n == prog->cap) {
        int cap = prog->cap ? prog->cap * 2 : 16;
        prog->items = arena_grow(a, prog->items, (size_t)prog->n * sizeof(Item *),
                                 (size_t)cap * sizeof(Item *));
        prog->cap = cap;
    }
    prog->items[prog->n++] = it;
}

static int parse_program(Arena *arena, TokenVec *toks, Program *prog, Error *err)
{
    Parser p = {arena, toks->items, toks->n, 0, err};
    prog->items = NULL;
    prog->n = 0;
    prog->cap = 0;
    while (pkind(&p) != T_EOF) {
        const Token *t = pk(&p, 0);
        int line = t->line;
        switch (t->kind) {
        case T_DOMAIN: {
            p.pos++;
            const char *name = pexpect_ident(&p, "een domeinnaam");
            if (!name)
                return -1;
            if (pexpect(&p, T_ASSIGN, "'=' na de domeinnaam"))
                return -1;
            Item *it = new_item(&p, I_DOMAIN, line);
            it->u.domain.name = name;
            if (parse_domain_values(&p, line, &it->u.domain.values))
                return -1;
            program_push(arena, prog, it);
            break;
        }
        case T_VARIABLE: {
            p.pos++;
            const char *name = pexpect_ident(&p, "een variabelenaam");
            if (!name)
                return -1;
            if (pexpect(&p, T_IN, "'in' na de variabelenaam"))
                return -1;
            const char *domain = pexpect_ident(&p, "een domeinnaam na 'in'");
            if (!domain)
                return -1;
            Item *it = new_item(&p, I_VAR, line);
            it->u.var.name = name;
            it->u.var.domain = domain;
            program_push(arena, prog, it);
            break;
        }
        case T_CONSTRAINT: {
            p.pos++;
            Expr *e = parse_expr(&p);
            if (!e)
                return -1;
            Item *it = new_item(&p, I_CONSTRAINT, line);
            it->u.expr = e;
            program_push(arena, prog, it);
            break;
        }
        case T_FUNC: {
            p.pos++;
            const char *name = pexpect_ident(&p, "een functienaam na 'functie'");
            if (!name)
                return -1;
            if (pexpect(&p, T_LPAREN, "'(' na de functienaam"))
                return -1;
            StrList params = {0};
            if (!peat(&p, T_RPAREN)) {
                for (;;) {
                    const char *param = pexpect_ident(&p, "een parameternaam");
                    if (!param)
                        return -1;
                    str_list_push(arena, &params, param);
                    if (peat(&p, T_COMMA))
                        continue;
                    if (pexpect(&p, T_RPAREN, "')' na de parameters"))
                        return -1;
                    break;
                }
            }
            StmtList body = {0};
            if (parse_block(&p, &body, "een functielichaam"))
                return -1;
            Item *it = new_item(&p, I_FUNCTION, line);
            it->u.func.name = name;
            it->u.func.params = params;
            it->u.func.body = body;
            program_push(arena, prog, it);
            break;
        }
        case T_PRINT:
        case T_LET:
        case T_STEL:
        case T_IF:
        case T_WHILE:
        case T_RETURN:
        case T_READ:
        case T_IDENT:
        case T_SOLVE: {
            Stmt *stmt = parse_stmt(&p);
            if (!stmt)
                return -1;
            Item *it = new_item(&p, I_STMT, line);
            it->u.stmt = stmt;
            program_push(arena, prog, it);
            break;
        }
        default: {
            char found[300];
            token_describe(t, found, sizeof(found));
            return error_set(err, line,
                             "verwacht 'domein', 'variabele', 'beperking', 'functie', 'toon', 'laat', 'stel', 'als', 'zolang' of 'oplossen', maar vond %s",
                             found);
        }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Static model, type inference for constraints and scope checker            */
/* ------------------------------------------------------------------------- */

typedef struct {
    const char *name;
    long long *values;
    int nvalues;
    long long order;
} VarInfo;

typedef struct {
    Expr *expr;
    int line;
    long long order;
} ConstraintInfo;

typedef struct {
    long long order;
    Stmt *stmt;
} TopStmt;

typedef struct {
    const char *name;
    StrList params;
    StmtList body;
} FuncDef;

typedef struct {
    const char *name;
    long long *values;
    int nvalues;
} DomainEntry;

typedef struct {
    VarInfo *vars;
    int nvars, capvars;
    ConstraintInfo *constraints;
    int nconstraints, capconstraints;
    TopStmt *stmts;
    int nstmts, capstmts;
    FuncDef *funcs;
    int nfuncs, capfuncs;
    DomainEntry *domains;
    int ndomains, capdomains;
} Model;

static int is_builtin_call(const char *name)
{
    return strcmp(name, "alle_verschillend") == 0 ||
           strcmp(name, "som") == 0 || strcmp(name, "tekst") == 0 ||
           strcmp(name, "lees") == 0;
}

static int is_builtin_name(const char *name)
{
    return strcmp(name, "aantal") == 0 || strcmp(name, "oplossingen") == 0 ||
           strcmp(name, "nummer") == 0;
}

static int model_find_func(const Model *m, const char *name)
{
    for (int i = 0; i < m->nfuncs; i++)
        if (strcmp(m->funcs[i].name, name) == 0)
            return i;
    return -1;
}

static int model_find_domain(const Model *m, const char *name)
{
    for (int i = 0; i < m->ndomains; i++)
        if (strcmp(m->domains[i].name, name) == 0)
            return i;
    return -1;
}

static int model_find_var(const Model *m, const char *name)
{
    for (int i = 0; i < m->nvars; i++)
        if (strcmp(m->vars[i].name, name) == 0)
            return i;
    return -1;
}

static int longlong_compare(const void *a, const void *b)
{
    long long x = *(const long long *)a;
    long long y = *(const long long *)b;
    return (x > y) - (x < y);
}

typedef enum { TY_INT, TY_BOOL, TY_STR, TY_UNKNOWN, TY_ERROR } Ty;

static const char *ty_name(Ty t)
{
    switch (t) {
    case TY_INT: return "een geheel getal";
    case TY_BOOL: return "een booleaanse waarde";
    case TY_STR: return "een tekenreeks";
    case TY_UNKNOWN: return "een waarde van een gebruikersfunctie";
    default: return "een fout";
    }
}

static const char *bin_symbol(BinOp op)
{
    switch (op) {
    case B_ADD: return "+";
    case B_SUB: return "-";
    case B_MUL: return "*";
    case B_DIV: return "/";
    case B_MOD: return "%";
    case B_EQ: return "==";
    case B_NE: return "!=";
    case B_LT: return "<";
    case B_LE: return "<=";
    case B_GT: return ">";
    case B_GE: return ">=";
    case B_AND: return "en";
    case B_OR: return "of";
    }
    return "?";
}

static int infer_expr(const Model *m, int var_count, const Expr *e,
                      Ty *out, Error *err)
{
    switch (e->kind) {
    case E_INT: *out = TY_INT; return 0;
    case E_STR: *out = TY_STR; return 0;
    case E_BOOL: *out = TY_BOOL; return 0;
    case E_VAR: {
        for (int i = 0; i < var_count; i++) {
            if (strcmp(m->vars[i].name, e->u.name) == 0) {
                *out = TY_INT;
                return 0;
            }
        }
        return error_set(err, e->line, "onbekende variabele '%s'", e->u.name);
    }
    case E_UNARY: {
        Ty t;
        if (infer_expr(m, var_count, e->u.unary.inner, &t, err))
            return -1;
        if (e->u.unary.op == U_NEG) {
            if (t == TY_INT) { *out = TY_INT; return 0; }
            if (t == TY_UNKNOWN) { *out = TY_UNKNOWN; return 0; }
            return error_set(err, e->line,
                             "unaire '-' vereist een geheel getal, maar vond %s",
                             ty_name(t));
        }
        if (t == TY_BOOL) { *out = TY_BOOL; return 0; }
        if (t == TY_UNKNOWN) { *out = TY_BOOL; return 0; }
        return error_set(err, e->line,
                         "'niet' vereist een booleaanse waarde, maar vond %s",
                         ty_name(t));
    }
    case E_BINARY: {
        Ty lt, rt;
        if (infer_expr(m, var_count, e->u.binary.left, &lt, err))
            return -1;
        if (infer_expr(m, var_count, e->u.binary.right, &rt, err))
            return -1;
        BinOp op = e->u.binary.op;
        if (lt == TY_UNKNOWN || rt == TY_UNKNOWN) {
            if (op == B_ADD || op == B_SUB || op == B_MUL || op == B_DIV ||
                op == B_MOD)
                *out = TY_UNKNOWN;
            else
                *out = TY_BOOL;
            return 0;
        }
        if (op == B_ADD) {
            if (lt == TY_STR || rt == TY_STR) {
                if (lt == TY_BOOL || rt == TY_BOOL)
                    return error_set(err, e->line,
                                     "operator '+' kan een booleaanse waarde niet met een tekenreeks combineren");
                *out = TY_STR;
                return 0;
            }
            if (lt == TY_INT && rt == TY_INT) {
                *out = TY_INT;
                return 0;
            }
            return error_set(err, e->line,
                             "operator '+' vereist twee gehele getallen of een tekenreeks");
        }
        if (op == B_SUB || op == B_MUL || op == B_DIV || op == B_MOD) {
            if (lt == TY_INT && rt == TY_INT) {
                *out = TY_INT;
                return 0;
            }
            return error_set(err, e->line,
                             "operator '%s' vereist twee gehele getallen, maar vond %s en %s",
                             bin_symbol(op), ty_name(lt), ty_name(rt));
        }
        if (op == B_EQ || op == B_NE) {
            if (lt == rt) {
                *out = TY_BOOL;
                return 0;
            }
            return error_set(err, e->line, "kan %s niet met %s vergelijken",
                             ty_name(lt), ty_name(rt));
        }
        if (op == B_LT || op == B_LE || op == B_GT || op == B_GE) {
            if (lt == TY_INT && rt == TY_INT) {
                *out = TY_BOOL;
                return 0;
            }
            return error_set(err, e->line,
                             "operator '%s' vereist twee gehele getallen, maar vond %s en %s",
                             bin_symbol(op), ty_name(lt), ty_name(rt));
        }
        if (op == B_AND || op == B_OR) {
            if (lt == TY_BOOL && rt == TY_BOOL) {
                *out = TY_BOOL;
                return 0;
            }
            return error_set(err, e->line,
                             "operator '%s' vereist twee booleaanse waarden, maar vond %s en %s",
                             bin_symbol(op), ty_name(lt), ty_name(rt));
        }
        return error_set(err, e->line, "interne fout bij het afleiden van een type");
    }
    case E_CALL: {
        const char *name = e->u.call.name;
        int argc = e->u.call.nargs;
        if (strcmp(name, "alle_verschillend") == 0) {
            for (int i = 0; i < argc; i++) {
                Ty t;
                if (infer_expr(m, var_count, e->u.call.args[i], &t, err))
                    return -1;
                if (t != TY_INT && t != TY_UNKNOWN)
                    return error_set(err, e->line,
                                     "alle_verschillend verwacht gehele argumenten");
            }
            *out = TY_BOOL;
            return 0;
        }
        if (strcmp(name, "som") == 0) {
            for (int i = 0; i < argc; i++) {
                Ty t;
                if (infer_expr(m, var_count, e->u.call.args[i], &t, err))
                    return -1;
                if (t != TY_INT && t != TY_UNKNOWN)
                    return error_set(err, e->line,
                                     "som verwacht gehele argumenten");
            }
            *out = TY_INT;
            return 0;
        }
        if (strcmp(name, "tekst") == 0) {
            if (argc != 1)
                return error_set(err, e->line,
                                 "tekst verwacht 1 argument, maar vond %d", argc);
            Ty t;
            if (infer_expr(m, var_count, e->u.call.args[0], &t, err))
                return -1;
            *out = TY_STR;
            return 0;
        }
        if (strcmp(name, "lees") == 0) {
            if (argc != 1)
                return error_set(err, e->line,
                                 "lees verwacht 1 argument, maar vond %d", argc);
            Ty t;
            if (infer_expr(m, var_count, e->u.call.args[0], &t, err))
                return -1;
            if (t != TY_STR && t != TY_UNKNOWN)
                return error_set(err, e->line,
                                 "lees verwacht een tekenreeks als bestandspad");
            *out = TY_STR;
            return 0;
        }
        int fi = model_find_func(m, name);
        if (fi >= 0) {
            FuncDef *fd = &m->funcs[fi];
            if (fd->params.n != argc)
                return error_set(err, e->line,
                                 "functie '%s' verwacht %d argumenten, maar kreeg %d",
                                 name, fd->params.n, argc);
            for (int i = 0; i < argc; i++) {
                Ty t;
                if (infer_expr(m, var_count, e->u.call.args[i], &t, err))
                    return -1;
            }
            *out = TY_UNKNOWN;
            return 0;
        }
        return error_set(
            err, e->line,
            "onbekende functie '%s'; beschikbaar zijn alle_verschillend, som, tekst en lees",
            name);
    }
    }
    return error_set(err, e->line, "interne fout bij expressie");
}

typedef struct {
    const char *name;
    int mutable;
} CScopeEntry;

typedef struct {
    CScopeEntry *items;
    int n;
    int cap;
} CScope;

typedef struct {
    Arena *arena;
    const Model *model;
    int var_count;
    CScope *scopes;
    int nscopes;
    int capscopes;
    int in_solve;
    int in_function;
    int block_depth;
    Error *err;
} Checker;

static void checker_push_scope(Checker *c)
{
    if (c->nscopes == c->capscopes) {
        int cap = c->capscopes ? c->capscopes * 2 : 8;
        c->scopes = arena_grow(c->arena, c->scopes,
                               (size_t)c->nscopes * sizeof(CScope),
                               (size_t)cap * sizeof(CScope));
        c->capscopes = cap;
    }
    c->scopes[c->nscopes] = (CScope){0};
    c->nscopes++;
    c->block_depth++;
}

static void checker_pop_scope(Checker *c)
{
    if (c->nscopes > 0)
        c->nscopes--;
    if (c->block_depth > 0)
        c->block_depth--;
}

static void checker_init(Checker *c, Arena *arena, const Model *model,
                         int in_function, Error *err)
{
    memset(c, 0, sizeof(*c));
    c->arena = arena;
    c->model = model;
    c->in_function = in_function;
    c->err = err;
    checker_push_scope(c);
    c->block_depth = 0; /* the global/function scope is not a nested block */
}

static CScopeEntry *scope_find(CScope *s, const char *name)
{
    for (int i = s->n - 1; i >= 0; i--)
        if (strcmp(s->items[i].name, name) == 0)
            return &s->items[i];
    return NULL;
}

static int checker_lookup(Checker *c, const char *name, int *mutable)
{
    for (int i = c->nscopes - 1; i >= 0; i--) {
        CScopeEntry *e = scope_find(&c->scopes[i], name);
        if (e) {
            *mutable = e->mutable;
            return 1;
        }
    }
    return 0;
}

static void scope_add(Checker *c, CScope *s, const char *name, int mutable)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        s->items = arena_grow(c->arena, s->items,
                              (size_t)s->n * sizeof(CScopeEntry),
                              (size_t)cap * sizeof(CScopeEntry));
        s->cap = cap;
    }
    s->items[s->n].name = name;
    s->items[s->n].mutable = mutable;
    s->n++;
}

static void checker_add_bound_param(Checker *c, const char *name)
{
    scope_add(c, &c->scopes[0], name, 0);
}

static int checker_declare(Checker *c, const char *name, int mutable, int line)
{
    for (int i = 0; i < c->var_count; i++)
        if (strcmp(c->model->vars[i].name, name) == 0)
            return error_set(c->err, line, "kan '%s' niet herdefiniëren", name);
    if (is_builtin_name(name) || is_builtin_call(name) ||
        model_find_func(c->model, name) >= 0)
        return error_set(c->err, line, "kan '%s' niet herdefiniëren", name);
    for (int i = 0; i < c->nscopes; i++) {
        if (scope_find(&c->scopes[i], name))
            return error_set(c->err, line, "kan '%s' niet herdefiniëren", name);
    }
    scope_add(c, &c->scopes[c->nscopes - 1], name, mutable);
    return 0;
}

static int checker_check_expr(Checker *c, const Expr *e);
static int checker_check_stmt(Checker *c, const Stmt *s);

static int checker_check_stmt(Checker *c, const Stmt *s)
{
    switch (s->kind) {
    case S_PRINT:
    case S_EXPR:
        return checker_check_expr(c, s->u.expr);
    case S_DECLARE: {
        if (checker_check_expr(c, s->u.declare.expr))
            return -1;
        return checker_declare(c, s->u.declare.name, s->u.declare.mutable,
                               s->line);
    }
    case S_ASSIGN: {
        if (checker_check_expr(c, s->u.assign.expr))
            return -1;
        const char *name = s->u.assign.name;
        for (int i = 0; i < c->var_count; i++) {
            if (strcmp(c->model->vars[i].name, name) == 0)
                return error_set(c->err, s->line,
                                 "kan modelvariabele '%s' niet toewijzen", name);
        }
        int mutable = 0;
        if (!checker_lookup(c, name, &mutable))
            return error_set(
                c->err, s->line,
                "onbekende variabele '%s'; gebruik 'stel %s = ...' om een veranderlijke te declareren",
                name, name);
        if (!mutable)
            return error_set(
                c->err, s->line,
                "kan '%s' niet toewijzen; het is een onveranderlijke binding (gebruik 'stel')",
                name);
        return 0;
    }
    case S_IF: {
        if (checker_check_expr(c, s->u.ifs.cond))
            return -1;
        int failed = 0;
        checker_push_scope(c);
        for (int i = 0; i < s->u.ifs.then_body.n; i++) {
            if (checker_check_stmt(c, s->u.ifs.then_body.items[i])) {
                failed = 1;
                break;
            }
        }
        checker_pop_scope(c);
        if (failed)
            return -1;
        if (s->u.ifs.else_body.n > 0) {
            checker_push_scope(c);
            for (int i = 0; i < s->u.ifs.else_body.n; i++) {
                if (checker_check_stmt(c, s->u.ifs.else_body.items[i])) {
                    failed = 1;
                    break;
                }
            }
            checker_pop_scope(c);
            if (failed)
                return -1;
        }
        return 0;
    }
    case S_WHILE: {
        if (checker_check_expr(c, s->u.whiles.cond))
            return -1;
        int failed = 0;
        checker_push_scope(c);
        for (int i = 0; i < s->u.whiles.body.n; i++) {
            if (checker_check_stmt(c, s->u.whiles.body.items[i])) {
                failed = 1;
                break;
            }
        }
        checker_pop_scope(c);
        return failed ? -1 : 0;
    }
    case S_RETURN:
        if (!c->in_function)
            return error_set(c->err, s->line,
                             "'geef' is alleen toegestaan binnen een functie");
        return checker_check_expr(c, s->u.expr);
    case S_SOLVE: {
        if (c->in_solve)
            return error_set(c->err, s->line,
                             "oplosblokken kunnen niet worden genest");
        if (c->in_function || c->block_depth > 0)
            return error_set(c->err, s->line,
                             "oplossen kan alleen op het hoogste niveau staan");
        c->in_solve = 1;
        checker_push_scope(c);
        int failed = 0;
        for (int i = 0; i < s->u.body.n; i++) {
            if (checker_check_stmt(c, s->u.body.items[i])) {
                failed = 1;
                break;
            }
        }
        c->in_solve = 0;
        checker_pop_scope(c);
        return failed ? -1 : 0;
    }
    }
    return error_set(c->err, s->line, "interne fout bij het controleren van een instructie");
}

static int checker_check_expr(Checker *c, const Expr *e)
{
    switch (e->kind) {
    case E_INT:
    case E_STR:
    case E_BOOL:
        return 0;
    case E_VAR: {
        const char *name = e->u.name;
        int mutable;
        int builtin = strcmp(name, "aantal") == 0 ||
                      strcmp(name, "oplossingen") == 0 ||
                      (c->in_solve && strcmp(name, "nummer") == 0);
        if (builtin || checker_lookup(c, name, &mutable))
            return 0;
        for (int i = 0; i < c->var_count; i++)
            if (strcmp(c->model->vars[i].name, name) == 0)
                return 0;
        return error_set(c->err, e->line, "onbekende variabele '%s'", name);
    }
    case E_UNARY:
        return checker_check_expr(c, e->u.unary.inner);
    case E_BINARY:
        if (checker_check_expr(c, e->u.binary.left))
            return -1;
        return checker_check_expr(c, e->u.binary.right);
    case E_CALL: {
        const char *name = e->u.call.name;
        int argc = e->u.call.nargs;
        if (is_builtin_call(name)) {
            if ((strcmp(name, "tekst") == 0 || strcmp(name, "lees") == 0) &&
                argc != 1)
                return error_set(c->err, e->line,
                                 "%s verwacht 1 argument, maar vond %d",
                                 name, argc);
        } else {
            int fi = model_find_func(c->model, name);
            if (fi < 0)
                return error_set(
                    c->err, e->line,
                    "onbekende functie '%s'; beschikbaar zijn alle_verschillend, som, tekst en lees",
                    name);
            int want = c->model->funcs[fi].params.n;
            if (want != argc)
                return error_set(c->err, e->line,
                                 "functie '%s' verwacht %d argumenten, maar kreeg %d",
                                 name, want, argc);
        }
        for (int i = 0; i < argc; i++)
            if (checker_check_expr(c, e->u.call.args[i]))
                return -1;
        return 0;
    }
    }
    return error_set(c->err, e->line, "interne fout bij het controleren van een expressie");
}

static int check_function(const Model *m, const FuncDef *fd, Arena *arena,
                          Error *err)
{
    Checker c;
    checker_init(&c, arena, m, 1, err);
    for (int i = 0; i < fd->params.n; i++)
        checker_add_bound_param(&c, fd->params.items[i]);
    for (int i = 0; i < fd->body.n; i++)
        if (checker_check_stmt(&c, fd->body.items[i]))
            return -1;
    return 0;
}

static int validate_program(Arena *arena, const Program *program, Model *m,
                            Error *err)
{
    memset(m, 0, sizeof(*m));
    /* All user functions are visible everywhere, including before their
       textual definition.  Check names and parameter lists in a first pass. */
    for (int ii = 0; ii < program->n; ii++) {
        const Item *it = program->items[ii];
        if (it->kind != I_FUNCTION)
            continue;
        const char *name = it->u.func.name;
        if (is_builtin_call(name))
            return error_set(err, it->line,
                             "kan '%s' niet herdefiniëren; het is een ingebouwde functie",
                             name);
        if (model_find_func(m, name) >= 0)
            return error_set(err, it->line,
                             "functie '%s' is al gedeclareerd", name);
        for (int i = 0; i < it->u.func.params.n; i++) {
            const char *param = it->u.func.params.items[i];
            if (is_builtin_name(param) || is_builtin_call(param))
                return error_set(err, it->line,
                                 "kan '%s' niet als parameter gebruiken; het is een ingebouwde naam",
                                 param);
            for (int j = 0; j < i; j++)
                if (strcmp(it->u.func.params.items[j], param) == 0)
                    return error_set(err, it->line,
                                     "parameter '%s' komt dubbel voor in functie '%s'",
                                     param, name);
        }
        if (m->nfuncs == m->capfuncs) {
            int cap = m->capfuncs ? m->capfuncs * 2 : 8;
            m->funcs = arena_grow(arena, m->funcs,
                                  (size_t)m->nfuncs * sizeof(FuncDef),
                                  (size_t)cap * sizeof(FuncDef));
            m->capfuncs = cap;
        }
        m->funcs[m->nfuncs].name = name;
        m->funcs[m->nfuncs].params = it->u.func.params;
        m->funcs[m->nfuncs].body = it->u.func.body;
        m->nfuncs++;
    }

    Checker top;
    checker_init(&top, arena, m, 0, err);
    unsigned long long total_values = 0;
    for (int ii = 0; ii < program->n; ii++) {
        const Item *it = program->items[ii];
        switch (it->kind) {
        case I_DOMAIN: {
            if (model_find_domain(m, it->u.domain.name) >= 0)
                return error_set(err, it->line,
                                 "domein '%s' is al gedeclareerd",
                                 it->u.domain.name);
            if (it->u.domain.values.n == 0)
                return error_set(err, it->line, "domein '%s' is leeg",
                                 it->u.domain.name);
            long long *vs = it->u.domain.values.items;
            int n = it->u.domain.values.n;
            qsort(vs, (size_t)n, sizeof(long long), longlong_compare);
            int w = 0;
            for (int i = 0; i < n; i++)
                if (w == 0 || vs[i] != vs[w - 1])
                    vs[w++] = vs[i];
            if (m->ndomains == m->capdomains) {
                int cap = m->capdomains ? m->capdomains * 2 : 8;
                m->domains = arena_grow(arena, m->domains,
                                        (size_t)m->ndomains * sizeof(DomainEntry),
                                        (size_t)cap * sizeof(DomainEntry));
                m->capdomains = cap;
            }
            m->domains[m->ndomains++] =
                (DomainEntry){it->u.domain.name, vs, w};
            break;
        }
        case I_VAR: {
            const char *name = it->u.var.name;
            if (model_find_var(m, name) >= 0)
                return error_set(err, it->line,
                                 "variabele '%s' is al gedeclareerd", name);
            if (model_find_func(m, name) >= 0)
                return error_set(err, it->line,
                                 "variabele '%s' botst met een functienaam", name);
            int di = model_find_domain(m, it->u.var.domain);
            if (di < 0)
                return error_set(err, it->line, "onbekend domein '%s'",
                                 it->u.var.domain);
            if (m->nvars >= LATTICE_MAX_VARS)
                return error_set(err, it->line,
                                 "te veel variabelen (limiet is %d)",
                                 LATTICE_MAX_VARS);
            total_values += (unsigned long long)m->domains[di].nvalues;
            if (total_values > LATTICE_MAX_TOTAL_VALUES)
                return error_set(
                    err, it->line,
                    "totale domeingrootte overschrijdt de limiet van %llu waarden",
                    (unsigned long long)LATTICE_MAX_TOTAL_VALUES);
            if (m->nvars == m->capvars) {
                int cap = m->capvars ? m->capvars * 2 : 16;
                m->vars = arena_grow(arena, m->vars,
                                     (size_t)m->nvars * sizeof(VarInfo),
                                     (size_t)cap * sizeof(VarInfo));
                m->capvars = cap;
            }
            m->vars[m->nvars].name = name;
            m->vars[m->nvars].values = m->domains[di].values;
            m->vars[m->nvars].nvalues = m->domains[di].nvalues;
            m->vars[m->nvars].order = ii;
            m->nvars++;
            top.var_count = m->nvars;
            break;
        }
        case I_CONSTRAINT: {
            Ty ty;
            if (infer_expr(m, m->nvars, it->u.expr, &ty, err))
                return -1;
            if (ty != TY_BOOL && ty != TY_UNKNOWN)
                return error_set(err, it->line,
                                 "beperking moet booleaans zijn, maar deze expressie is %s",
                                 ty_name(ty));
            if (m->nconstraints == m->capconstraints) {
                int cap = m->capconstraints ? m->capconstraints * 2 : 16;
                m->constraints = arena_grow(
                    arena, m->constraints,
                    (size_t)m->nconstraints * sizeof(ConstraintInfo),
                    (size_t)cap * sizeof(ConstraintInfo));
                m->capconstraints = cap;
            }
            m->constraints[m->nconstraints].expr = it->u.expr;
            m->constraints[m->nconstraints].line = it->line;
            m->constraints[m->nconstraints].order = ii;
            m->nconstraints++;
            break;
        }
        case I_FUNCTION: {
            int fi = model_find_func(m, it->u.func.name);
            if (fi >= 0 && check_function(m, &m->funcs[fi], arena, err))
                return -1;
            break;
        }
        case I_STMT: {
            if (checker_check_stmt(&top, it->u.stmt))
                return -1;
            if (m->nstmts == m->capstmts) {
                int cap = m->capstmts ? m->capstmts * 2 : 16;
                m->stmts = arena_grow(arena, m->stmts,
                                      (size_t)m->nstmts * sizeof(TopStmt),
                                      (size_t)cap * sizeof(TopStmt));
                m->capstmts = cap;
            }
            m->stmts[m->nstmts].order = ii;
            m->stmts[m->nstmts].stmt = it->u.stmt;
            m->nstmts++;
            break;
        }
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Runtime values and environments                                           */
/* ------------------------------------------------------------------------- */

typedef enum { V_INT, V_BOOL, V_STR, V_UNKNOWN } ValueKind;

typedef struct {
    int refs;
    size_t len;
    char data[];
} StrObj;

typedef struct {
    ValueKind kind;
    long long i;
    StrObj *s;
} Value;

static Value val_int(long long i)
{
    Value v = {V_INT, i, NULL};
    return v;
}

static Value val_bool(int b)
{
    Value v = {V_BOOL, b ? 1 : 0, NULL};
    return v;
}

static Value val_unknown(void)
{
    Value v = {V_UNKNOWN, 0, NULL};
    return v;
}

static StrObj *str_new(const char *data, size_t len)
{
    StrObj *s = xmalloc(sizeof(*s) + len + 1);
    s->refs = 1;
    s->len = len;
    if (len)
        memcpy(s->data, data, len);
    s->data[len] = '\0';
    return s;
}

static Value val_str_take(StrObj *s)
{
    Value v = {V_STR, 0, s};
    return v;
}

static Value val_str_copy(const char *data, size_t len)
{
    return val_str_take(str_new(data, len));
}

static Value val_retain(Value v)
{
    if (v.kind == V_STR)
        v.s->refs++;
    return v;
}

static void val_release(Value v)
{
    if (v.kind == V_STR && v.s) {
        v.s->refs--;
        if (v.s->refs == 0)
            free(v.s);
    }
}

typedef struct {
    const char *name;
    Value value;
    int mutable;
} Binding;

typedef struct {
    Binding *items;
    int n;
    int cap;
} Scope;

typedef struct {
    int *is_set;
    long long *values;
    int len;
} Partial;

typedef struct {
    Scope *scopes;
    int nscopes;
    int capscopes;
    const Partial *partial;
    int has_index;
    long long index;
    int capture;
    int in_function;
    int depth;
} Env;

static void env_grow_scopes(Env *e, int newcap)
{
    Scope *old = e->scopes;
    e->scopes = xrealloc(e->scopes, (size_t)newcap * sizeof(Scope));
    if (newcap > e->capscopes)
        memset(e->scopes + e->capscopes, 0,
               (size_t)(newcap - e->capscopes) * sizeof(Scope));
    (void)old;
    e->capscopes = newcap;
}

static void env_push_scope(Env *e)
{
    if (e->nscopes == e->capscopes)
        env_grow_scopes(e, e->capscopes ? e->capscopes * 2 : 4);
    Scope *s = &e->scopes[e->nscopes++];
    s->n = 0; /* keep the allocated Binding capacity for loop reuse */
}

static void scope_clear(Scope *s)
{
    for (int i = 0; i < s->n; i++)
        val_release(s->items[i].value);
    s->n = 0;
}

static void env_pop_scope(Env *e)
{
    if (e->nscopes > 0) {
        e->nscopes--;
        scope_clear(&e->scopes[e->nscopes]);
    }
}

static void env_init(Env *e)
{
    memset(e, 0, sizeof(*e));
    env_push_scope(e);
}

static void env_free(Env *e)
{
    for (int i = 0; i < e->nscopes; i++)
        scope_clear(&e->scopes[i]);
    for (int i = 0; i < e->capscopes; i++)
        free(e->scopes[i].items);
    free(e->scopes);
    memset(e, 0, sizeof(*e));
}

static int env_lookup(Env *e, const char *name, Value *out)
{
    for (int i = e->nscopes - 1; i >= 0; i--) {
        Scope *s = &e->scopes[i];
        for (int k = s->n - 1; k >= 0; k--) {
            if (strcmp(s->items[k].name, name) == 0) {
                *out = val_retain(s->items[k].value);
                return 1;
            }
        }
    }
    return 0;
}

static int env_find_scope(Env *e, const char *name)
{
    for (int i = e->nscopes - 1; i >= 0; i--) {
        Scope *s = &e->scopes[i];
        for (int k = s->n - 1; k >= 0; k--)
            if (strcmp(s->items[k].name, name) == 0)
                return i;
    }
    return -1;
}

static int env_name_exists(Env *e, const char *name)
{
    return env_find_scope(e, name) >= 0;
}

/* Takes ownership of the value.  Names are stable AST strings. */
static void scope_bind(Scope *s, const char *name, Value v, int mutable)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 4;
        s->items = xrealloc(s->items, (size_t)cap * sizeof(Binding));
        s->cap = cap;
    }
    s->items[s->n].name = name;
    s->items[s->n].value = v;
    s->items[s->n].mutable = mutable;
    s->n++;
}

static void scope_set(Scope *s, int idx, Value v)
{
    val_release(s->items[idx].value);
    s->items[idx].value = v;
}

static int value_append_text(const Value *v, ByteBuf *b)
{
    char tmp[32];
    switch (v->kind) {
    case V_INT: {
        int n = snprintf(tmp, sizeof(tmp), "%lld", v->i);
        bb_put(b, tmp, (size_t)n);
        return 0;
    }
    case V_BOOL:
        bb_put(b, v->i ? "waar" : "onwaar", v->i ? 4 : 6);
        return 0;
    case V_STR:
        bb_put(b, v->s->data, v->s->len);
        return 0;
    case V_UNKNOWN:
        return -1;
    }
    return -1;
}

static StrObj *value_to_strobj(const Value *v)
{
    if (v->kind == V_STR)
        return str_new(v->s->data, v->s->len);
    if (v->kind == V_UNKNOWN)
        return NULL;
    ByteBuf b;
    bb_init(&b);
    if (value_append_text(v, &b)) {
        bb_free(&b);
        return NULL;
    }
    StrObj *s = str_new(b.data ? b.data : "", b.len);
    bb_free(&b);
    return s;
}

static int value_equal(const Value *a, const Value *b)
{
    if (a->kind != b->kind)
        return 0;
    switch (a->kind) {
    case V_INT:
    case V_BOOL:
        return a->i == b->i;
    case V_STR:
        return a->s->len == b->s->len &&
               memcmp(a->s->data, b->s->data, a->s->len) == 0;
    case V_UNKNOWN:
        return 0;
    }
    return 0;
}

typedef struct {
    const Model *model;
    ByteBuf out;
    long long last_count;
    unsigned long long assignments;
    char **lines;
    size_t line_count;
    size_t line_cap;
    int lines_truncated;
    Error *err;
} Machine;

static int machine_error(Machine *m, int line, const char *fmt, ...)
{
    va_list ap;
    m->err->line = line;
    va_start(ap, fmt);
    vsnprintf(m->err->msg, sizeof(m->err->msg), fmt, ap);
    va_end(ap);
    return -1;
}

static int machine_emit(Machine *m, const char *s, size_t n, int line)
{
    bb_put(&m->out, s, n);
    bb_putc(&m->out, '\n');
    if (m->out.len > LATTICE_OUTPUT_LIMIT)
        return machine_error(m, line, "uitvoerlimiet overschreden (%u bytes)",
                             LATTICE_OUTPUT_LIMIT);
    return 0;
}

static void machine_capture_line(Machine *m, const char *s, size_t n)
{
    if (m->line_count >= LATTICE_LINE_CAPTURE) {
        m->lines_truncated = 1;
        return;
    }
    if (m->line_count == m->line_cap) {
        size_t cap = m->line_cap ? m->line_cap * 2 : 32;
        m->lines = xrealloc(m->lines, cap * sizeof(char *));
        m->line_cap = cap;
    }
    char *copy = xmalloc(n + 1);
    if (n)
        memcpy(copy, s, n);
    copy[n] = '\0';
    m->lines[m->line_count++] = copy;
}

/* ------------------------------------------------------------------------- */
/* Runtime evaluator                                                         */
/* ------------------------------------------------------------------------- */

typedef enum { FLOW_NORMAL, FLOW_RETURN } FlowKind;
typedef struct {
    FlowKind kind;
    Value value;
} Flow;

static int rt_eval(Machine *m, const Expr *e, Env *env, Value *out);
static int rt_exec_block(Machine *m, const StmtList *body, Env *env, Flow *flow);

static int rt_eval_binary(Machine *m, BinOp op, Value l, Value r, int line,
                          Value *out)
{
    if (op == B_EQ || op == B_NE) {
        if (l.kind == V_UNKNOWN || r.kind == V_UNKNOWN) {
            val_release(l);
            val_release(r);
            *out = val_unknown();
            return 0;
        }
        if (l.kind != r.kind) {
            val_release(l);
            val_release(r);
            return machine_error(m, line,
                                 "kan waarden van verschillende typen niet vergelijken");
        }
        int eq = value_equal(&l, &r);
        val_release(l);
        val_release(r);
        *out = val_bool(op == B_EQ ? eq : !eq);
        return 0;
    }
    if (l.kind == V_UNKNOWN || r.kind == V_UNKNOWN) {
        val_release(l);
        val_release(r);
        *out = val_unknown();
        return 0;
    }
    if (op == B_ADD && (l.kind == V_STR || r.kind == V_STR)) {
        ByteBuf b;
        bb_init(&b);
        if (value_append_text(&l, &b) || value_append_text(&r, &b)) {
            bb_free(&b);
            val_release(l);
            val_release(r);
            return machine_error(m, line,
                                 "operator '+' vereist twee gehele getallen");
        }
        StrObj *s = str_new(b.data ? b.data : "", b.len);
        bb_free(&b);
        val_release(l);
        val_release(r);
        *out = val_str_take(s);
        return 0;
    }
    if (l.kind != V_INT || r.kind != V_INT) {
        val_release(l);
        val_release(r);
        if (op == B_ADD)
            return machine_error(m, line,
                                 "operator '+' vereist twee gehele getallen");
        if (op == B_LT || op == B_LE || op == B_GT || op == B_GE)
            return machine_error(m, line,
                                 "operator '%s' vereist twee gehele getallen",
                                 bin_symbol(op));
        return machine_error(m, line,
                             "operator '%s' vereist twee gehele getallen",
                             bin_symbol(op));
    }
    long long a = l.i, b = r.i, res = 0;
    val_release(l);
    val_release(r);
    switch (op) {
    case B_ADD:
        if (__builtin_add_overflow(a, b, &res))
            return machine_error(m, line, "geheel getal overloop in '+'");
        break;
    case B_SUB:
        if (__builtin_sub_overflow(a, b, &res))
            return machine_error(m, line, "geheel getal overloop in '-'");
        break;
    case B_MUL:
        if (__builtin_mul_overflow(a, b, &res))
            return machine_error(m, line, "geheel getal overloop in '*'");
        break;
    case B_DIV:
        if (b == 0)
            return machine_error(m, line, "deling door nul");
        if (a == LLONG_MIN && b == -1)
            return machine_error(m, line, "geheel getal overloop in '/'");
        res = a / b;
        break;
    case B_MOD:
        if (b == 0)
            return machine_error(m, line, "deling door nul in '%%'");
        if (a == LLONG_MIN && b == -1)
            return machine_error(m, line, "geheel getal overloop in '%%'");
        res = a % b;
        break;
    case B_LT: *out = val_bool(a < b); return 0;
    case B_LE: *out = val_bool(a <= b); return 0;
    case B_GT: *out = val_bool(a > b); return 0;
    case B_GE: *out = val_bool(a >= b); return 0;
    default:
        return machine_error(m, line,
                             "interne fout bij booleaanse evaluatie");
    }
    *out = val_int(res);
    return 0;
}

static int rt_eval_call(Machine *m, const char *name, const Expr *const *args,
                        int nargs, int line, Env *env, Value *out)
{
    if (strcmp(name, "alle_verschillend") == 0) {
        long long *known = xmalloc((size_t)(nargs ? nargs : 1) * sizeof(long long));
        int nknown = 0;
        int has_unknown = 0;
        for (int i = 0; i < nargs; i++) {
            Value v;
            if (rt_eval(m, args[i], env, &v)) {
                free(known);
                return -1;
            }
            if (v.kind == V_INT) {
                int dup = 0;
                for (int k = 0; k < nknown; k++)
                    if (known[k] == v.i)
                        dup = 1;
                if (dup) {
                    val_release(v);
                    free(known);
                    *out = val_bool(0);
                    return 0;
                }
                known[nknown++] = v.i;
                val_release(v);
            } else if (v.kind == V_UNKNOWN) {
                has_unknown = 1;
                val_release(v);
            } else {
                val_release(v);
                free(known);
                return machine_error(m, line,
                                     "alle_verschillend verwacht gehele argumenten");
            }
        }
        free(known);
        *out = has_unknown ? val_unknown() : val_bool(1);
        return 0;
    }
    if (strcmp(name, "som") == 0) {
        long long total = 0;
        int has_unknown = 0;
        for (int i = 0; i < nargs; i++) {
            Value v;
            if (rt_eval(m, args[i], env, &v))
                return -1;
            if (v.kind == V_INT) {
                long long next;
                if (__builtin_add_overflow(total, v.i, &next)) {
                    val_release(v);
                    return machine_error(m, line,
                                         "geheel getal overloop in som");
                }
                total = next;
                val_release(v);
            } else if (v.kind == V_UNKNOWN) {
                has_unknown = 1;
                val_release(v);
            } else {
                val_release(v);
                return machine_error(m, line,
                                     "som verwacht gehele argumenten");
            }
        }
        *out = has_unknown ? val_unknown() : val_int(total);
        return 0;
    }
    if (strcmp(name, "tekst") == 0) {
        if (nargs != 1)
            return machine_error(m, line,
                                 "tekst verwacht 1 argument, maar vond %d",
                                 nargs);
        Value v;
        if (rt_eval(m, args[0], env, &v))
            return -1;
        if (v.kind == V_UNKNOWN) {
            val_release(v);
            *out = val_unknown();
            return 0;
        }
        StrObj *s = value_to_strobj(&v);
        val_release(v);
        *out = val_str_take(s);
        return 0;
    }
    if (strcmp(name, "lees") == 0) {
        if (nargs != 1)
            return machine_error(m, line,
                                 "lees verwacht 1 argument, maar vond %d",
                                 nargs);
        Value v;
        if (rt_eval(m, args[0], env, &v))
            return -1;
        if (v.kind == V_UNKNOWN) {
            val_release(v);
            *out = val_unknown();
            return 0;
        }
        if (v.kind != V_STR) {
            val_release(v);
            return machine_error(m, line,
                                 "lees verwacht een tekenreeks als bestandspad");
        }
        if (memchr(v.s->data, '\0', v.s->len)) {
            /* C paths cannot contain NUL; report the same class of error. */
            val_release(v);
            return machine_error(m, line, "kan bestand niet lezen: ongeldig pad");
        }
        FILE *f = fopen(v.s->data, "rb");
        if (!f) {
            int saved = errno;
            char *path = xmalloc(v.s->len + 1);
            memcpy(path, v.s->data, v.s->len + 1);
            val_release(v);
            int rc = machine_error(m, line,
                                   "kan bestand '%s' niet lezen: %s",
                                   path, strerror(saved));
            free(path);
            return rc;
        }
        ByteBuf b;
        bb_init(&b);
        char chunk[8192];
        int read_error = 0;
        int saved = 0;
        for (;;) {
            size_t got = fread(chunk, 1, sizeof(chunk), f);
            if (got)
                bb_put(&b, chunk, got);
            if (got < sizeof(chunk)) {
                if (ferror(f)) {
                    read_error = 1;
                    saved = errno;
                }
                break;
            }
        }
        fclose(f);
        if (read_error) {
            bb_free(&b);
            char *path = xmalloc(v.s->len + 1);
            memcpy(path, v.s->data, v.s->len + 1);
            val_release(v);
            int rc = machine_error(m, line,
                                   "kan bestand '%s' niet lezen: %s",
                                   path, strerror(saved));
            free(path);
            return rc;
        }
        if (!utf8_valid_with_nul(b.data ? b.data : "", b.len, 1)) {
            bb_free(&b);
            char *path = xmalloc(v.s->len + 1);
            memcpy(path, v.s->data, v.s->len + 1);
            val_release(v);
            int rc = machine_error(m, line,
                                   "kan bestand '%s' niet lezen: inhoud is geen geldige UTF-8",
                                   path);
            free(path);
            return rc;
        }
        StrObj *s = str_new(b.data ? b.data : "", b.len);
        bb_free(&b);
        val_release(v);
        *out = val_str_take(s);
        return 0;
    }
    int fi = model_find_func(m->model, name);
    if (fi < 0)
        return machine_error(
            m, line,
            "onbekende functie '%s'; beschikbaar zijn alle_verschillend, som, tekst en lees",
            name);
    const FuncDef *fd = &m->model->funcs[fi];
    if (fd->params.n != nargs)
        return machine_error(m, line,
                             "functie '%s' verwacht %d argumenten, maar kreeg %d",
                             name, fd->params.n, nargs);
    Value *values = xmalloc((size_t)(nargs ? nargs : 1) * sizeof(Value));
    int have = 0;
    int any_unknown = 0;
    for (int i = 0; i < nargs; i++) {
        if (rt_eval(m, args[i], env, &values[have]))
            goto call_fail;
        if (values[have].kind == V_UNKNOWN)
            any_unknown = 1;
        have++;
    }
    if (any_unknown) {
        for (int i = 0; i < have; i++)
            val_release(values[i]);
        free(values);
        *out = val_unknown();
        return 0;
    }
    if (env->depth >= LATTICE_RECURSION_LIMIT) {
        for (int i = 0; i < have; i++)
            val_release(values[i]);
        free(values);
        return machine_error(m, line,
                             "recursielimiet overschreden (%d aanroepen)",
                             LATTICE_RECURSION_LIMIT);
    }
    Env call_env;
    env_init(&call_env);
    call_env.partial = NULL;
    call_env.has_index = env->has_index;
    call_env.index = env->index;
    call_env.capture = env->capture;
    call_env.in_function = 1;
    call_env.depth = env->depth + 1;
    for (int i = 0; i < nargs; i++) {
        scope_bind(&call_env.scopes[0], fd->params.items[i], values[i], 0);
        values[i] = val_unknown(); /* ownership moved into the call scope */
    }
    free(values);
    Flow flow;
    if (rt_exec_block(m, &fd->body, &call_env, &flow)) {
        env_free(&call_env);
        return -1;
    }
    if (flow.kind == FLOW_NORMAL) {
        env_free(&call_env);
        return machine_error(m, line,
                             "functie '%s' eindigde zonder 'geef'", name);
    }
    *out = flow.value;
    env_free(&call_env);
    return 0;

call_fail:
    for (int i = 0; i < have; i++)
        val_release(values[i]);
    free(values);
    return -1;
}

static int rt_eval(Machine *m, const Expr *e, Env *env, Value *out)
{
    switch (e->kind) {
    case E_INT:
        *out = val_int(e->u.i);
        return 0;
    case E_BOOL:
        *out = val_bool(e->u.b);
        return 0;
    case E_STR:
        *out = val_str_copy(e->u.str.data, e->u.str.len);
        return 0;
    case E_VAR: {
        const char *name = e->u.name;
        Value local;
        if (env_lookup(env, name, &local)) {
            *out = local;
            return 0;
        }
        int vi = model_find_var(m->model, name);
        if (vi >= 0) {
            if (!env->partial)
                return machine_error(m, e->line,
                                     "variabele '%s' heeft geen waarde buiten een oplosblok",
                                     name);
            if (vi >= env->partial->len)
                return machine_error(m, e->line,
                                     "variabele '%s' hoort niet bij dit oplosblok",
                                     name);
            if (!env->partial->is_set[vi]) {
                *out = val_unknown();
            } else {
                *out = val_int(env->partial->values[vi]);
            }
            return 0;
        }
        if (strcmp(name, "nummer") == 0) {
            if (env->has_index) {
                *out = val_int(env->index);
                return 0;
            }
            return machine_error(m, e->line,
                                 "'nummer' is alleen beschikbaar binnen een oplosblok");
        }
        if (strcmp(name, "aantal") == 0 || strcmp(name, "oplossingen") == 0) {
            *out = val_int(env->has_index ? env->index : m->last_count);
            return 0;
        }
        return machine_error(m, e->line, "onbekende variabele '%s'", name);
    }
    case E_UNARY: {
        Value v;
        if (rt_eval(m, e->u.unary.inner, env, &v))
            return -1;
        if (v.kind == V_UNKNOWN) {
            *out = val_unknown();
            return 0;
        }
        if (e->u.unary.op == U_NEG) {
            if (v.kind != V_INT) {
                val_release(v);
                return machine_error(m, e->line,
                                     "unaire '-' vereist een geheel getal");
            }
            if (v.i == LLONG_MIN) {
                val_release(v);
                return machine_error(m, e->line,
                                     "geheel getal overloop in unaire '-'");
            }
            *out = val_int(-v.i);
            return 0;
        }
        if (v.kind != V_BOOL) {
            val_release(v);
            return machine_error(m, e->line,
                                 "'niet' vereist een booleaanse waarde");
        }
        *out = val_bool(!v.i);
        return 0;
    }
    case E_BINARY: {
        BinOp op = e->u.binary.op;
        if (op == B_AND) {
            Value l;
            if (rt_eval(m, e->u.binary.left, env, &l))
                return -1;
            if (l.kind == V_BOOL && !l.i) {
                *out = val_bool(0);
                return 0;
            }
            if (l.kind == V_UNKNOWN) {
                Value r;
                if (rt_eval(m, e->u.binary.right, env, &r)) {
                    val_release(l);
                    return -1;
                }
                val_release(l);
                if (r.kind == V_BOOL && !r.i) {
                    *out = val_bool(0);
                    return 0;
                }
                if (r.kind == V_BOOL || r.kind == V_UNKNOWN) {
                    val_release(r);
                    *out = val_unknown();
                    return 0;
                }
                val_release(r);
                return machine_error(m, e->line,
                                     "'en' vereist booleaanse waarden");
            }
            if (l.kind != V_BOOL) {
                val_release(l);
                return machine_error(m, e->line,
                                     "'en' vereist booleaanse waarden");
            }
            Value r;
            if (rt_eval(m, e->u.binary.right, env, &r)) {
                val_release(l);
                return -1;
            }
            val_release(l);
            if (r.kind == V_BOOL) {
                *out = val_bool(r.i);
                return 0;
            }
            if (r.kind == V_UNKNOWN) {
                *out = val_unknown();
                return 0;
            }
            val_release(r);
            return machine_error(m, e->line, "'en' vereist booleaanse waarden");
        }
        if (op == B_OR) {
            Value l;
            if (rt_eval(m, e->u.binary.left, env, &l))
                return -1;
            if (l.kind == V_BOOL && l.i) {
                *out = val_bool(1);
                return 0;
            }
            if (l.kind == V_UNKNOWN) {
                Value r;
                if (rt_eval(m, e->u.binary.right, env, &r)) {
                    val_release(l);
                    return -1;
                }
                val_release(l);
                if (r.kind == V_BOOL && r.i) {
                    *out = val_bool(1);
                    return 0;
                }
                if (r.kind == V_BOOL || r.kind == V_UNKNOWN) {
                    val_release(r);
                    *out = val_unknown();
                    return 0;
                }
                val_release(r);
                return machine_error(m, e->line,
                                     "'of' vereist booleaanse waarden");
            }
            if (l.kind != V_BOOL) {
                val_release(l);
                return machine_error(m, e->line,
                                     "'of' vereist booleaanse waarden");
            }
            Value r;
            if (rt_eval(m, e->u.binary.right, env, &r)) {
                val_release(l);
                return -1;
            }
            val_release(l);
            if (r.kind == V_BOOL) {
                *out = val_bool(r.i);
                return 0;
            }
            if (r.kind == V_UNKNOWN) {
                *out = val_unknown();
                return 0;
            }
            val_release(r);
            return machine_error(m, e->line, "'of' vereist booleaanse waarden");
        }
        Value l, r;
        if (rt_eval(m, e->u.binary.left, env, &l))
            return -1;
        if (rt_eval(m, e->u.binary.right, env, &r)) {
            val_release(l);
            return -1;
        }
        return rt_eval_binary(m, op, l, r, e->line, out);
    }
    case E_CALL:
        return rt_eval_call(m, e->u.call.name, (const Expr *const *)e->u.call.args,
                            e->u.call.nargs, e->line, env, out);
    }
    return machine_error(m, e->line, "interne fout bij het evalueren van een expressie");
}

static int rt_declare_local(Machine *m, Env *env, const char *name, int line)
{
    if (model_find_var(m->model, name) >= 0)
        return machine_error(m, line, "kan '%s' niet herdefiniëren", name);
    if (is_builtin_name(name) || is_builtin_call(name) ||
        model_find_func(m->model, name) >= 0 || env_name_exists(env, name))
        return machine_error(m, line, "kan '%s' niet herdefiniëren", name);
    return 0;
}

static int rt_assign_var(Machine *m, Env *env, const char *name, Value v,
                         int line)
{
    for (int i = env->nscopes - 1; i >= 0; i--) {
        Scope *s = &env->scopes[i];
        for (int k = s->n - 1; k >= 0; k--) {
            if (strcmp(s->items[k].name, name) != 0)
                continue;
            if (!s->items[k].mutable) {
                val_release(v);
                return machine_error(
                    m, line,
                    "kan '%s' niet toewijzen; het is een onveranderlijke binding (gebruik 'stel')",
                    name);
            }
            scope_set(s, k, v);
            return 0;
        }
    }
    if (model_find_var(m->model, name) >= 0) {
        val_release(v);
        return machine_error(m, line,
                             "kan modelvariabele '%s' niet toewijzen", name);
    }
    val_release(v);
    return machine_error(
        m, line,
        "onbekende variabele '%s'; gebruik 'stel %s = ...' om een veranderlijke te declareren",
        name, name);
}

static int rt_exec_stmt(Machine *m, const Stmt *s, Env *env, Flow *flow)
{
    flow->kind = FLOW_NORMAL;
    flow->value = val_unknown();
    switch (s->kind) {
    case S_PRINT: {
        Value v;
        if (rt_eval(m, s->u.expr, env, &v))
            return -1;
        ByteBuf b;
        bb_init(&b);
        if (value_append_text(&v, &b)) {
            val_release(v);
            bb_free(&b);
            return machine_error(m, s->u.expr->line,
                                 "expressie heeft geen waarde buiten een opgeloste toewijzing");
        }
        val_release(v);
        int rc = machine_emit(m, b.data ? b.data : "", b.len, s->line);
        if (rc == 0 && env->capture)
            machine_capture_line(m, b.data ? b.data : "", b.len);
        bb_free(&b);
        return rc;
    }
    case S_DECLARE: {
        Value v;
        if (rt_eval(m, s->u.declare.expr, env, &v))
            return -1;
        if (rt_declare_local(m, env, s->u.declare.name, s->line)) {
            val_release(v);
            return -1;
        }
        scope_bind(&env->scopes[env->nscopes - 1], s->u.declare.name, v,
                   s->u.declare.mutable);
        return 0;
    }
    case S_ASSIGN: {
        Value v;
        if (rt_eval(m, s->u.assign.expr, env, &v))
            return -1;
        return rt_assign_var(m, env, s->u.assign.name, v, s->line);
    }
    case S_EXPR: {
        Value v;
        if (rt_eval(m, s->u.expr, env, &v))
            return -1;
        val_release(v);
        return 0;
    }
    case S_IF: {
        Value cond;
        if (rt_eval(m, s->u.ifs.cond, env, &cond))
            return -1;
        if (cond.kind == V_UNKNOWN) {
            val_release(cond);
            return machine_error(m, s->u.ifs.cond->line,
                                 "voorwaarde van 'als' heeft geen waarde buiten een oplossing");
        }
        if (cond.kind != V_BOOL) {
            val_release(cond);
            return machine_error(m, s->u.ifs.cond->line,
                                 "'als' vereist een booleaanse voorwaarde");
        }
        int take = cond.i;
        val_release(cond);
        if (take)
            return rt_exec_block(m, &s->u.ifs.then_body, env, flow);
        if (s->u.ifs.else_body.n)
            return rt_exec_block(m, &s->u.ifs.else_body, env, flow);
        return 0;
    }
    case S_WHILE: {
        long long iterations = 0;
        for (;;) {
            Value cond;
            if (rt_eval(m, s->u.whiles.cond, env, &cond))
                return -1;
            if (cond.kind == V_UNKNOWN) {
                val_release(cond);
                return machine_error(m, s->u.whiles.cond->line,
                                     "voorwaarde van 'zolang' heeft geen waarde buiten een oplossing");
            }
            if (cond.kind != V_BOOL) {
                val_release(cond);
                return machine_error(m, s->u.whiles.cond->line,
                                     "'zolang' vereist een booleaanse voorwaarde");
            }
            int more = cond.i;
            val_release(cond);
            if (!more)
                return 0;
            iterations++;
            if (iterations > LATTICE_LOOP_LIMIT)
                return machine_error(m, s->line,
                                     "luslimiet overschreden (%lld herhalingen)",
                                     LATTICE_LOOP_LIMIT);
            Flow body_flow;
            if (rt_exec_block(m, &s->u.whiles.body, env, &body_flow))
                return -1;
            if (body_flow.kind == FLOW_RETURN) {
                *flow = body_flow;
                return 0;
            }
        }
    }
    case S_RETURN: {
        if (!env->in_function)
            return machine_error(m, s->line,
                                 "'geef' is alleen toegestaan binnen een functie");
        Value v;
        if (rt_eval(m, s->u.expr, env, &v))
            return -1;
        flow->kind = FLOW_RETURN;
        flow->value = v;
        return 0;
    }
    case S_SOLVE:
        return machine_error(m, s->line,
                             "oplossen kan alleen op het hoogste niveau staan");
    }
    return machine_error(m, s->line,
                         "interne fout bij het uitvoeren van een instructie");
}

static int rt_exec_block(Machine *m, const StmtList *body, Env *env, Flow *flow)
{
    flow->kind = FLOW_NORMAL;
    flow->value = val_unknown();
    env_push_scope(env);
    for (int i = 0; i < body->n; i++) {
        Flow inner;
        if (rt_exec_stmt(m, body->items[i], env, &inner)) {
            env_pop_scope(env);
            return -1;
        }
        if (inner.kind != FLOW_NORMAL) {
            *flow = inner;
            break;
        }
    }
    env_pop_scope(env);
    return 0;
}

static int rt_constraints_hold(Machine *m, const Partial *partial, int ccount)
{
    Env env;
    env_init(&env);
    env.partial = partial;
    env.has_index = 0;
    env.in_function = 0;
    env.depth = 0;
    for (int i = 0; i < ccount; i++) {
        Value v;
        if (rt_eval(m, m->model->constraints[i].expr, &env, &v)) {
            env_free(&env);
            return -1;
        }
        if (v.kind == V_BOOL) {
            int hold = v.i;
            val_release(v);
            if (!hold) {
                env_free(&env);
                return 0;
            }
        } else if (v.kind == V_UNKNOWN) {
            val_release(v);
        } else {
            val_release(v);
            env_free(&env);
            return machine_error(m, m->model->constraints[i].line,
                                 "beperking moet een booleaanse waarde opleveren");
        }
    }
    env_free(&env);
    return 1;
}

static int rt_exec_body(Machine *m, const StmtList *body, const Partial *partial,
                        const Scope *base, long long index)
{
    Env env;
    env_init(&env);
    for (int i = 0; i < base->n; i++)
        scope_bind(&env.scopes[0], base->items[i].name,
                   val_retain(base->items[i].value), base->items[i].mutable);
    env.partial = partial;
    env.has_index = 1;
    env.index = index;
    env.capture = 1;
    env.in_function = 0;
    env.depth = 0;
    Flow flow;
    if (rt_exec_block(m, body, &env, &flow)) {
        env_free(&env);
        return -1;
    }
    if (flow.kind == FLOW_RETURN) {
        val_release(flow.value);
        env_free(&env);
        int line = body->n > 0 ? body->items[0]->line : 0;
        return machine_error(m, line,
                             "'geef' is alleen toegestaan binnen een functie");
    }
    env_free(&env);
    return 0;
}

static int rt_search(Machine *m, int depth, const StmtList *body,
                     Partial *partial, int vcount, int ccount,
                     long long solve_line, const Scope *base,
                     long long *found, unsigned long long *counter)
{
    if (depth == vcount) {
        if (vcount == 0) {
            (*counter)++;
            if (*counter > LATTICE_SEARCH_LIMIT)
                return machine_error(m, (int)solve_line,
                                     "zoeklimiet overschreden (%llu toewijzingen onderzocht)",
                                     LATTICE_SEARCH_LIMIT);
        }
        int hold = rt_constraints_hold(m, partial, ccount);
        if (hold < 0)
            return -1;
        if (!hold)
            return 0;
        (*found)++;
        return rt_exec_body(m, body, partial, base, *found);
    }
    int n = m->model->vars[depth].nvalues;
    for (int k = 0; k < n; k++) {
        (*counter)++;
        if (*counter > LATTICE_SEARCH_LIMIT)
            return machine_error(m, (int)solve_line,
                                 "zoeklimiet overschreden (%llu toewijzingen onderzocht)",
                                 LATTICE_SEARCH_LIMIT);
        partial->is_set[depth] = 1;
        partial->values[depth] = m->model->vars[depth].values[k];
        int hold = rt_constraints_hold(m, partial, ccount);
        if (hold < 0)
            return -1;
        if (hold &&
            rt_search(m, depth + 1, body, partial, vcount, ccount, solve_line,
                      base, found, counter))
            return -1;
    }
    partial->is_set[depth] = 0;
    return 0;
}

static int rt_solve(Machine *m, const StmtList *body, int vcount, int ccount,
                    int solve_line, const Scope *base, long long *out_found)
{
    Partial partial;
    partial.len = vcount;
    partial.is_set = xmalloc((size_t)(vcount ? vcount : 1) * sizeof(int));
    partial.values = xmalloc((size_t)(vcount ? vcount : 1) * sizeof(long long));
    memset(partial.is_set, 0, (size_t)(vcount ? vcount : 1) * sizeof(int));
    long long found = 0;
    unsigned long long counter = 0;
    int rc = rt_search(m, 0, body, &partial, vcount, ccount, solve_line, base,
                       &found, &counter);
    m->assignments += counter;
    free(partial.is_set);
    free(partial.values);
    if (rc < 0)
        return -1;
    *out_found = found;
    return 0;
}

static int rt_execute(Machine *m)
{
    Env env;
    env_init(&env);
    for (int si = 0; si < m->model->nstmts; si++) {
        const TopStmt *ts = &m->model->stmts[si];
        if (ts->stmt->kind == S_SOLVE) {
            int vcount = 0, ccount = 0;
            while (vcount < m->model->nvars &&
                   m->model->vars[vcount].order < ts->order)
                vcount++;
            while (ccount < m->model->nconstraints &&
                   m->model->constraints[ccount].order < ts->order)
                ccount++;
            long long found = 0;
            if (rt_solve(m, &ts->stmt->u.body, vcount, ccount,
                         ts->stmt->line, &env.scopes[0], &found)) {
                env_free(&env);
                return -1;
            }
            m->last_count = found;
        } else {
            Flow flow;
            if (rt_exec_stmt(m, ts->stmt, &env, &flow)) {
                env_free(&env);
                return -1;
            }
            if (flow.kind == FLOW_RETURN) {
                val_release(flow.value);
                env_free(&env);
                return machine_error(m, ts->stmt->line,
                                     "'geef' is alleen toegestaan binnen een functie");
            }
        }
    }
    env_free(&env);
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Public C API                                                              */
/* ------------------------------------------------------------------------- */

int lattice_run_source(const char *source, LatticeResult *result)
{
    if (!result)
        return 1;
    memset(result, 0, sizeof(*result));
    result->output = xmalloc(1);
    result->output[0] = '\0';
    result->output_len = 0;
    if (!source)
        source = "";

    Arena arena;
    memset(&arena, 0, sizeof(arena));
    Error error;
    memset(&error, 0, sizeof(error));
    TokenVec tokens = {0};
    Program program = {0};
    Model model;
    memset(&model, 0, sizeof(model));
    Machine machine;
    memset(&machine, 0, sizeof(machine));
    bb_init(&machine.out);
    machine.model = &model;
    machine.err = &error;

    size_t len = strlen(source);
    int rc = 0;
    if (lex_source(&arena, source, len, &tokens, &error) ||
        parse_program(&arena, &tokens, &program, &error) ||
        validate_program(&arena, &program, &model, &error))
        rc = -1;
    else
        rc = rt_execute(&machine);

    if (machine.out.data) {
        free(result->output);
        result->output = machine.out.data;
        result->output_len = machine.out.len;
    }
    result->solutions = machine.last_count;
    result->assignments = machine.assignments;
    result->lines = machine.lines;
    result->line_count = machine.line_count;
    result->lines_truncated = machine.lines_truncated;
    if (rc < 0) {
        result->ok = 0;
        result->line = error.line;
        snprintf(result->error, sizeof(result->error),
                 "Lattice-fout [regel %d]: %s", error.line, error.msg);
    } else {
        result->ok = 1;
        result->line = 0;
        result->error[0] = '\0';
    }
    arena_free(&arena);
    return rc < 0 ? 1 : 0;
}

void lattice_result_free(LatticeResult *result)
{
    if (!result)
        return;
    free(result->output);
    for (size_t i = 0; i < result->line_count; i++)
        free(result->lines[i]);
    free(result->lines);
    memset(result, 0, sizeof(*result));
}

const char *lattice_version(void)
{
    return "Lattice C 1.0.0 (pure C11)";
}

int lattice_example_count(void)
{
    return LATTICE_EXAMPLES_EMBED_COUNT;
}

const char *lattice_example_name(int index)
{
    if (index < 0 || index >= LATTICE_EXAMPLES_EMBED_COUNT)
        return NULL;
    return LATTICE_EXAMPLE_NAMES[index];
}

const char *lattice_example_source(int index)
{
    if (index < 0 || index >= LATTICE_EXAMPLES_EMBED_COUNT)
        return NULL;
    return LATTICE_EXAMPLES[index];
}

const char *lattice_syntax_help(void)
{
    return
        "LATTICE C — SYNTAX REFERENCE\n"
        "============================\n"
        "\n"
        "Programma-items (volgorde is belangrijk):\n"
        "  domein naam = 1..9 | {1, 3, 5}\n"
        "  variabele naam in domein\n"
        "  beperking expressie\n"
        "  functie naam(p1, p2) { ... }\n"
        "  toon expressie\n"
        "  laat naam = expressie      # onveranderlijk\n"
        "  stel naam = expressie      # veranderlijk\n"
        "  naam = expressie           # alleen een stel-variabele\n"
        "  als expressie { ... } anders als ... { ... } anders { ... }\n"
        "  zolang expressie { ... }\n"
        "  geef expressie             # alleen in een functie\n"
        "  oplossen { ... }           # alleen op het hoogste niveau\n"
        "  lees(\"pad\")                 # tekstbestand lezen\n"
        "\n"
        "Expressies, van laag naar hoog:\n"
        "  of  <  en  <  niet  <  == != < <= > >=  <  + -  <  * / %  <  -x (unaire)  <  primaire\n"
        "Primaire waarden: geheel getal, \"tekst\", waar, onwaar, naam,\n"
        "  naam(arg, ...), (expressie), lees(\"pad\").\n"
        "Ingebouwd: alle_verschillend(...) som(...) tekst(x).\n"
        "Bij oplossen: nummer, aantal, oplossingen.\n"
        "\n"
        "Opmerkingen:\n"
        "  # regelcommentaar tot het einde van de regel.\n"
        "  Regeleinden scheiden geen statements; accolades doen dat.\n"
        "  Tekstescapes: \\n \\t \\r \\\\ \\\".\n"
        "  + doet tekstconcatenatie; - * / % zijn geheel getal bewerkingen.\n"
        "  en/of zijn kortsluitend; voorwaarden zijn booleaans.\n"
        "  Een oplosblok draait eenmaal per oplossing. Daarbinnen is aantal\n"
        "  gelijk aan nummer; buiten het blok telt aantal de laatste oplossingen.\n"
        "  Domeinen worden oplopend en zonder duplicaten opgesomd.\n"
        "  Limieten: 1.000.000 domeinwaarden, 512 variabelen, 8.000.000\n"
        "  domeinwaarden totaal, 10.000.000 zoektoewijzingen, 1.000.000\n"
        "  lusherhalingen, 1000 recursie-aanroepen, 16 MiB uitvoer.\n"
        "\n"
        "Fouten: Lattice-fout [regel N]: bericht\n"
        "\n"
        "Zie 文档/Lattice语法规则.md voor de volledige specificatie.\n";
}
