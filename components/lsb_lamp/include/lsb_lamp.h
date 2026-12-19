// SPDX-License-Identifier: GPL-3.0-or-later
//
// lsb_lamp: the lamps the bridge controls (docs/http-api.md#lamps).
//
// Keeps the lamp list in settings, sends commands one after another with
// lsb_ble, and keeps each lamp's assumed state: what the bridge last sent,
// or last heard the app or a remote send to it. The lamps never answer, so
// nothing here can tell whether a lamp did what it was told.
//
// Also runs pairing (Pair in every codec of an app family, round after
// round, under a new ID) and the Listen view (what the bridge hears).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lsb_codec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LSB_LAMP_MAX     16
#define LSB_FOLLOW_MAX   4
#define LSB_UID_LEN      12  // "l" and up to 10 digits
#define LSB_NAME_MAX     32  // bytes, UTF-8
#define LSB_TOPIC_MAX    32
#define LSB_CT_MIN_K     1500
#define LSB_CT_MAX_K     9000
#define LSB_TX_MIN_MS    200
#define LSB_TX_MAX_MS    3000
#define LSB_TX_DEFAULT_MS 400

typedef struct {
    lsb_codec_t codec;
    uint32_t    id;
    uint8_t     index;
} lsb_sender_t;

typedef enum {
    LSB_SRC_NONE = 0,  // nothing known since the lamp was added
    LSB_SRC_BRIDGE,
    LSB_SRC_APP,
    LSB_SRC_REMOTE,
} lsb_source_t;

typedef struct {
    bool         on;
    uint8_t      brightness;  // 1..100
    uint16_t     ct_k;
    bool         night;
    lsb_source_t source;
    int64_t      set_ms;      // esp_timer time of the change, in ms
} lsb_lamp_state_t;

typedef struct {
    char             uid[LSB_UID_LEN];
    char             name[LSB_NAME_MAX + 1];
    char             topic[LSB_TOPIC_MAX + 1];
    lsb_codec_t      codec;
    uint32_t         id;
    uint8_t          index;
    uint16_t         ct_min_k;
    uint16_t         ct_max_k;
    uint16_t         tx_ms;
    uint8_t          n_follow;
    lsb_sender_t     follow[LSB_FOLLOW_MAX];
    lsb_lamp_state_t state;
} lsb_lamp_t;

const char *lsb_source_name(lsb_source_t s);  // NULL for none, "bridge", "app", "remote"

// Load the lamps and start Bluetooth and the sending task.
esp_err_t lsb_lamp_start(void);

// Copies. Index order is the order lamps were added.
int lsb_lamp_count(void);
bool lsb_lamp_get(int i, lsb_lamp_t *out);
bool lsb_lamp_find(const char *uid, lsb_lamp_t *out);
bool lsb_lamp_find_topic(const char *topic, lsb_lamp_t *out);
// The lamp a heard sender controls, by its own codec, ID and index or one
// in its follow list. False when none.
bool lsb_lamp_find_sender(const lsb_sender_t *s, char uid[LSB_UID_LEN]);

// Whether a lamp with this codec can be sent op. Brightness and colour
// temperature count when the codec sends them as cold and warm levels.
bool lsb_lamp_can(lsb_codec_t codec, lsb_op_t op);

// ESP_ERR_NO_MEM at the lamp limit, ESP_ERR_INVALID_ARG for a codec that
// can't send. id 0 picks a random one.
esp_err_t lsb_lamp_add(const char *name, lsb_codec_t codec, uint32_t id, uint8_t index, lsb_lamp_t *out);

// Settings changes. Fields left at their "no change" value stay.
typedef struct {
    const char  *name;        // NULL: no change
    bool         set_codec;
    lsb_codec_t  codec;
    bool         set_id;
    uint32_t     id;
    int          index;       // -1: no change
    int          ct_min_k;    // 0: no change
    int          ct_max_k;    // 0: no change
    int          tx_ms;       // 0: no change
    bool         set_follow;
    uint8_t      n_follow;
    lsb_sender_t follow[LSB_FOLLOW_MAX];
} lsb_lamp_edit_t;

// ESP_ERR_NOT_FOUND, ESP_ERR_INVALID_ARG (out of range, or a codec that
// can't send).
esp_err_t lsb_lamp_update(const char *uid, const lsb_lamp_edit_t *edit, lsb_lamp_t *out);
// ESP_ERR_NO_MEM when the follow list is full; adding one already there
// changes nothing.
esp_err_t lsb_lamp_follow(const char *uid, const lsb_sender_t *s, lsb_lamp_t *out);
esp_err_t lsb_lamp_remove(const char *uid);

// A light command. Fields left at their "no change" value stay.
typedef struct {
    int  on;          // -1: no change, 0: off, 1: on, 2: toggle
    int  brightness;  // 0: no change, else 1..100
    int  ct_k;        // 0: no change, else clamped to the lamp's range
    bool night;
} lsb_lamp_cmd_t;

// Queued, and the assumed state changes at once. ESP_ERR_NOT_FOUND,
// ESP_ERR_NOT_SUPPORTED when the codec lacks a command asked for.
esp_err_t lsb_lamp_command(const char *uid, const lsb_lamp_cmd_t *cmd, lsb_lamp_t *out);
esp_err_t lsb_lamp_pair(const char *uid);
esp_err_t lsb_lamp_unpair(const char *uid);
esp_err_t lsb_lamp_blink(const char *uid);  // off, then on 1.5 s later

// ---------------------------------------------------------------- scenes

// A built-in scene: the lamp on at a brightness and a colour temperature.
// The colour temperature is a place in the lamp's own range, not kelvin, so
// a scene suits any range; LampSmart Pro lamps light both channels fully
// only in its middle.
typedef struct {
    const char *id;          // "reading": the web API's name
    const char *name;        // "Reading": MQTT's and Home Assistant's
    uint8_t     brightness;  // 1..100
    uint8_t     ct_pct;      // 0 warmest .. 100 coldest
} lsb_lamp_scene_t;

int                     lsb_lamp_scene_count(void);
const lsb_lamp_scene_t *lsb_lamp_scene_get(int i);  // NULL when out of range
// A scene by id or name (any case), or by number from 1; -1 when none.
int lsb_lamp_scene_find(const char *s);
// The scene's colour temperature on this lamp, in kelvin.
int lsb_lamp_scene_ct_k(const lsb_lamp_t *l, int i);
// The scene the lamp's assumed state is in; -1 when none (or off, or night).
int lsb_lamp_scene_of(const lsb_lamp_t *l);
// Turns the lamp on in scene i, with whatever of brightness and colour
// temperature its codec has. As lsb_lamp_command, plus ESP_ERR_INVALID_ARG
// for a bad scene.
esp_err_t lsb_lamp_scene(const char *uid, int i, lsb_lamp_t *out);

// Something changed: a lamp's state or settings (uid set), or the list
// itself (uid NULL). Called from the lamp tasks: keep it short.
typedef void (*lsb_lamp_listener_t)(const char *uid, void *ctx);
void lsb_lamp_add_listener(lsb_lamp_listener_t cb, void *ctx);

// ---------------------------------------------------------------- pairing

typedef enum {
    LSB_PAIRING_IDLE = 0,
    LSB_PAIRING_SENDING,
    LSB_PAIRING_SENT,
} lsb_pairing_phase_t;

#define LSB_PAIRING_SECONDS 12

typedef struct {
    lsb_pairing_phase_t phase;
    char                family[12];
    uint32_t            id;
    uint8_t             index;
    uint8_t             n_codecs;
    lsb_codec_t         codecs[LSB_CODEC_COUNT];
    int                 remaining_s;
    uint32_t            rounds;
} lsb_pairing_t;

const char *lsb_pairing_phase_name(lsb_pairing_phase_t p);
// family: one of lsb_codec_family's, or "all". ESP_ERR_INVALID_ARG for an
// unknown family, ESP_ERR_INVALID_STATE while one is sending.
esp_err_t lsb_pairing_start(const char *family, lsb_pairing_t *out);
void lsb_pairing_get(lsb_pairing_t *out);
// Blink with one of the pairing's codecs. ESP_ERR_INVALID_STATE without a
// pairing, ESP_ERR_INVALID_ARG for a codec that isn't one of its.
esp_err_t lsb_pairing_test(lsb_codec_t codec);
// Add the lamp with the pairing's ID and end the pairing.
esp_err_t lsb_pairing_finish(lsb_codec_t codec, const char *name, lsb_lamp_t *out);
void lsb_pairing_cancel(void);

// ---------------------------------------------------------------- listening

#define LSB_HEARD_MAX 16
#define LSB_RAW_MAX   20
#define LSB_RAW_MIN_RSSI (-70)

typedef struct {
    lsb_sender_t sender;
    lsb_op_t     last_op;   // LSB_OP_NONE: a command without a light meaning
    uint8_t      cmd;
    uint32_t     count;     // distinct commands heard (repeats of one count once)
    int8_t       rssi;
    int64_t      last_ms;
} lsb_heard_t;

typedef struct {
    uint8_t  addr[6];
    uint8_t  addr_type;
    int8_t   rssi;
    uint32_t count;
    int64_t  last_ms;
    uint8_t  len;
    uint8_t  data[31];
} lsb_raw_t;

esp_err_t lsb_listen_start(int seconds);  // 10..300; clears the last results
void lsb_listen_stop(void);
bool lsb_listen_running(int *remaining_s);
// Newest first. Return how many were written.
int lsb_listen_heard(lsb_heard_t *out, int max);
int lsb_listen_raw(lsb_raw_t *out, int max);

typedef struct {
    uint32_t heard;    // decoded commands, repeats counted once
    uint32_t matched;  // of those, ones that changed a lamp's state
} lsb_lamp_stats_t;
void lsb_lamp_stats(lsb_lamp_stats_t *out);

#ifdef __cplusplus
}
#endif
