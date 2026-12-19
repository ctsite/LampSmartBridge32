// SPDX-License-Identifier: GPL-3.0-or-later
//
// The LampSmart Pro encodings: FanLampEncoderV1, FanLampEncoderV1aa and
// FanLampEncoderV2 in ha-ble-adv's codecs/fanlamp.py, as the LampSmart Pro
// app sends them (device type 0x0100, Pair argument 0x81). Ported from
// NicoIIT/ha-ble-adv (MIT; notice in THIRD_PARTY_NOTICES.md).
//
// V1 and V1aa carry the same 14 readable bytes:
//   cmd, group+index (2, LE), arg0, arg1, arg2, tx, param,
//   seed ^ id bits 16-23, seed, seed (2, BE), CRC (2, BE)
// V1 adds a second CRC, V1aa a 0xAA byte; both are then bit-reversed and
// whitened. V2 carries 22:
//   variant (3), tx, device type (2, LE), id (4, LE), index, cmd, 0, param,
//   arg0, arg1, arg2, signature (2, LE), 0, seed (2, LE)
// whitened with a byte table, then a CRC (2, LE). The signature is the first
// two bytes of AES-128 over bytes 1-16, 0 when the codec sends none.

#include <string.h>

#include "lsb_codec_priv.h"

#define CMD_PAIR 0x28
#define CMD_RGB  0x22  // the only command whose arg2 V1 carries as given

// ---------------------------------------------------------------- V1 and V1aa

// _get_arg2 with arg2_only_on_pair, which both LampSmart Pro V1 codecs set.
static uint8_t v1_arg2(const lsb_codec_def_t *def, uint8_t cmd, uint8_t arg2)
{
    if (cmd == CMD_RGB) {
        return arg2;
    }
    return cmd == CMD_PAIR ? def->fl_arg2 : 0;
}

static size_t v1_pack(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                      uint8_t *out)
{
    bool     pair = cmd->cmd == CMD_PAIR;
    uint8_t  seed8 = (uint8_t)conf->seed;
    uint32_t id = conf->id;
    out[0] = cmd->cmd;
    lsb_put_le16(out + 1, (uint16_t)((id & 0xF0FF) | (uint32_t)(conf->index & 0x0F) << 8));
    out[3] = pair ? (uint8_t)id : cmd->arg0;
    out[4] = pair ? (uint8_t)((id >> 8) & 0xF0) : cmd->arg1;
    out[5] = v1_arg2(def, cmd->cmd, cmd->arg2);
    out[6] = conf->tx_count;
    out[7] = (def->fl_arg2 == 0 && pair) ? def->header[0] : cmd->param;
    out[8] = seed8 ^ (uint8_t)(id >> 16);
    out[9] = seed8;
    out[10] = (uint8_t)(conf->seed >> 8);
    out[11] = (uint8_t)conf->seed;
    uint16_t crc = lsb_crc16_ccitt(out, 12, conf->seed ^ 0xFFFF);
    out[12] = (uint8_t)(crc >> 8);
    out[13] = (uint8_t)crc;
    return 14;
}

static bool v1_unpack(const lsb_codec_def_t *def, const uint8_t *d, size_t len, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    if (len != 14) {
        return false;
    }
    uint16_t seed = (uint16_t)(d[10] << 8 | d[11]);
    uint8_t  seed8 = (uint8_t)seed;
    if (lsb_crc16_ccitt(d, 12, seed ^ 0xFFFF) != (uint16_t)(d[12] << 8 | d[13]) ||
        v1_arg2(def, d[0], d[5]) != d[5] || d[9] != seed8) {
        return false;
    }
    uint16_t gi = lsb_get_le16(d + 1);
    conf->index = (uint8_t)((gi & 0x0F00) >> 8);
    conf->id = (uint32_t)(gi & 0xF0FF) | (uint32_t)(seed8 ^ d[8]) << 16;
    conf->tx_count = d[6];
    conf->seed = seed;
    cmd->cmd = d[0];
    if (d[0] != CMD_PAIR) {
        cmd->param = d[7];
        cmd->arg0 = d[3];
        cmd->arg1 = d[4];
        if (d[0] == CMD_RGB) {
            cmd->arg2 = d[5];
        }
        return true;
    }
    // Pair carries the ID's low bits in place of arguments.
    cmd->param = def->fl_arg2 == 0 ? 0 : d[7];
    return d[3] == (uint8_t)conf->id && d[4] == (uint8_t)((conf->id >> 8) & 0xF0);
}

// V1: a CRC of its own, from 0xA5BE (the CRC of 98 43 AF 0B 46 from 0xFFFF).
static size_t v1_encrypt(uint8_t *buf, size_t len)
{
    uint16_t crc = lsb_crc16_ccitt(buf, len, 0xA5BE);
    buf[len++] = (uint8_t)(crc >> 8);
    buf[len++] = (uint8_t)crc;
    lsb_reverse_bits(buf, len);
    lsb_whiten(buf, len, 0x0C);
    return len;
}

static size_t v1_decrypt(uint8_t *buf, size_t len)
{
    if (len < 3) {
        return 0;
    }
    lsb_whiten(buf, len, 0x0C);
    lsb_reverse_bits(buf, len);
    len -= 2;
    return lsb_crc16_ccitt(buf, len, 0xA5BE) == (uint16_t)(buf[len] << 8 | buf[len + 1]) ? len : 0;
}

// V1aa: 0xAA in place of the second CRC, and another whitening seed.
static size_t v1aa_encrypt(uint8_t *buf, size_t len)
{
    buf[len++] = 0xAA;
    lsb_reverse_bits(buf, len);
    lsb_whiten(buf, len, 0x2B);
    return len;
}

static size_t v1aa_decrypt(uint8_t *buf, size_t len)
{
    if (len < 2) {
        return 0;
    }
    lsb_whiten(buf, len, 0x2B);
    lsb_reverse_bits(buf, len);
    return buf[len - 1] == 0xAA ? len - 1 : 0;
}

const lsb_frame_ops_t lsb_fanlamp_v1_ops = {v1_pack, v1_encrypt, v1_decrypt, v1_unpack};
const lsb_frame_ops_t lsb_fanlamp_v1aa_ops = {v1_pack, v1aa_encrypt, v1aa_decrypt, v1_unpack};

// ---------------------------------------------------------------- V2

#define V2_LEN 22  // readable bytes

static const uint8_t XBOXES[128] = {
    0xB7, 0xFD, 0x93, 0x26, 0x36, 0x3F, 0xF7, 0xCC, 0x34, 0xA5, 0xE5, 0xF1, 0x71, 0xD8, 0x31, 0x15,
    0x04, 0xC7, 0x23, 0xC3, 0x18, 0x96, 0x05, 0x9A, 0x07, 0x12, 0x80, 0xE2, 0xEB, 0x27, 0xB2, 0x75,
    0xD0, 0xEF, 0xAA, 0xFB, 0x43, 0x4D, 0x33, 0x85, 0x45, 0xF9, 0x02, 0x7F, 0x50, 0x3C, 0x9F, 0xA8,
    0x51, 0xA3, 0x40, 0x8F, 0x92, 0x9D, 0x38, 0xF5, 0xBC, 0xB6, 0xDA, 0x21, 0x10, 0xFF, 0xF3, 0xD2,
    0xE0, 0x32, 0x3A, 0x0A, 0x49, 0x06, 0x24, 0x5C, 0xC2, 0xD3, 0xAC, 0x62, 0x91, 0x95, 0xE4, 0x79,
    0xE7, 0xC8, 0x37, 0x6D, 0x8D, 0xD5, 0x4E, 0xA9, 0x6C, 0x56, 0xF4, 0xEA, 0x65, 0x7A, 0xAE, 0x08,
    0xE1, 0xF8, 0x98, 0x11, 0x69, 0xD9, 0x8E, 0x94, 0x9B, 0x1E, 0x87, 0xE9, 0xCE, 0x55, 0x28, 0xDF,
    0x8C, 0xA1, 0x89, 0x0D, 0xBF, 0xE6, 0x42, 0x68, 0x41, 0x99, 0x2D, 0x0F, 0xB0, 0x54, 0xBB, 0x16,
};

// _whiten: its own inverse.
static void v2_whiten(uint8_t *buf, size_t len, uint8_t seed, unsigned salt)
{
    for (size_t i = 0; i < len; i++) {
        buf[i] ^= XBOXES[((seed + i + 9) & 0x1F) + salt] ^ seed;
    }
}

// _sign over the 16 readable bytes from the second one.
static uint16_t v2_sign(const uint8_t *from1, uint8_t tx, uint16_t seed)
{
    uint8_t key[16] = {(uint8_t)seed, (uint8_t)(seed >> 8), tx, 0x0D, 0xBF, 0xE6, 0x42, 0x68,
                       0x41,          0x99,                 0x2D, 0x0F, 0xB0, 0x54, 0xBB, 0x16};
    uint8_t out[16];
    lsb_aes128_encrypt(key, from1, out);
    uint16_t sign = lsb_get_le16(out);
    return sign ? sign : 0xFFFF;
}

static size_t v2_pack(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                      uint8_t *out)
{
    const uint8_t *variant = conf->variant[0] ? conf->variant : def->fl_variant;
    out[0] = variant[0];
    out[1] = variant[1];
    out[2] = variant[2];
    out[3] = conf->tx_count;
    lsb_put_le16(out + 4, def->fl_device);
    lsb_put_le16(out + 6, (uint16_t)conf->id);
    lsb_put_le16(out + 8, (uint16_t)(conf->id >> 16));
    out[10] = conf->index;
    out[11] = cmd->cmd;
    out[12] = 0;
    out[13] = cmd->param;
    out[14] = cmd->arg0;
    out[15] = cmd->arg1;
    out[16] = cmd->arg2;
    lsb_put_le16(out + 17, def->fl_sign ? v2_sign(out + 1, out[3], conf->seed) : 0);
    out[19] = 0;
    lsb_put_le16(out + 20, conf->seed);
    return V2_LEN;
}

// A signed frame is the signing codec's, an unsigned one the other's.
static bool v2_unpack(const lsb_codec_def_t *def, const uint8_t *d, size_t len, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    if (len != V2_LEN || lsb_get_le16(d + 4) != def->fl_device) {
        return false;
    }
    uint16_t seed = lsb_get_le16(d + 20);
    uint16_t sign = lsb_get_le16(d + 17);
    if (def->fl_sign ? (sign == 0 || sign != v2_sign(d + 1, d[3], seed)) : sign != 0) {
        return false;
    }
    memcpy(conf->variant, d, 3);
    conf->tx_count = d[3];
    conf->id = (uint32_t)lsb_get_le16(d + 6) | (uint32_t)lsb_get_le16(d + 8) << 16;
    conf->index = d[10];
    conf->seed = seed;
    cmd->cmd = d[11];
    cmd->param = d[13];
    cmd->arg0 = d[14];
    cmd->arg1 = d[15];
    cmd->arg2 = d[16];
    return true;
}

static size_t v2_encrypt(uint8_t *buf, size_t len)
{
    if (len != V2_LEN) {
        return 0;
    }
    uint16_t seed = lsb_get_le16(buf + len - 2);
    v2_whiten(buf + 2, len - 4, (uint8_t)seed, (buf[1] & 0x3u) << 5);
    lsb_put_le16(buf + len, lsb_crc16_ccitt(buf, len, seed ^ 0xFFFF));
    return len + 2;
}

static size_t v2_decrypt(uint8_t *buf, size_t len)
{
    if (len != V2_LEN + 2) {
        return 0;
    }
    uint16_t seed = lsb_get_le16(buf + len - 4);
    if (lsb_crc16_ccitt(buf, len - 2, seed ^ 0xFFFF) != lsb_get_le16(buf + len - 2)) {
        return 0;
    }
    v2_whiten(buf + 2, len - 6, (uint8_t)seed, (buf[1] & 0x3u) << 5);
    return len - 2;
}

const lsb_frame_ops_t lsb_fanlamp_v2_ops = {v2_pack, v2_encrypt, v2_decrypt, v2_unpack};
