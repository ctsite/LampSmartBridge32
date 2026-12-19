// SPDX-License-Identifier: GPL-3.0-or-later
//
// The codec table, and the advertisement framing every codec shares. The
// encodings are ported from NicoIIT/ha-ble-adv, codecs/zhijia.py,
// codecs/zhimei.py and codecs/models.py (MIT; notice in
// THIRD_PARTY_NOTICES.md).

#include <string.h>

#include "lsb_codec_priv.h"

// A byte field and its length, from one list so they can't disagree.
#define BYTES(field, ...) \
    .field = {__VA_ARGS__}, .field##_len = sizeof((const uint8_t[]){__VA_ARGS__})

// The timing is BleAdvCodec's default (interval 30 ms, repeat 9, duration
// 750 ms); none of these codecs overrides it.
#define INFO(name_, family_, id_mask_, encodable_)                                 \
    .info = {.name = name_, .family = family_, .id_mask = id_mask_,                \
             .encodable = encodable_, .interval_ms = 30, .repeat = 9, .gap_ms = 750}

// Every codec here is sent with Flags 0x1A, and counts tx from 0 to 124.
#define FRAMING .ad_flag = 0x1A, .tx_max = 125

#define MAC_ZHIJIA  .mac = {0x19, 0x01, 0x10}
#define MAC_ZHIGUANG .mac = {0x20, 0x03, 0x05}

// LampSmart Pro, as its app sends it (ha-ble-adv's LSCODECS): Flags 0x19,
// AD type 0x03. ha-ble-adv draws one seed from 1 to 0xFFF5 per config; the
// app's frames (ha-ble-adv's tests and a capture of Zhi Guang PRO) carry a new
// 8-bit seed in every V1 frame and a fixed one in V2, so given no seed these
// codecs do the same.
#define LAMPSMART_INFO(name_, id_mask_) \
    .info = {.name = name_, .family = "lampsmart", .id_mask = id_mask_, .encodable = true, \
             .interval_ms = 30, .repeat = 9, .gap_ms = 750, .app_seed = true}
#define LAMPSMART .ad_type = 0x03, .ad_flag = 0x19, .tx_step = 1, .tx_max = 125, \
                  .fl_arg2 = 0x81, .fl_device = 0x0100
#define LAMPSMART_V1 LAMPSMART, .lights = LSB_LIGHTS_FANLAMP_V1, .seed_max = 0xFF
#define LAMPSMART_V2 LAMPSMART, .lights = LSB_LIGHTS_FANLAMP_V2, .seed_max = 0xFFF5, \
                     .fixed_seed = 0x573F, .body_len = 24, BYTES(header, 0xF0, 0x08)
// V2's variant bytes, which differ by app version and phone: 30 80 00 is
// ha-ble-adv's default for lampsmart_pro_v3, and 20 82 00 (its
// lampsmart_pro_v3/s2_1) is what Zhi Guang PRO sends from an iPhone.
#define LAMPSMART_V2_VARIANT .fl_variant = {0x20, 0x82, 0x00}

#define ZHIMEI_FOOTER BYTES(footer, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19)

// In enum order, which is also the order decoding tries them in. Names and
// families are stored in settings; never change them.
static const lsb_codec_def_t CODECS[LSB_CODEC_COUNT] = {
    // The V1 headers end with FanLampEncoderV1's PREFIX, AA 98 43 AF 0B 46 46
    // 46 (55 first for V1aa), bit-reversed and whitened with 0x6F.
    [LSB_CODEC_LAMPSMART_V3] = {
        LAMPSMART_INFO("lampsmart_v3", 0xFFFFFFFF),
        .ops = &lsb_fanlamp_v2_ops, LAMPSMART_V2, .fl_sign = true, LAMPSMART_V2_VARIANT,
    },
    [LSB_CODEC_LAMPSMART_V2] = {
        LAMPSMART_INFO("lampsmart_v2", 0xFFFFFFFF),
        .ops = &lsb_fanlamp_v2_ops, LAMPSMART_V2, .fl_sign = false, .fl_variant = {0x10, 0x80, 0x00},
    },
    [LSB_CODEC_LAMPSMART_V1] = {
        LAMPSMART_INFO("lampsmart_v1", 0xFFF0FF),
        .ops = &lsb_fanlamp_v1_ops, LAMPSMART_V1, .body_len = 16,
        BYTES(header, 0x77, 0xF8, 0xB6, 0x5F, 0x2B, 0x5E, 0x00, 0xFC, 0x31, 0x51),
    },
    [LSB_CODEC_LAMPSMART_VI1] = {
        LAMPSMART_INFO("lampsmart_vi1", 0xFFF0FF),
        .ops = &lsb_fanlamp_v1aa_ops, LAMPSMART_V1, .body_len = 15,
        BYTES(header, 0xF9, 0x08, 0x49, 0x13, 0xF0, 0x69, 0x25, 0x4E, 0x31, 0x51, 0xBA),
    },
    [LSB_CODEC_ZHIGUANG_V2] = {
        INFO("zhiguang_v2", "zhiguang", 0xFFFFFF, true),
        .ops = &lsb_zhijia_v2_ops, .lights = LSB_LIGHTS_ZHIJIA_V1_V2,
        .ad_type = 0xFF, .body_len = 24, .tx_step = 2, FRAMING,
        BYTES(header, 0x22, 0x9D), MAC_ZHIGUANG,
    },
    [LSB_CODEC_ZHIGUANG_V1] = {
        INFO("zhiguang_v1", "zhiguang", 0xFFFFFF, true),
        .ops = &lsb_zhijia_v1_ops, .lights = LSB_LIGHTS_ZHIJIA_V1_V2,
        .ad_type = 0xFF, .body_len = 23, .tx_step = 2, FRAMING,
        BYTES(header, 0xF9, 0x08, 0x49), BYTES(prefix, 0xA0, 0xC0, 0x04, 0x04), MAC_ZHIGUANG,
    },
    [LSB_CODEC_ZHIGUANG_V0] = {
        INFO("zhiguang_v0", "zhiguang", 0xFFFF, true),
        .ops = &lsb_zhijia_v0_ops, .lights = LSB_LIGHTS_ZHIJIA_V0,
        .ad_type = 0xFF, .body_len = 13, .tx_step = 1, FRAMING,
        BYTES(header, 0xF9, 0x08, 0x49), BYTES(prefix, 0x33, 0xAA, 0x55),
    },
    // Zhi Guang 2 is Zhi Mei v2 sent as manufacturer data.
    [LSB_CODEC_ZHIGUANG2_V2] = {
        INFO("zhiguang2_v2", "zhiguang", 0xFFFF, true),
        .ops = &lsb_zhimei_v2_ops, .lights = LSB_LIGHTS_ZHIMEI_V2,
        .ad_type = 0xFF, .body_len = 13, .tx_step = 1, FRAMING,
        BYTES(header, 0xF9, 0x08, 0x49), BYTES(prefix, 0x33, 0xAA, 0x55), ZHIMEI_FOOTER,
    },
    [LSB_CODEC_ZHIJIA_V2] = {
        INFO("zhijia_v2", "zhijia", 0xFFFFFF, true),
        .ops = &lsb_zhijia_v2_ops, .lights = LSB_LIGHTS_ZHIJIA_V1_V2,
        .ad_type = 0xFF, .body_len = 24, .tx_step = 2, FRAMING,
        BYTES(header, 0x22, 0x9D), MAC_ZHIJIA,
    },
    [LSB_CODEC_ZHIJIA_V1] = {
        INFO("zhijia_v1", "zhijia", 0xFFFFFF, true),
        .ops = &lsb_zhijia_v1_ops, .lights = LSB_LIGHTS_ZHIJIA_V1_V2,
        .ad_type = 0xFF, .body_len = 23, .tx_step = 2, FRAMING,
        BYTES(header, 0xF9, 0x08, 0x49), BYTES(prefix, 0x55, 0x08, 0x80, 0x98), MAC_ZHIJIA,
    },
    [LSB_CODEC_ZHIJIA_V0] = {
        INFO("zhijia_v0", "zhijia", 0xFFFF, true),
        .ops = &lsb_zhijia_v0_ops, .lights = LSB_LIGHTS_ZHIJIA_V0,
        .ad_type = 0xFF, .body_len = 13, .tx_step = 1, FRAMING,
        BYTES(header, 0xF9, 0x08, 0x49), BYTES(prefix, 0x08, 0x80, 0x98),
    },
    [LSB_CODEC_ZHIMEI_V2] = {
        INFO("zhimei_v2", "zhimei", 0xFFFF, true),
        .ops = &lsb_zhimei_v2_ops, .lights = LSB_LIGHTS_ZHIMEI_V2,
        .ad_type = 0x03, .body_len = 13, .tx_step = 1, FRAMING,
        BYTES(header, 0xF9, 0x08, 0x49), BYTES(prefix, 0x33, 0xAA, 0x55), ZHIMEI_FOOTER,
    },
    [LSB_CODEC_ZHIMEI_V1] = {
        INFO("zhimei_v1", "zhimei", 0xFFFFFFFF, true),
        .ops = &lsb_zhimei_v1_ops, .lights = LSB_LIGHTS_ZHIMEI_V1,
        .ad_type = 0x03, .body_len = 16, .tx_step = 1, .seed_max = 0xF5, FRAMING,
        BYTES(header, 0x48, 0x46, 0x4B, 0x4A), BYTES(footer, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15),
    },
    // Paired as zhijia_v1 in ha-ble-adv (its match id), though it carries
    // Zhi Guang's MAC constant.
    [LSB_CODEC_ZHIJIA_REMOTE] = {
        INFO("zhijia_vr1", "zhijia", 0xFFFFFF, false),
        .ops = &lsb_zhijia_remote_ops, .lights = LSB_LIGHTS_ZHIJIA_REMOTE,
        .ad_type = 0xFF, .body_len = 17, .tx_step = 2, FRAMING,
        BYTES(header, 0xF0, 0xFF), MAC_ZHIGUANG,
    },
};

const lsb_codec_def_t *lsb_codec_def(lsb_codec_t codec)
{
    return (unsigned)codec < LSB_CODEC_COUNT ? &CODECS[codec] : NULL;
}

const lsb_codec_info_t *lsb_codec_info(lsb_codec_t codec)
{
    const lsb_codec_def_t *def = lsb_codec_def(codec);
    return def ? &def->info : NULL;
}

lsb_codec_t lsb_codec_from_name(const char *name)
{
    for (unsigned c = 0; name && c < LSB_CODEC_COUNT; c++) {
        if (strcmp(CODECS[c].info.name, name) == 0) {
            return (lsb_codec_t)c;
        }
    }
    return LSB_CODEC_COUNT;
}

// Only codecs the bridge can send: the list is the order pairing tries.
size_t lsb_codec_family(const char *family, lsb_codec_t *out, size_t max)
{
    size_t n = 0;
    for (unsigned c = 0; family && out && c < LSB_CODEC_COUNT && n < max; c++) {
        if (CODECS[c].info.encodable && strcmp(CODECS[c].info.family, family) == 0) {
            out[n++] = (lsb_codec_t)c;
        }
    }
    return n;
}

// encode_advs steps tx_count before each command. It also counts app
// restarts when tx_count wraps, which none of these codecs carries.
void lsb_codec_next_tx(lsb_codec_t codec, lsb_conf_t *conf)
{
    const lsb_codec_def_t *def = lsb_codec_def(codec);
    if (def && conf) {
        conf->tx_count = (uint8_t)((conf->tx_count + def->tx_step) % def->tx_max);
    }
}

// ha-ble-adv draws a random seed from 1 to _seed_max the first time a config
// without one is encoded, and keeps it in the config. Here the config is
// read-only and there is no random source, so a missing seed is derived from
// the frame's own fields on every encode: the repeats of one command stay
// identical, and the seed still changes from one command to the next, as the
// app's does. A caller that wants a fixed seed stores one in the config.
static uint16_t pick_seed(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf)
{
    uint32_t h = conf->id;
    h = h * 31u + conf->index;
    h = h * 31u + conf->tx_count;
    h = h * 31u + ((uint32_t)cmd->cmd << 24 | (uint32_t)cmd->arg0 << 16 |
                   (uint32_t)cmd->arg1 << 8 | cmd->arg2);
    h = h * 31u + cmd->param;
    h ^= h >> 16;
    h *= 0x45D9F3Bu;
    h ^= h >> 16;
    return (uint16_t)(1 + h % def->seed_max);
}

size_t lsb_codec_encode(lsb_codec_t codec, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                        uint8_t out[LSB_ADV_MAX])
{
    const lsb_codec_def_t *def = lsb_codec_def(codec);
    if (!def || !def->info.encodable || !cmd || !conf || !out) {
        return 0;
    }

    // encode_advs, without its tx_count step (lsb_codec_next_tx). Python
    // refuses an ID too wide for the codec; here the extra bits are dropped.
    lsb_conf_t c = *conf;
    c.id &= def->info.id_mask;
    if (def->seed_max && c.seed == 0) {
        c.seed = def->fixed_seed ? def->fixed_seed : pick_seed(def, cmd, &c);
    }

    uint8_t body[LSB_BODY_MAX];
    memcpy(body, def->prefix, def->prefix_len);
    size_t len = def->prefix_len + def->ops->pack(def, cmd, &c, body + def->prefix_len);
    len = def->ops->encrypt(body, len);

    // to_raw(): the Flags AD, then the codec's AD structure.
    size_t data_len = def->header_len + len + def->footer_len;
    size_t total = 3 + 2 + data_len;
    if (len != def->body_len || total > LSB_ADV_MAX) {
        return 0;  // a table mistake; the host tests catch it
    }
    uint8_t *p = out;
    *p++ = 0x02;
    *p++ = 0x01;
    *p++ = def->ad_flag;
    *p++ = (uint8_t)(data_len + 1);
    *p++ = def->ad_type;
    memcpy(p, def->header, def->header_len);
    p += def->header_len;
    memcpy(p, body, len);
    p += len;
    memcpy(p, def->footer, def->footer_len);
    return total;
}

// decode_adv, less its AD type check: the caller decides which codecs to try
// on which structure.
static bool decode_data(const lsb_codec_def_t *def, const uint8_t *data, size_t len,
                        lsb_cmd_t *cmd, lsb_conf_t *conf)
{
    if (len != (size_t)def->header_len + def->body_len + def->footer_len ||
        memcmp(data, def->header, def->header_len) != 0 ||
        memcmp(data + len - def->footer_len, def->footer, def->footer_len) != 0) {
        return false;
    }
    uint8_t body[LSB_BODY_MAX];
    memcpy(body, data + def->header_len, def->body_len);
    size_t plain = def->ops->decrypt(body, def->body_len);
    if (plain == 0 || plain < def->prefix_len || memcmp(body, def->prefix, def->prefix_len) != 0) {
        return false;
    }
    *cmd = (lsb_cmd_t){0};
    *conf = (lsb_conf_t){0};
    return def->ops->unpack(def, body + def->prefix_len, plain - def->prefix_len, cmd, conf);
}

// One AD structure, with every codec that is (or isn't) its AD type's.
static bool decode_structure(uint8_t ad_type, const uint8_t *data, size_t len, bool own_type,
                             lsb_codec_t *codec, lsb_cmd_t *cmd, lsb_conf_t *conf)
{
    for (unsigned c = 0; c < LSB_CODEC_COUNT; c++) {
        if ((CODECS[c].ad_type == ad_type) == own_type &&
            decode_data(&CODECS[c], data, len, cmd, conf)) {
            *codec = (lsb_codec_t)c;
            return true;
        }
    }
    return false;
}

bool lsb_codec_decode(const uint8_t *adv, size_t len, lsb_codec_t *codec, lsb_cmd_t *cmd,
                      lsb_conf_t *conf)
{
    if (!adv) {
        return false;
    }
    lsb_codec_t got_codec;
    lsb_cmd_t   got_cmd;
    lsb_conf_t  got_conf;

    // Two rounds. First each structure is tried with the codecs whose app
    // sends that AD type, then with all the others: an iPhone app can't send
    // manufacturer data, so a known encoding may come under another type.
    // The first round settles codecs that differ only by AD type: Zhi Mei v2
    // under 0x03 and Zhi Guang 2 under 0xFF are the same bytes. Under any
    // other type those bytes decode as zhiguang2_v2, first in the table.
    for (int round = 0; round < 2; round++) {
        size_t pos = 0;
        while (pos + 1 < len) {
            size_t part = adv[pos];
            if (part == 0) {
                pos++;  // ha-ble-adv steps over empty structures
                continue;
            }
            if (pos + 1 + part > len) {
                break;
            }
            if (decode_structure(adv[pos + 1], adv + pos + 2, part - 1, round == 0, &got_codec,
                                 &got_cmd, &got_conf)) {
                if (codec) {
                    *codec = got_codec;
                }
                if (cmd) {
                    *cmd = got_cmd;
                }
                if (conf) {
                    *conf = got_conf;
                }
                return true;
            }
            pos += 1 + part;
        }
    }
    return false;
}
