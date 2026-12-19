// SPDX-License-Identifier: GPL-3.0-or-later
//
// Whitening, checksums, the XOR pivot and the one AES block the codecs are
// built from.
// Ported from NicoIIT/ha-ble-adv, codecs/utils.py and codecs/zhijia.py (MIT;
// notice in THIRD_PARTY_NOTICES.md).

#include <string.h>

#include "lsb_codec_priv.h"

void lsb_whiten(uint8_t *buf, size_t len, uint8_t seed)
{
    // x^7 + x^4 + 1. Only the seed's low 7 bits count (Zhi Jia v2's 0xD3
    // acts as 0x53), as in the Python.
    unsigned r = seed;
    for (size_t i = 0; i < len; i++) {
        uint8_t mask = 0;
        for (unsigned bit = 0; bit < 8; bit++) {
            r <<= 1;
            if (r & 0x80) {
                r ^= 0x11;
                mask |= (uint8_t)(1u << bit);
            }
            r &= 0x7F;
        }
        buf[i] ^= mask;
    }
}

uint16_t lsb_crc16_x25(const uint8_t *buf, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        for (unsigned bit = 0; bit < 8; bit++) {
            crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0x8408) : (uint16_t)(crc >> 1);
        }
    }
    return (uint16_t)(crc ^ 0xFFFF);
}

static uint16_t ccitt_byte(uint16_t crc, uint8_t byte)
{
    crc ^= (uint16_t)(byte << 8);
    for (unsigned bit = 0; bit < 8; bit++) {
        crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

uint16_t lsb_crc16_ccitt(const uint8_t *buf, size_t len, uint16_t init)
{
    uint16_t crc = init;
    for (size_t i = 0; i < len; i++) {
        crc = ccitt_byte(crc, buf[i]);
    }
    return crc;
}

static uint8_t reverse8(uint8_t x)
{
    x = (uint8_t)((x & 0x55) << 1 | (x & 0xAA) >> 1);
    x = (uint8_t)((x & 0x33) << 2 | (x & 0xCC) >> 2);
    return (uint8_t)(x << 4 | x >> 4);
}

uint16_t lsb_crc16_rev_ccitt(const uint8_t *buf, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crc = ccitt_byte(crc, reverse8(buf[i]));
    }
    crc ^= 0xFFFF;
    return (uint16_t)(reverse8((uint8_t)crc) << 8 | reverse8((uint8_t)(crc >> 8)));
}

void lsb_pivot(uint8_t *buf, size_t len, const uint8_t *index, size_t count, bool odd)
{
    uint8_t pivot = 0;
    for (size_t i = 0; i < count; i++) {
        pivot ^= buf[index[i]];
    }
    if (odd && !(pivot & 1)) {
        pivot ^= 0xFF;
    }
    for (size_t i = 0; i < len; i++) {
        buf[i] ^= pivot;
    }
}

void lsb_reverse_bits(uint8_t *buf, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uint8_t b = buf[i], r = 0;
        for (unsigned bit = 0; bit < 8; bit++) {
            r = (uint8_t)(r << 1 | (b & 1));
            b >>= 1;
        }
        buf[i] = r;
    }
}

// ---------------------------------------------------------------- AES-128

static const uint8_t SBOX[256] = {
    0x63, 0x7C, 0x77, 0x7B, 0xF2, 0x6B, 0x6F, 0xC5, 0x30, 0x01, 0x67, 0x2B, 0xFE, 0xD7, 0xAB, 0x76,
    0xCA, 0x82, 0xC9, 0x7D, 0xFA, 0x59, 0x47, 0xF0, 0xAD, 0xD4, 0xA2, 0xAF, 0x9C, 0xA4, 0x72, 0xC0,
    0xB7, 0xFD, 0x93, 0x26, 0x36, 0x3F, 0xF7, 0xCC, 0x34, 0xA5, 0xE5, 0xF1, 0x71, 0xD8, 0x31, 0x15,
    0x04, 0xC7, 0x23, 0xC3, 0x18, 0x96, 0x05, 0x9A, 0x07, 0x12, 0x80, 0xE2, 0xEB, 0x27, 0xB2, 0x75,
    0x09, 0x83, 0x2C, 0x1A, 0x1B, 0x6E, 0x5A, 0xA0, 0x52, 0x3B, 0xD6, 0xB3, 0x29, 0xE3, 0x2F, 0x84,
    0x53, 0xD1, 0x00, 0xED, 0x20, 0xFC, 0xB1, 0x5B, 0x6A, 0xCB, 0xBE, 0x39, 0x4A, 0x4C, 0x58, 0xCF,
    0xD0, 0xEF, 0xAA, 0xFB, 0x43, 0x4D, 0x33, 0x85, 0x45, 0xF9, 0x02, 0x7F, 0x50, 0x3C, 0x9F, 0xA8,
    0x51, 0xA3, 0x40, 0x8F, 0x92, 0x9D, 0x38, 0xF5, 0xBC, 0xB6, 0xDA, 0x21, 0x10, 0xFF, 0xF3, 0xD2,
    0xCD, 0x0C, 0x13, 0xEC, 0x5F, 0x97, 0x44, 0x17, 0xC4, 0xA7, 0x7E, 0x3D, 0x64, 0x5D, 0x19, 0x73,
    0x60, 0x81, 0x4F, 0xDC, 0x22, 0x2A, 0x90, 0x88, 0x46, 0xEE, 0xB8, 0x14, 0xDE, 0x5E, 0x0B, 0xDB,
    0xE0, 0x32, 0x3A, 0x0A, 0x49, 0x06, 0x24, 0x5C, 0xC2, 0xD3, 0xAC, 0x62, 0x91, 0x95, 0xE4, 0x79,
    0xE7, 0xC8, 0x37, 0x6D, 0x8D, 0xD5, 0x4E, 0xA9, 0x6C, 0x56, 0xF4, 0xEA, 0x65, 0x7A, 0xAE, 0x08,
    0xBA, 0x78, 0x25, 0x2E, 0x1C, 0xA6, 0xB4, 0xC6, 0xE8, 0xDD, 0x74, 0x1F, 0x4B, 0xBD, 0x8B, 0x8A,
    0x70, 0x3E, 0xB5, 0x66, 0x48, 0x03, 0xF6, 0x0E, 0x61, 0x35, 0x57, 0xB9, 0x86, 0xC1, 0x1D, 0x9E,
    0xE1, 0xF8, 0x98, 0x11, 0x69, 0xD9, 0x8E, 0x94, 0x9B, 0x1E, 0x87, 0xE9, 0xCE, 0x55, 0x28, 0xDF,
    0x8C, 0xA1, 0x89, 0x0D, 0xBF, 0xE6, 0x42, 0x68, 0x41, 0x99, 0x2D, 0x0F, 0xB0, 0x54, 0xBB, 0x16,
};

static uint8_t xtime(uint8_t x)
{
    return (uint8_t)(x << 1 ^ ((x & 0x80) ? 0x1B : 0x00));
}

void lsb_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    uint8_t w[176];  // the expanded key, 11 round keys
    memcpy(w, key, 16);
    uint8_t rcon = 1;
    for (unsigned i = 16; i < sizeof w; i += 4) {
        uint8_t t[4] = {w[i - 4], w[i - 3], w[i - 2], w[i - 1]};
        if (i % 16 == 0) {
            uint8_t first = t[0];
            t[0] = SBOX[t[1]] ^ rcon;
            t[1] = SBOX[t[2]];
            t[2] = SBOX[t[3]];
            t[3] = SBOX[first];
            rcon = xtime(rcon);
        }
        for (unsigned j = 0; j < 4; j++) {
            w[i + j] = w[i + j - 16] ^ t[j];
        }
    }

    uint8_t s[16], t[16];
    for (unsigned i = 0; i < 16; i++) {
        s[i] = in[i] ^ w[i];
    }
    for (unsigned round = 1; round <= 10; round++) {
        // SubBytes and ShiftRows: column-major state, row r shifted left by r.
        for (unsigned c = 0; c < 4; c++) {
            for (unsigned r = 0; r < 4; r++) {
                t[4 * c + r] = SBOX[s[4 * ((c + r) % 4) + r]];
            }
        }
        if (round < 10) {
            for (unsigned c = 0; c < 4; c++) {
                uint8_t *a = t + 4 * c;
                uint8_t  x = a[0] ^ a[1] ^ a[2] ^ a[3];
                uint8_t  a0 = a[0];
                a[0] ^= x ^ xtime(a[0] ^ a[1]);
                a[1] ^= x ^ xtime(a[1] ^ a[2]);
                a[2] ^= x ^ xtime(a[2] ^ a[3]);
                a[3] ^= x ^ xtime(a[3] ^ a0);
            }
        }
        for (unsigned i = 0; i < 16; i++) {
            s[i] = t[i] ^ w[16 * round + i];
        }
    }
    memcpy(out, s, 16);
}
