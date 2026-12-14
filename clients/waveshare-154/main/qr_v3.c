#include "qr_v3.h"
#include <string.h>

// QR Version 3-L: size=29, total codewords=70, data codewords=55, EC codewords=15 (1 block)
#define QR_SZ 29
#define QR_DATA_CW 55
#define QR_EC_CW   15

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) r ^= a;
        uint8_t hi = a & 0x80;
        a <<= 1;
        if (hi) a ^= 0x1D;
        b >>= 1;
    }
    return r;
}

static void rs_compute_ec(const uint8_t *data, int dlen, uint8_t *ec, int eclen) {
    // Build generator polynomial for eclen=15: prod_{i=0}^{14}(x - alpha^i)
    uint8_t gen[16] = {0};
    gen[0] = 1;
    uint8_t root = 1;
    for (int i = 0; i < eclen; i++) {
        for (int j = i + 1; j > 0; j--) {
            gen[j] = gen[j - 1] ^ gf_mul(gen[j], root);
        }
        gen[0] = gf_mul(gen[0], root);
        root = gf_mul(root, 2);
    }
    // Note: gen[eclen]..gen[0] is x^eclen + g_{eclen-1} x^{eclen-1} + ... + g_0
    memset(ec, 0, (size_t)eclen);
    for (int i = 0; i < dlen; i++) {
        uint8_t factor = data[i] ^ ec[0];
        memmove(ec, ec + 1, (size_t)(eclen - 1));
        ec[eclen - 1] = 0;
        for (int j = 0; j < eclen; j++) {
            ec[j] ^= gf_mul(gen[eclen - 1 - j], factor);
        }
    }
}

static void set_func(uint8_t *m, uint8_t *is_func, int x, int y, int val) {
    if (x < 0 || x >= QR_SZ || y < 0 || y >= QR_SZ) return;
    m[y * QR_SZ + x] = (uint8_t)val;
    is_func[y * QR_SZ + x] = 1;
}

static void draw_finder(uint8_t *m, uint8_t *f, int ox, int oy) {
    for (int dy = -1; dy <= 7; dy++) {
        for (int dx = -1; dx <= 7; dx++) {
            int dark = 0;
            if (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) {
                if (dx == 0 || dx == 6 || dy == 0 || dy == 6 || (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4))
                    dark = 1;
            }
            set_func(m, f, ox + dx, oy + dy, dark);
        }
    }
}

static void draw_alignment(uint8_t *m, uint8_t *f, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int adx = dx < 0 ? -dx : dx;
            int ady = dy < 0 ? -dy : dy;
            int dist = adx > ady ? adx : ady;
            set_func(m, f, cx + dx, cy + dy, (dist == 0 || dist == 2) ? 1 : 0);
        }
    }
}

bool qr_v3_encode(const char *text, uint8_t out[QR_SZ * QR_SZ]) {
    if (!text) return false;
    size_t len = strlen(text);
    if (len > 53) len = 53;

    // 1. Build 55-byte data codeword stream (Byte mode 0100 + 8-bit length + payload + terminator + pad)
    uint8_t cw[QR_DATA_CW + QR_EC_CW];
    memset(cw, 0, sizeof(cw));
    int bitpos = 0;
    #define PUSH_BITS(val, n) do { \
        for (int _b = (n) - 1; _b >= 0; _b--) { \
            if (((val) >> _b) & 1) cw[bitpos >> 3] |= (uint8_t)(0x80 >> (bitpos & 7)); \
            bitpos++; \
        } \
    } while (0)

    PUSH_BITS(0x4, 4);
    PUSH_BITS((int)len, 8);
    for (size_t i = 0; i < len; i++) PUSH_BITS((uint8_t)text[i], 8);
    int rem = QR_DATA_CW * 8 - bitpos;
    if (rem > 4) rem = 4;
    if (rem > 0) PUSH_BITS(0, rem);
    while (bitpos & 7) bitpos++;
    uint8_t pad[2] = {0xEC, 0x11};
    int pi = 0;
    while (bitpos < QR_DATA_CW * 8) {
        cw[bitpos >> 3] = pad[pi++ & 1];
        bitpos += 8;
    }
    #undef PUSH_BITS

    // 2. Compute 15 Reed-Solomon EC codewords
    rs_compute_ec(cw, QR_DATA_CW, cw + QR_DATA_CW, QR_EC_CW);

    // 3. Place function patterns
    uint8_t is_func[QR_SZ * QR_SZ];
    memset(out, 0, QR_SZ * QR_SZ);
    memset(is_func, 0, sizeof(is_func));
    draw_finder(out, is_func, 0, 0);
    draw_finder(out, is_func, QR_SZ - 7, 0);
    draw_finder(out, is_func, 0, QR_SZ - 7);
    draw_alignment(out, is_func, 22, 22); // Version 3 alignment center at (22,22)

    for (int i = 0; i < QR_SZ; i++) {
        if (!is_func[6 * QR_SZ + i]) set_func(out, is_func, i, 6, (i & 1) == 0);
        if (!is_func[i * QR_SZ + 6]) set_func(out, is_func, 6, i, (i & 1) == 0);
    }
    // Reserve format info areas & dark module
    for (int i = 0; i <= 8; i++) {
        if (!is_func[8 * QR_SZ + i]) set_func(out, is_func, i, 8, 0);
        if (!is_func[i * QR_SZ + 8]) set_func(out, is_func, 8, i, 0);
    }
    for (int i = QR_SZ - 8; i < QR_SZ; i++) {
        set_func(out, is_func, i, 8, 0);
        set_func(out, is_func, 8, i, 0);
    }
    set_func(out, is_func, 8, QR_SZ - 8, 1); // Dark module

    // 4. Zig-zag place all 70*8 = 560 bits with Mask 0 ((x+y)%2==0)
    int bi = 0;
    int total_bits = (QR_DATA_CW + QR_EC_CW) * 8;
    for (int right = QR_SZ - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < QR_SZ; vert++) {
            int y = ((right + 1) & 2) ? vert : (QR_SZ - 1 - vert);
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                if (!is_func[y * QR_SZ + x]) {
                    int dark = 0;
                    if (bi < total_bits) {
                        dark = (cw[bi >> 3] >> (7 - (bi & 7))) & 1;
                        bi++;
                    }
                    if (((x + y) & 1) == 0) dark ^= 1; // Mask 0
                    out[y * QR_SZ + x] = (uint8_t)dark;
                }
            }
        }
    }

    // 5. Write Format Information for ECC=L (01), Mask=0 (000) -> 15-bit BCH(15,5) ^ 0x5412 = 0x77C4
    const uint16_t fmt = 0x77C4;
    for (int i = 0; i <= 5; i++)  out[i * QR_SZ + 8] = (fmt >> i) & 1;
    out[7 * QR_SZ + 8] = (fmt >> 6) & 1;
    out[8 * QR_SZ + 8] = (fmt >> 7) & 1;
    out[8 * QR_SZ + 7] = (fmt >> 8) & 1;
    for (int i = 9; i < 15; i++)  out[8 * QR_SZ + (14 - i)] = (fmt >> i) & 1;
    for (int i = 0; i < 8; i++)   out[8 * QR_SZ + (QR_SZ - 1 - i)] = (fmt >> i) & 1;
    for (int i = 8; i < 15; i++)  out[(QR_SZ - 15 + i) * QR_SZ + 8] = (fmt >> i) & 1;
    return true;
}
