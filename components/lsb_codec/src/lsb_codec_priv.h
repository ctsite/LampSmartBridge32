// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the codec sources share: the codec table's entry and the primitives.
// The encodings are ported from NicoIIT/ha-ble-adv (MIT; notice in
// THIRD_PARTY_NOTICES.md).

#pragma once

#include "lsb_codec.h"

// Room for any codec's body (prefix, payload, checksum, padding) while it is
// encrypted or decrypted in place.
#define LSB_BODY_MAX 32

typedef struct lsb_codec_def lsb_codec_def_t;

// One encoding, split as ha-ble-adv's BleAdvCodec splits it. The body is
// what sits between the header and the footer of the AD structure.
typedef struct {
    // convert_from_enc: the readable bytes that follow the prefix. Returns
    // how many were written.
    size_t (*pack)(const lsb_codec_def_t *def, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                   uint8_t *out);
    // encrypt: prefix and readable bytes, in place, to the body. Returns the
    // body's length.
    size_t (*encrypt)(uint8_t *buf, size_t len);
    // decrypt: the body, in place, back to prefix and readable bytes. Returns
    // their length, or 0 when a checksum or padding check fails.
    size_t (*decrypt)(uint8_t *buf, size_t len);
    // convert_to_enc: the readable bytes after the prefix. False when one of
    // the codec's own checks fails.
    bool (*unpack)(const lsb_codec_def_t *def, const uint8_t *buf, size_t len, lsb_cmd_t *cmd,
                   lsb_conf_t *conf);
} lsb_frame_ops_t;

// Which of ha-ble-adv's translator lists a codec uses for its main light.
typedef enum {
    LSB_LIGHTS_ZHIJIA_V0,      // TRANS_V0 in zhijia.py
    LSB_LIGHTS_ZHIJIA_V1_V2,   // TRANS_V1 and TRANS_V2 in zhijia.py
    LSB_LIGHTS_ZHIJIA_REMOTE,  // TRANS_VR1 in zhijia.py
    LSB_LIGHTS_ZHIMEI_V1,      // TRANS_V1 in zhimei.py
    LSB_LIGHTS_ZHIMEI_V2,      // TRANS_V2 in zhimei.py
    LSB_LIGHTS_FANLAMP_V1,     // TRANS_FANLAMP_V1 in fanlamp.py
    LSB_LIGHTS_FANLAMP_V2,     // TRANS_FANLAMP_V2 in fanlamp.py
} lsb_lights_t;

struct lsb_codec_def {
    lsb_codec_info_t       info;
    const lsb_frame_ops_t *ops;
    lsb_lights_t           lights;
    uint8_t                ad_type;   // the AD type the codec's app sends
    uint8_t                ad_flag;   // the Flags AD value sent with it
    uint8_t                body_len;  // ha-ble-adv's _len
    uint8_t                tx_step;   // _tx_step
    uint8_t                tx_max;    // _tx_max
    uint16_t               seed_max;  // _seed_max; 0 when the codec carries no seed
    uint8_t                header_len;
    uint8_t                prefix_len;
    uint8_t                footer_len;
    uint8_t                header[12];  // before the body, sent as is
    uint8_t                prefix[4];   // first bytes of the body, encrypted with it
    uint8_t                footer[10];  // after the body, sent as is
    uint8_t                mac[3];      // Zhi Jia v1/v2 and remote constant
    // LampSmart Pro (FanLampEncoderV1 and V2 in fanlamp.py)
    uint8_t                fl_arg2;     // V1: arg2 of Pair (0x81)
    bool                   fl_sign;     // V2: carries an AES signature (v3)
    uint16_t               fl_device;   // V2: device type (0x0100)
    uint8_t                fl_variant[3];  // V2: default variant bytes
    uint16_t               fixed_seed;     // the seed when the config has none (V2)
};

// NULL for LSB_CODEC_COUNT and anything past it.
const lsb_codec_def_t *lsb_codec_def(lsb_codec_t codec);

extern const lsb_frame_ops_t lsb_zhijia_v0_ops;
extern const lsb_frame_ops_t lsb_zhijia_v1_ops;
extern const lsb_frame_ops_t lsb_zhijia_v2_ops;
extern const lsb_frame_ops_t lsb_zhijia_remote_ops;
extern const lsb_frame_ops_t lsb_zhimei_v1_ops;
extern const lsb_frame_ops_t lsb_zhimei_v2_ops;
extern const lsb_frame_ops_t lsb_fanlamp_v1_ops;
extern const lsb_frame_ops_t lsb_fanlamp_v1aa_ops;
extern const lsb_frame_ops_t lsb_fanlamp_v2_ops;

// ---------------------------------------------------------------- primitives

// ha-ble-adv's whiten(): a 7-bit LFSR keystream XORed over buf. Applying it
// twice with the same seed restores buf.
void lsb_whiten(uint8_t *buf, size_t len, uint8_t seed);

// crc16_le(buf, 0, 0x8408, True, True): reflected, init and final XOR 0xFFFF.
uint16_t lsb_crc16_x25(const uint8_t *buf, size_t len);

// binascii.crc_hqx(buf, init): poly 0x1021, MSB first, no final XOR.
uint16_t lsb_crc16_ccitt(const uint8_t *buf, size_t len, uint16_t init);

// rev_crc16_ccit(buf, 0): crc_hqx over the bit-reversed bytes from 0xFFFF,
// the result inverted and bit-reversed.
uint16_t lsb_crc16_rev_ccitt(const uint8_t *buf, size_t len);

// XORs every byte of buf with the XOR of the bytes at `index`. With an even
// count of indexes the pivot is unchanged by its own XOR, so the same call
// undoes it. `odd` turns an even pivot into its complement first, as Zhi Jia
// v1/v2 do (ha-ble-adv's _pivot_xor).
void lsb_pivot(uint8_t *buf, size_t len, const uint8_t *index, size_t count, bool odd);

// One block of AES-128 encryption (FIPS-197), for LampSmart Pro v3's signature.
void lsb_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);

// Each byte's bits in reverse order (ha-ble-adv's reverse_all).
void lsb_reverse_bits(uint8_t *buf, size_t len);

static inline void lsb_put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static inline uint16_t lsb_get_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}
