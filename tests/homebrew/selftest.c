/* Self-test homebrew for the EE recompiler (phase 4).
 *
 * Built twice from this single source:
 *   - for the EE (clang, mipsel, -march=mips2): recompiled by ps2-recomp and
 *     run natively by runner.c; text goes to the EE debug serial port;
 *   - for the host (-DHOST): plain native program, FPU in round-toward-zero.
 * The two outputs must be identical. Restrictions (generic MIPS II is not
 * the R5900): no sqrtf (operand field differs), no float->int conversion
 * (trunc.w.s does not exist on the EE), no double, no 64-bit division
 * (needs a support library), float values kept in the normal range.
 * Inputs come from volatile variables so that no compiler folds them with
 * its own rounding rules. */
#ifdef HOST
#include <fenv.h>
#include <stdio.h>
static void out_char(char c) { putchar(c); }
#else
static void out_char(char c) { *(volatile unsigned char*)0xb000f180u = (unsigned char)c; } /* SIO TX, kseg1 */
#endif

typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;

static void out_str(const char* s) { while (*s) out_char(*s++); }
static void out_hex(u32 v) {
    for (int i = 7; i >= 0; --i) out_char("0123456789abcdef"[(v >> (4 * i)) & 15]);
}
static u32 checksum = 0x12345678;
static void report(const char* name, u32 v) {
    out_str(name);
    out_str(" = ");
    out_hex(v);
    out_char('\n');
    checksum = (checksum ^ v) * 0x01000193u + 0x9e3779b9u;
}
static u32 fbits(float f) { union { float f; u32 u; } x; x.f = f; return x.u; }

volatile s32 vin[8] = {7, -13, 100000, -2147483647, 3, 255, 65535, 12345};
volatile float fin[6] = {1.5f, -0.3333333f, 3.14159265f, 1000.25f, -2.0e-3f, 7.0e5f};

/* --- integer -------------------------------------------------------------- */
static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

static unsigned char sieve_buf[4096]; /* .bss */
static u32 primes(void) {
    u32 count = 0, sum = 0;
    for (int i = 2; i < 4096; ++i) {
        if (sieve_buf[i]) continue;
        ++count;
        sum += (u32)i;
        for (int j = i * 2; j < 4096; j += i) sieve_buf[j] = 1;
    }
    return count * 65536u + (sum & 0xffff);
}

static u32 crc_table[256];
static u32 crc32(const unsigned char* p, int n) {
    if (!crc_table[1])
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
    u32 c = 0xffffffffu;
    while (n--) c = crc_table[(c ^ *p++) & 0xff] ^ (c >> 8);
    return c ^ 0xffffffffu;
}

static u32 divmod(void) {
    u32 h = 0;
    for (int i = 0; i < 8; ++i)
        for (int j = 0; j < 8; ++j) {
            s32 a = vin[i], b = vin[j];
            if (b == 0 || (a == -2147483647 - 1 && b == -1)) continue;
            h = h * 31u + (u32)(a / b) + (u32)(a % b) * 7u + ((u32)a / (u32)b) + ((u32)a % (u32)b);
        }
    return h;
}

static u32 shifts(void) {
    u32 h = 0;
    for (int i = 0; i < 8; ++i) {
        s32 a = vin[i];
        for (int s = 0; s < 32; s += 5) h += (u32)(a >> s) ^ ((u32)a >> s) ^ ((u32)a << s);
        h += (u32)(a < vin[(i + 1) & 7]) + (u32)((u32)a < (u32)vin[(i + 3) & 7]) * 2u;
    }
    return h;
}

static u32 wide(void) { /* 64-bit add/mul/shift on a 32-bit ABI (no division) */
    u64 x = 0x123456789abcdefull;
    for (int i = 0; i < 8; ++i) x = x * (u64)(u32)vin[i] + (x >> 7) + ((u64)(s32)vin[(i + 2) & 7] << 13);
    return (u32)x ^ (u32)(x >> 32);
}

/* switch with a dense range: compiled to a jump table */
static u32 dispatch(int k) {
    switch (k) {
    case 0: return 11;
    case 1: return 23;
    case 2: return 37;
    case 3: return 41;
    case 4: return 59;
    case 5: return 67;
    case 6: return 73;
    case 7: return 89;
    case 8: return 97;
    default: return 3;
    }
}

/* switch whose cases have different effects: cannot become a value table */
static u32 machine(const unsigned char* prog, int n) {
    u32 h = 0x811c9dc5u, r = 1;
    for (int i = 0; i < n; ++i) {
        switch (prog[i] % 10) {
        case 0: h = h * 3u + 1u; break;
        case 1: h ^= h >> 3; break;
        case 2: r += h & 0xff; break;
        case 3: h = (h << 7) | (h >> 25); break;
        case 4: h -= r; break;
        case 5: r = r * 7u + h; break;
        case 6: h ^= 0xdeadbeefu; break;
        case 7: if (h & 1) r ^= h; else h += r; break;
        case 8: h = h * 0x01000193u; break;
        default: r -= 3u; h += (u32)i; break;
        }
    }
    return h ^ r;
}

typedef u32 (*Op)(u32, u32);
static u32 op_add(u32 a, u32 b) { return a + b; }
static u32 op_xor(u32 a, u32 b) { return a ^ b; }
static u32 op_mul(u32 a, u32 b) { return a * b; }
static u32 op_rot(u32 a, u32 b) { return (a << (b & 31)) | (a >> ((32 - (b & 31)) & 31)); }
static Op ops[4] = {op_add, op_xor, op_mul, op_rot}; /* .data function pointers -> jalr */

struct Item { s32 key; u32 payload; char tag[6]; };
static struct Item items[24];
static void sort_items(int (*less)(const struct Item*, const struct Item*)) {
    for (int i = 1; i < 24; ++i) {
        struct Item t = items[i];
        int j = i - 1;
        while (j >= 0 && less(&t, &items[j])) { items[j + 1] = items[j]; --j; }
        items[j + 1] = t;
    }
}
static int by_key(const struct Item* a, const struct Item* b) { return a->key < b->key; }
static int by_tag(const struct Item* a, const struct Item* b) {
    for (int i = 0; i < 6; ++i)
        if (a->tag[i] != b->tag[i]) return (unsigned char)a->tag[i] < (unsigned char)b->tag[i];
    return 0;
}

static int my_strlen(const char* s) { int n = 0; while (s[n]) ++n; return n; }
static void my_memcpy(void* d, const void* s, int n) {
    unsigned char* dd = d;
    const unsigned char* ss = s;
    while (n--) *dd++ = *ss++;
}
static unsigned char text[200];

/* --- floating point (normal range only) --------------------------------- */
static float poly(float x) { return ((0.25f * x - 1.5f) * x + 2.0f) * x - 0.125f; }
static u32 floats(void) {
    u32 h = 0;
    float acc = 0.0f;
    for (int i = 0; i < 6; ++i) {
        float a = fin[i], b = fin[(i + 1) % 6];
        h = h * 33u + fbits(a + b) + fbits(a - b) * 3u + fbits(a * b) * 5u + fbits(a / b) * 7u;
        h += fbits(poly(a)) + (u32)(a < b) + (u32)(a <= b) * 2u + (u32)(a == b) * 4u;
        acc = acc * 0.5f + a * b;
        h ^= fbits((float)vin[i]) + fbits(-a) + fbits(a < 0 ? -a : a);
    }
    return h ^ fbits(acc);
}
static u32 matrix(void) {
    float m[4][4], v[4] = {fin[0], fin[1], fin[2], fin[3]}, r[4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) m[i][j] = fin[(i + j) % 6] * (float)(i - j + 1);
    for (int k = 0; k < 3; ++k) {
        for (int i = 0; i < 4; ++i) {
            r[i] = 0.0f;
            for (int j = 0; j < 4; ++j) r[i] += m[i][j] * v[j];
        }
        for (int i = 0; i < 4; ++i) v[i] = r[i] * 0.001f;
    }
    return fbits(v[0]) ^ fbits(v[1]) * 3u ^ fbits(v[2]) * 5u ^ fbits(v[3]) * 7u;
}

int main(void) {
#if defined(HOST) && !defined(HOST_ROUND_NEAREST) /* HOST_ROUND_NEAREST: sensitivity check only */
    fesetround(FE_TOWARDZERO);
#endif
    out_str("EE self-test\n");
    report("fib(20)", (u32)fib(20));
    report("primes<4096", primes());
    for (int i = 0; i < 200; ++i) text[i] = (unsigned char)(i * 7 + vin[i & 7]);
    report("crc32", crc32(text, 200));
    report("divmod", divmod());
    report("shifts", shifts());
    report("wide64", wide());
    u32 d = 0;
    for (int k = -2; k < 12; ++k) d = d * 5u + dispatch(k + (vin[0] - 7));
    report("switch", d);
    report("jumptable", machine(text, 200));
    u32 f = 1;
    for (int i = 0; i < 40; ++i) f = ops[i & 3](f, (u32)vin[i & 7] + (u32)i);
    report("fnptr", f);
    for (int i = 0; i < 24; ++i) {
        items[i].key = (s32)((u32)(i * 2654435761u) >> 3) - 100000000;
        items[i].payload = (u32)i;
        for (int k = 0; k < 6; ++k) items[i].tag[k] = (char)('a' + (i * 7 + k * 3) % 26);
    }
    sort_items(by_key);
    u32 s = 0;
    for (int i = 0; i < 24; ++i) s = s * 29u + items[i].payload;
    sort_items(by_tag);
    for (int i = 0; i < 24; ++i) s = s * 31u + items[i].payload;
    report("sort", s);
    const char* msg = "Native reconstruction, no emulation.";
    my_memcpy(text, msg, my_strlen(msg) + 1);
    report("string", (u32)my_strlen((const char*)text) * 0x10000u + crc32(text, my_strlen(msg)) % 65521u);
    report("float", floats());
    report("matrix", matrix());
    report("checksum", checksum);
    out_str("SELFTEST DONE\n");
    return 0;
}
