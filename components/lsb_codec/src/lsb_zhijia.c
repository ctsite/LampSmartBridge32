// SPDX-License-Identifier: GPL-3.0-or-later
//
// Zhi Jia and Zhi Guang frames (v0, v1, v2) and the Zhi Jia remote's.
// Ported from NicoIIT/ha-ble-adv, codecs/zhijia.py (MIT; notice in
// THIRD_PARTY_NOTICES.md).

#include <string.h>

#include "lsb_codec_priv.h"

#define V0_LEN      8   // readable bytes after the prefix
#define V1_V2_LEN   17
#define V2_PADDING  7   // zeros v2 appends in place of a checksum

static const uint8_t V0_PIVOT[] = {0, 1, 6, 7};
static const uint8_t V1_PIVOT[] = {2, 4, 9, 12, 13, 15};
static const uint8_t V2_PIVOT[] = {3, 7, 11, 12, 13, 15};

// ---------------------------------------------------------------- v0

static size_t v0_pack(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                      uint8_t *out)
{
    (void)def;
    uint8_t id0 = (uint8_t)conf->id;
    uint8_t id1 = (uint8_t)(conf->id >> 8);
    out[0] = id0;
    out[1] = cmd->arg0;
    out[2] = conf->index;
    out[3] = cmd->arg1;
    out[4] = cmd->cmd;
    out[5] = id1;
    out[6] = id0 ^ conf->tx_count;
    out[7] = cmd->arg0 ^ cmd->arg2;
    lsb_pivot(out, V0_LEN, V0_PIVOT, sizeof V0_PIVOT, false);
    return V0_LEN;
}

static size_t v0_encrypt(uint8_t *buf, size_t len)
{
    lsb_put_le16(buf + len, lsb_crc16_x25(buf, len));
    len += 2;
    lsb_whiten(buf, len, 0x7F);
    lsb_whiten(buf, len, 0x37);
    return len;
}

static size_t v0_decrypt(uint8_t *buf, size_t len)
{
    if (len < 2) {
        return 0;
    }
    lsb_whiten(buf, len, 0x37);
    lsb_whiten(buf, len, 0x7F);
    len -= 2;
    return lsb_crc16_x25(buf, len) == lsb_get_le16(buf + len) ? len : 0;
}

static bool v0_unpack(const lsb_codec_def_t *def, const uint8_t *buf, size_t len, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    (void)def;
    if (len != V0_LEN) {
        return false;
    }
    uint8_t d[V0_LEN];
    memcpy(d, buf, V0_LEN);
    lsb_pivot(d, V0_LEN, V0_PIVOT, sizeof V0_PIVOT, false);
    cmd->cmd = d[4];
    cmd->arg0 = d[1];
    cmd->arg1 = d[3];
    cmd->arg2 = d[1] ^ d[7];
    conf->id = (uint32_t)(d[0] | d[5] << 8);
    conf->index = d[2];
    conf->tx_count = d[0] ^ d[6];
    return true;
}

const lsb_frame_ops_t lsb_zhijia_v0_ops = {v0_pack, v0_encrypt, v0_decrypt, v0_unpack};

// ---------------------------------------------------------------- v1, v2, remote

// The layout v1, v2 and the remote share (common_convert_from_enc). Byte 1
// is a check byte the lamp may verify; decoding ignores it, as ha-ble-adv does.
static void v1_v2_layout(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                         uint8_t *o)
{
    const uint8_t *mac = def->mac;
    uint8_t id0 = (uint8_t)conf->id;
    uint8_t id1 = (uint8_t)(conf->id >> 8);
    uint8_t id2 = (uint8_t)(conf->id >> 16);
    o[0] = cmd->arg0;
    o[1] = cmd->cmd ^ cmd->arg0 ^ cmd->arg1 ^ cmd->arg2 ^ id0 ^ id1 ^ id2 ^ conf->tx_count ^
           conf->index ^ mac[0] ^ mac[1] ^ mac[2];
    o[2] = id0;
    o[3] = cmd->arg1;
    o[4] = conf->tx_count;
    o[5] = cmd->arg2;
    o[6] = conf->index;
    o[7] = mac[0];
    o[8] = 0x00;
    o[9] = cmd->cmd;
    o[10] = mac[1];
    o[11] = 0x00;
    o[12] = id1 ^ id0;
    o[13] = mac[2] ^ conf->tx_count;
    o[14] = 0x00;
    o[15] = id2 ^ cmd->cmd;
    o[16] = 0x00;
}

// common_convert_to_enc: the codec's MAC constant must be there, the last
// byte of it masked with tx_count.
static bool v1_v2_read(const lsb_codec_def_t *def, const uint8_t *d, lsb_cmd_t *cmd,
                       lsb_conf_t *conf)
{
    if (d[7] != def->mac[0] || d[10] != def->mac[1] || (d[13] ^ d[4]) != def->mac[2]) {
        return false;
    }
    conf->id = (uint32_t)d[2] | (uint32_t)(d[12] ^ d[2]) << 8 | (uint32_t)(d[15] ^ d[9]) << 16;
    conf->index = d[6];
    conf->tx_count = d[4];
    cmd->cmd = d[9];
    cmd->arg0 = d[0];
    cmd->arg1 = d[3];
    cmd->arg2 = d[5];
    return true;
}

static size_t v1_pack(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                      uint8_t *out)
{
    v1_v2_layout(def, cmd, conf, out);
    out[14] = out[7];
    lsb_pivot(out, V1_V2_LEN, V1_PIVOT, sizeof V1_PIVOT, true);
    return V1_V2_LEN;
}

static size_t v1_encrypt(uint8_t *buf, size_t len)
{
    lsb_put_le16(buf + len, lsb_crc16_x25(buf, len));
    len += 2;
    lsb_whiten(buf, len, 0x37);
    return len;
}

static size_t v1_decrypt(uint8_t *buf, size_t len)
{
    if (len < 2) {
        return 0;
    }
    lsb_whiten(buf, len, 0x37);
    len -= 2;
    return lsb_crc16_x25(buf, len) == lsb_get_le16(buf + len) ? len : 0;
}

static bool v1_unpack(const lsb_codec_def_t *def, const uint8_t *buf, size_t len, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    if (len != V1_V2_LEN) {
        return false;
    }
    uint8_t d[V1_V2_LEN];
    memcpy(d, buf, V1_V2_LEN);
    lsb_pivot(d, V1_V2_LEN, V1_PIVOT, sizeof V1_PIVOT, true);
    return v1_v2_read(def, d, cmd, conf) && d[8] == 0x00 && d[11] == 0x00 && d[7] == d[14];
}

const lsb_frame_ops_t lsb_zhijia_v1_ops = {v1_pack, v1_encrypt, v1_decrypt, v1_unpack};

static size_t v2_pack(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                      uint8_t *out)
{
    v1_v2_layout(def, cmd, conf, out);
    out[1] ^= out[9];
    out[8] = out[2] ^ out[3] ^ out[4] ^ out[7];
    out[14] = out[2] ^ out[3] ^ out[4] ^ out[9];
    lsb_pivot(out, V1_V2_LEN, V2_PIVOT, sizeof V2_PIVOT, true);
    return V1_V2_LEN;
}

// No checksum: zero padding, whitened with the rest, takes its place. The
// last two bytes escape the inner whitening.
static size_t v2_encrypt(uint8_t *buf, size_t len)
{
    memset(buf + len, 0, V2_PADDING);
    len += V2_PADDING;
    lsb_whiten(buf, len - 2, 0xD3);
    lsb_whiten(buf, len, 0x6F);
    return len;
}

static size_t v2_decrypt(uint8_t *buf, size_t len)
{
    if (len < V2_PADDING) {
        return 0;
    }
    lsb_whiten(buf, len, 0x6F);
    lsb_whiten(buf, len - 2, 0xD3);
    len -= V2_PADDING;
    for (size_t i = 0; i < V2_PADDING; i++) {
        if (buf[len + i] != 0x00) {
            return 0;
        }
    }
    return len;
}

static bool v2_unpack(const lsb_codec_def_t *def, const uint8_t *buf, size_t len, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    if (len != V1_V2_LEN) {
        return false;
    }
    uint8_t d[V1_V2_LEN];
    memcpy(d, buf, V1_V2_LEN);
    lsb_pivot(d, V1_V2_LEN, V2_PIVOT, sizeof V2_PIVOT, true);
    return v1_v2_read(def, d, cmd, conf) && (d[2] ^ d[3] ^ d[4] ^ d[7]) == d[8] &&
           d[11] == 0x00 && (d[2] ^ d[3] ^ d[4] ^ d[9]) == d[14];
}

const lsb_frame_ops_t lsb_zhijia_v2_ops = {v2_pack, v2_encrypt, v2_decrypt, v2_unpack};

// The remote sends its bytes in the clear, all XORed with one of them.
// ha-ble-adv's encoder for it uses a pivot its author marks as a guess, so
// it is decoded only.
static size_t remote_decrypt(uint8_t *buf, size_t len)
{
    (void)buf;
    return len;
}

static bool remote_unpack(const lsb_codec_def_t *def, const uint8_t *buf, size_t len,
                          lsb_cmd_t *cmd, lsb_conf_t *conf)
{
    if (len != V1_V2_LEN) {
        return false;
    }
    uint8_t d[V1_V2_LEN];
    for (size_t i = 0; i < V1_V2_LEN; i++) {
        d[i] = buf[i] ^ buf[5];
    }
    return v1_v2_read(def, d, cmd, conf) && d[8] == 0x01 && d[11] == 0x02 && d[2] == d[14];
}

const lsb_frame_ops_t lsb_zhijia_remote_ops = {NULL, NULL, remote_decrypt, remote_unpack};
