// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lamp advertisement codecs: build the raw advertising data a lamp's phone
// app sends, and recognise it when the app or a remote sends it.
//
// Plain C with no ESP-IDF headers, so it runs in host tests (test/host).
// The encodings are ported from NicoIIT/ha-ble-adv (MIT); the notice is in
// THIRD_PARTY_NOTICES.md.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LSB_ADV_MAX 31  // legacy advertising data, bytes

typedef enum {
    // Encodable: the bridge can pair with these and control lamps.
    LSB_CODEC_LAMPSMART_V3,   // the LampSmart Pro family, which Zhi Guang PRO sends
    LSB_CODEC_LAMPSMART_V2,
    LSB_CODEC_LAMPSMART_V1,
    LSB_CODEC_LAMPSMART_VI1,  // v1 as the iPhone app sends it
    LSB_CODEC_ZHIGUANG_V2,
    LSB_CODEC_ZHIGUANG_V1,
    LSB_CODEC_ZHIGUANG_V0,
    LSB_CODEC_ZHIGUANG2_V2,
    LSB_CODEC_ZHIJIA_V2,
    LSB_CODEC_ZHIJIA_V1,
    LSB_CODEC_ZHIJIA_V0,
    LSB_CODEC_ZHIMEI_V2,
    LSB_CODEC_ZHIMEI_V1,
    // Decode only: recognised when heard, never sent.
    LSB_CODEC_ZHIJIA_REMOTE,
    LSB_CODEC_COUNT,
} lsb_codec_t;

// A codec-level command, as the encodings carry it.
typedef struct {
    uint8_t cmd;
    uint8_t arg0;
    uint8_t arg1;
    uint8_t arg2;
    uint8_t param;  // LampSmart Pro only (ha-ble-adv's param); 0 elsewhere
} lsb_cmd_t;

// What a lamp is paired with, plus the per-sender counters.
typedef struct {
    uint32_t id;        // paired ID; a codec uses only the bits in id_mask
    uint8_t  index;     // group index; 1 for a new pairing
    uint8_t  tx_count;  // used as is by lsb_codec_encode; see lsb_codec_next_tx
    uint16_t seed;      // for codecs that carry one (Zhi Mei v1, LampSmart Pro); 0 means pick one
    // LampSmart Pro v2/v3: the first three bytes of the frame, which differ
    // by app version and phone (ha-ble-adv's codec_params prefix). A first
    // byte of 0 means the codec's default. Filled in by decoding.
    uint8_t  variant[3];
} lsb_conf_t;

typedef struct {
    const char *name;         // stable identifier, stored in settings: "zhiguang_v2"
    const char *family;       // app family for pairing: "lampsmart", "zhiguang", "zhijia", "zhimei"
    uint32_t    id_mask;      // 0xFFFF, 0xFFFFFF, 0xFFF0FF (LampSmart Pro v1) or 0xFFFFFFFF
    bool        encodable;
    uint16_t    interval_ms;  // advertising interval the codec's app uses
    uint16_t    repeat;       // ha-ble-adv's repeat count for this codec
    uint16_t    gap_ms;       // ha-ble-adv's duration: time held before the next command
    bool        app_seed;     // picks its seed as its app does when given none: pass 0
} lsb_codec_info_t;

const lsb_codec_info_t *lsb_codec_info(lsb_codec_t codec);

// LSB_CODEC_COUNT for an unknown name.
lsb_codec_t lsb_codec_from_name(const char *name);

// Advance conf->tx_count the way the codec's app does before each command.
void lsb_codec_next_tx(lsb_codec_t codec, lsb_conf_t *conf);

// The complete advertising data (Flags AD included) for one command.
// Returns its length, or 0 when the codec can't encode.
size_t lsb_codec_encode(lsb_codec_t codec, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                        uint8_t out[LSB_ADV_MAX]);

// Tries every codec on every AD structure of `adv`, whatever its AD type.
// Fills codec, cmd and conf (id, index, tx_count, seed) for the first match.
bool lsb_codec_decode(const uint8_t *adv, size_t len, lsb_codec_t *codec, lsb_cmd_t *cmd,
                      lsb_conf_t *conf);

// ---------------------------------------------------------------- lights

typedef enum {
    LSB_OP_NONE,
    LSB_OP_PAIR,
    LSB_OP_UNPAIR,
    LSB_OP_ON,
    LSB_OP_OFF,
    LSB_OP_BRIGHTNESS,  // value: 0.0 to 1.0
    LSB_OP_CT,          // value: 0.0 warmest to 1.0 coldest
    LSB_OP_COLD_WARM,   // cold and warm: 0.0 to 1.0 each
    LSB_OP_NIGHT,
} lsb_op_t;

typedef struct {
    lsb_op_t op;
    float    value;
    float    cold;
    float    warm;
} lsb_light_t;

// A light operation as this codec's command. False when the codec has no
// such command.
bool lsb_codec_from_light(lsb_codec_t codec, const lsb_light_t *in, lsb_cmd_t *out);

// A heard command as a light operation, to keep the bridge's state in step
// with the app and the remote. False for commands that don't map to one.
bool lsb_codec_to_light(lsb_codec_t codec, const lsb_cmd_t *in, lsb_light_t *out);

// The codecs of one app family, in the order pairing tries them. Returns
// how many were written to out (at most max).
size_t lsb_codec_family(const char *family, lsb_codec_t *out, size_t max);

#ifdef __cplusplus
}
#endif
