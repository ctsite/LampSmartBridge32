// SPDX-License-Identifier: GPL-3.0-or-later
//
// Zhi Mei frames: v1, and v2, which Zhi Guang 2 shares. Ported from
// NicoIIT/ha-ble-adv, codecs/zhimei.py (MIT; notice in THIRD_PARTY_NOTICES.md).

#include <string.h>

#include "lsb_codec_priv.h"

#define V1_LEN      14  // readable bytes (v1 has no prefix)
#define V1_CRC_LEN  13  // the CRC leaves out the last readable byte
#define V1_TAIL     9   // where the inner matrix pass starts
#define V1_PAIR     0xB4
#define V2_LEN      8   // readable bytes after the prefix

static const uint8_t V2_PIVOT[] = {0, 1, 6, 7};

// ---------------------------------------------------------------- v1

static const uint8_t MATRIX[16] = {
    29, 4, 17, 32, 152, 117, 40, 70, 11, 175, 67, 172, 214, 190, 137, 142,
};

// _apply_matrix: the pivot comes from the nibbles of the second byte, which
// is the seed for the whole buffer and tx_count for the tail.
static void apply_matrix(uint8_t *buf, size_t len, unsigned key)
{
    uint8_t pivot = MATRIX[(buf[1] >> 4) ^ (buf[1] & 0x0F)];
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)((buf[i] ^ pivot) + MATRIX[(key + i) & 0x0F]);
    }
}

// _unapply_matrix: the first byte is 0xFF in the clear, which gives the
// pivot back.
static void unapply_matrix(uint8_t *buf, size_t len, unsigned key)
{
    uint8_t pivot = (uint8_t)(buf[0] - MATRIX[key & 0x0F]) ^ 0xFF;
    for (size_t i = 0; i < len; i++) {
        buf[i] = (uint8_t)(buf[i] - MATRIX[(key + i) & 0x0F]) ^ pivot;
    }
}

static size_t v1_pack(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                      uint8_t *out)
{
    (void)def;
    out[0] = 0xFF;
    out[1] = conf->seed;
    out[2] = conf->tx_count;
    out[3] = (uint8_t)conf->id;
    out[4] = (uint8_t)(conf->id >> 8);
    out[5] = (uint8_t)(conf->id >> 16);
    out[6] = (uint8_t)(conf->id >> 24);
    out[7] = cmd->cmd;
    out[8] = conf->index;
    out[9] = 0xFF;
    out[10] = conf->tx_count;
    out[11] = cmd->arg0;
    out[12] = cmd->arg1;
    out[13] = cmd->arg2;
    return V1_LEN;
}

// Pairing frames skip the inner pass over the tail.
static size_t v1_encrypt(uint8_t *buf, size_t len)
{
    if (len != V1_LEN) {
        return 0;
    }
    if (buf[7] != V1_PAIR) {
        apply_matrix(buf + V1_TAIL, V1_LEN - V1_TAIL, 10);
    }
    lsb_put_le16(buf + V1_LEN, lsb_crc16_ccitt(buf, V1_CRC_LEN, 0));
    apply_matrix(buf, V1_LEN + 2, 6);
    return V1_LEN + 2;
}

static size_t v1_decrypt(uint8_t *buf, size_t len)
{
    if (len != V1_LEN + 2) {
        return 0;
    }
    unapply_matrix(buf, len, 6);
    if (lsb_crc16_ccitt(buf, V1_CRC_LEN, 0) != lsb_get_le16(buf + V1_LEN)) {
        return 0;
    }
    if (buf[7] != V1_PAIR) {
        unapply_matrix(buf + V1_TAIL, V1_LEN - V1_TAIL, 10);
    }
    if (buf[2] != buf[10] || buf[0] != 0xFF || buf[9] != 0xFF) {
        return 0;
    }
    return V1_LEN;
}

static bool v1_unpack(const lsb_codec_def_t *def, const uint8_t *d, size_t len, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    (void)def;
    if (len != V1_LEN) {
        return false;
    }
    conf->index = d[8];
    conf->tx_count = d[2];
    conf->seed = d[1];
    conf->id = (uint32_t)d[3] | (uint32_t)d[4] << 8 | (uint32_t)d[5] << 16 | (uint32_t)d[6] << 24;
    cmd->cmd = d[7];
    cmd->arg0 = d[11];
    cmd->arg1 = d[12];
    cmd->arg2 = d[13];
    return true;
}

const lsb_frame_ops_t lsb_zhimei_v1_ops = {v1_pack, v1_encrypt, v1_decrypt, v1_unpack};

// ---------------------------------------------------------------- v2

static size_t v2_pack(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                      uint8_t *out)
{
    (void)def;
    uint8_t id0 = (uint8_t)conf->id;
    uint8_t id1 = (uint8_t)(conf->id >> 8);
    out[0] = id1;
    out[1] = cmd->arg0;
    out[2] = conf->index;
    out[3] = cmd->arg1;
    out[4] = cmd->cmd;
    out[5] = id0;
    out[6] = conf->tx_count ^ id1;
    out[7] = cmd->arg0 ^ cmd->arg2;
    lsb_pivot(out, V2_LEN, V2_PIVOT, sizeof V2_PIVOT, false);
    return V2_LEN;
}

static size_t v2_encrypt(uint8_t *buf, size_t len)
{
    lsb_put_le16(buf + len, lsb_crc16_rev_ccitt(buf, len));
    len += 2;
    lsb_whiten(buf, len, 0x48);
    return len;
}

static size_t v2_decrypt(uint8_t *buf, size_t len)
{
    if (len < 2) {
        return 0;
    }
    lsb_whiten(buf, len, 0x48);
    len -= 2;
    return lsb_crc16_rev_ccitt(buf, len) == lsb_get_le16(buf + len) ? len : 0;
}

static bool v2_unpack(const lsb_codec_def_t *def, const uint8_t *buf, size_t len, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    (void)def;
    if (len != V2_LEN) {
        return false;
    }
    uint8_t d[V2_LEN];
    memcpy(d, buf, V2_LEN);
    lsb_pivot(d, V2_LEN, V2_PIVOT, sizeof V2_PIVOT, false);
    conf->index = d[2];
    conf->tx_count = d[6] ^ d[0];
    conf->id = (uint32_t)(d[5] | d[0] << 8);
    cmd->cmd = d[4];
    cmd->arg0 = d[1];
    cmd->arg1 = d[3];
    cmd->arg2 = d[7] ^ d[1];
    return true;
}

const lsb_frame_ops_t lsb_zhimei_v2_ops = {v2_pack, v2_encrypt, v2_decrypt, v2_unpack};
