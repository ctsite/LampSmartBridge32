// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host tests for components/lsb_codec. The frames and what they decode to
// are published in NicoIIT/ha-ble-adv's tests, tests/codecs/test_zhijia.py,
// test_zhimei.py and test_fanlamp.py (MIT; notice in THIRD_PARTY_NOTICES.md),
// whose encoding the codecs port.

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "lsb_codec.h"

// ---------------------------------------------------------------- harness

static int  s_checks;
static int  s_failed;
static char s_case[160];  // the case being checked, for failure messages
static char s_note[160];  // a test's one-line summary

static void check(bool ok, const char *what, int line)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("    line %d: %s (%s)\n", line, what, s_case);
    }
}

static void check_eq(long long got, long long want, const char *what, int line)
{
    s_checks++;
    if (got != want) {
        s_failed++;
        printf("    line %d: %s is %lld (0x%llX), expected %lld (0x%llX) (%s)\n", line, what, got,
               got, want, want, s_case);
    }
}

#define CHECK(cond)       check((cond), #cond, __LINE__)
#define CHECK_EQ(a, b)    check_eq((long long)(a), (long long)(b), #a, __LINE__)
#define CASE(...)         snprintf(s_case, sizeof s_case, __VA_ARGS__)
#define NOTE(...)         snprintf(s_note, sizeof s_note, __VA_ARGS__)
#define COUNT_OF(a)       (sizeof(a) / sizeof((a)[0]))

static size_t from_hex(const char *s, uint8_t *out, size_t max)
{
    size_t n = 0;
    int    high = -1;
    for (; *s; s++) {
        int v;
        if (*s >= '0' && *s <= '9') {
            v = *s - '0';
        } else if (*s >= 'A' && *s <= 'F') {
            v = *s - 'A' + 10;
        } else if (*s >= 'a' && *s <= 'f') {
            v = *s - 'a' + 10;
        } else {
            continue;  // the dots between bytes
        }
        if (high < 0) {
            high = v;
        } else if (n < max) {
            out[n++] = (uint8_t)(high << 4 | v);
            high = -1;
        }
    }
    return n;
}

static bool same_cmd(const lsb_cmd_t *a, const lsb_cmd_t *b)
{
    return a->cmd == b->cmd && a->arg0 == b->arg0 && a->arg1 == b->arg1 && a->arg2 == b->arg2 &&
           a->param == b->param;
}

static bool near(float a, float b, float tolerance)
{
    return fabsf(a - b) <= tolerance;
}

static const char *name_of(lsb_codec_t codec)
{
    const lsb_codec_info_t *info = lsb_codec_info(codec);
    return info ? info->name : "?";
}

static bool is_lampsmart(lsb_codec_t codec)
{
    const lsb_codec_info_t *info = lsb_codec_info(codec);
    return info && strcmp(info->family, "lampsmart") == 0;
}

// LampSmart Pro's V1 frames (lampsmart_v1, lampsmart_vi1).
static bool is_lampsmart_v1(lsb_codec_t codec)
{
    return codec == LSB_CODEC_LAMPSMART_V1 || codec == LSB_CODEC_LAMPSMART_VI1;
}

// The Flags AD value the library sends with a codec.
static uint8_t sent_flags(lsb_codec_t codec)
{
    return is_lampsmart(codec) ? 0x19 : 0x1A;
}

// ---------------------------------------------------------------- published frames

// An AD structure's type and data (_TestEncoderBase). ha-ble-adv's test
// names only the codec; the fields are what tools/decode_capture.py reads.
typedef struct {
    lsb_codec_t codec;
    uint8_t     ad_type;
    const char *data;
    lsb_cmd_t   cmd;
    uint32_t    id;
    uint8_t     index;
    uint8_t     tx;
    uint16_t    seed;
} base_frame_t;

static const base_frame_t BASE_FRAMES[] = {
    // TestEncoderZhijia
    {LSB_CODEC_ZHIJIA_V0, 0xFF, "F9.08.49.89.E4.E1.A2.3E.6C.95.0B.58.C9.38.28.07",
     {0xB4, 0, 0, 0, 0}, 0x005324, 3, 1, 0},
    {LSB_CODEC_ZHIJIA_V1, 0xFF, "F9.08.49.13.E1.2B.48.C3.33.4A.85.E5.C5.56.60.96.C4.A0.2C.89.BB.11.76.92.99.AA",
     {0xA2, 0, 0, 0, 0}, 0xE15324, 3, 2, 0},
    {LSB_CODEC_ZHIJIA_V2, 0xFF, "22.9D.AB.CB.5F.CF.2F.FC.F3.5F.52.EC.4D.85.00.6E.87.99.F2.4A.5F.85.F6.9C.A9.19",
     {0xA2, 0, 0, 0, 0}, 0xE15324, 3, 7, 0},
    {LSB_CODEC_ZHIJIA_REMOTE, 0xFF, "F0.FF.CF.5E.EC.CF.CC.CF.30.EF.CE.6A.CC.CD.67.C9.EC.28.C9",
     {0xA5, 0, 0, 0, 0}, 0x428B23, 255, 3, 0},
    {LSB_CODEC_ZHIGUANG_V0, 0xFF, "F9.08.49.B2.CE.2C.91.3F.6D.94.0A.F2.FB.39.25.67",
     {0xB4, 0, 0, 0, 0}, 0x00F816, 3, 0, 0},
    {LSB_CODEC_ZHIGUANG_V1, 0xFF, "F9.08.49.E6.29.AF.D4.17.38.AC.51.33.11.82.8D.42.10.76.F8.C4.78.FC.C8.46.23.8E",
     {0xA2, 0, 0, 0, 0}, 0x8BF816, 3, 0, 0},
    {LSB_CODEC_ZHIGUANG_V2, 0xFF, "22.9D.8D.36.4B.E9.0F.DA.D5.40.79.CA.69.A3.BF.5B.95.D5.D4.4A.5F.85.F6.9C.A9.19",
     {0xA2, 0, 0, 0, 0}, 0x8BF816, 3, 1, 0},
    // TestEncoderZhimei
    {LSB_CODEC_ZHIMEI_V2, 0x03, "F9.08.49.B2.CE.2C.81.3B.6B.90.08.CE.EF.3D.6F.C8.10.11.12.13.14.15.16.17.18.19",
     {0xB2, 0, 0, 0, 0}, 0x0002C0, 1, 4, 0},
    {LSB_CODEC_ZHIGUANG2_V2, 0xFF, "F90849B2CE2C581FB1B42A8F121967FD10111213141516171819",
     {0xB4, 0, 0, 0, 0}, 0x00FFA5, 255, 32, 0},
    // TestEncoderZhimeiWithDupes; the same bytes as the zhimei_v1 PAIR frame below
    {LSB_CODEC_ZHIMEI_V1, 0x03, "48.46.4B.4A.1C.AB.1F.B8.0E.B7.E1.7D.98.82.31.A5.7E.7E.DB.68.10.11.12.13.14.15",
     {0xB4, 0xAA, 0x66, 0x55, 0}, 0x00C002, 4, 31, 0x6E},
    // TestEncoderFanlamp, TestDyn and TestEncoderFanlampDupe: the LampSmart
    // Pro app's frames. ha-ble-adv names them lampsmart_pro_v1, _vi1, _v3/s2,
    // _vi3, _v3/s2_1 and lampsmart_pro_v2 with params [True, [0x31, 0x82, 0]];
    // here every signed V2 frame is lampsmart_v3, its variant decoded.
    {LSB_CODEC_LAMPSMART_V1, 0x03, "77.F8.B6.5F.2B.5E.00.FC.31.51.CC.AF.92.1D.2E.4A.1B.FC.EC.A1.F4.57.3E.64.04.58",
     {0x28, 0, 0, 0, 0}, 0xF950A8, 0, 4, 0x0040},
    {LSB_CODEC_LAMPSMART_V3, 0x03, "F0.08.30.82.36.3C.FD.5A.1B.3E.A5.75.1A.7D.77.0F.91.80.FF.0C.8F.C6.53.2B.8C.CA",
     {0x28, 0, 0, 0, 0}, 0x2CCC5FA8, 0, 21, 0x2B53},
    {LSB_CODEC_LAMPSMART_VI1, 0x03, "F9.08.49.13.F0.69.25.4E.31.51.BA.AE.25.02.99.C1.BA.7C.71.94.84.55.18.CA.EC.4C",
     {0x28, 0, 0, 0, 0}, 0xE250BD, 0, 1, 0x000E},
    {LSB_CODEC_LAMPSMART_V3, 0x03, "F0.08.21.80.0B.B5.DA.CF.F3.B5.A7.A0.3B.E9.1C.FC.27.A9.3A.34.0E.2D.3F.57.B9.81",
     {0x11, 0, 0, 0, 0}, 0x8AA952BD, 0, 47, 0x573F},
    {LSB_CODEC_LAMPSMART_V3, 0x03, "F0.08.20.82.FD.02.93.5C.89.FD.9B.F1.D8.DF.08.52.B2.EA.71.77.D7.69.3F.57.DE.AD",
     {0x28, 0, 0, 0, 0}, 0xB7405727, 0, 238, 0x573F},
    {LSB_CODEC_LAMPSMART_V3, 0x03, "f0.08.31.82.36.6a.fd.5a.67.3f.05.8f.18.74.77.0f.91.7f.00.ca.fb.c6.53.2b.3b.00",
     {0x21, 0, 255, 255, 0}, 0xD66C5ED4, 2, 67, 0x2B53},
    {LSB_CODEC_LAMPSMART_V1, 0x03, "77.F8.B6.5F.2B.5E.00.FC.31.51.9C.FE.D2.DE.6E.34.A9.FC.6B.05.F4.F3.34.89.B2.3D",
     {0x22, 107, 82, 255, 0}, 0x3D5022, 2, 73, 0x0065},
};

// A complete advert (_TestEncoderFull and _TestEncoderFullAll), with the
// command and config ha-ble-adv's test expects, and its light state in this
// library's terms (NONE where to_light has nothing to say).
typedef struct {
    lsb_codec_t codec;
    const char *raw;
    lsb_cmd_t   cmd;
    uint32_t    id;
    uint8_t     index;
    uint8_t     tx;
    uint16_t    seed;
    lsb_light_t light;
} full_frame_t;

static const full_frame_t FULL_FRAMES[] = {
    // TestEncoderZhijiaFull
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.03.4A.85.D7.C5.54.60.96.C4.A0.2C.89.89.11.76.92.9C.7A",
     {0xA2, 0, 0, 0, 0}, 0xE15324, 1, 48, 0x00, {.op = LSB_OP_PAIR}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.BB.27.77.8C.12.41.C9.21.1B.20",
     {0xB4, 0, 0, 0, 0}, 0x005324, 1, 24, 0x00, {.op = LSB_OP_PAIR}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.9D.C9.69.F9.2F.CA.C7.69.52.DA.7B.B3.36.6E.87.AF.C4.4A.5F.85.F6.9C.A9.19",
     {0xA2, 0, 0, 0, 0}, 0xE15324, 1, 49, 0x00, {.op = LSB_OP_PAIR}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.49.4F.BF.2F.AB.1C.11.BF.D6.77.AD.65.E0.EA.78.02.12.4A.5F.85.F6.9C.A9.19",
     {0xD9, 2, 0, 0, 0}, 0xE15324, 1, 99, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.92.0E.5E.A5.5A.68.C9.08.3D.59",
     {0xD5, 0, 0, 0, 0}, 0x005324, 1, 49, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C1.28.4A.85.85.C5.54.60.96.BF.A0.2C.89.DB.11.0D.92.A4.3E",
     {0xD9, 2, 0, 0, 0}, 0xE15324, 1, 98, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.E1.7D.2D.D6.4E.1B.C9.7B.18.BC",
     {0xB2, 0, 0, 0, 0}, 0x005324, 1, 66, 0x00, {.op = LSB_OP_OFF}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.04.4A.85.D4.C5.54.60.96.C0.A0.2C.89.8A.11.72.92.5B.92",
     {0xA6, 0, 0, 0, 0}, 0xE15324, 1, 51, 0x00, {.op = LSB_OP_OFF}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.63.32.97.07.D4.34.39.97.A9.20.85.4D.C8.95.78.55.3A.4A.5F.85.F6.9C.A9.19",
     {0xA6, 0, 0, 0, 0}, 0xE15324, 1, 52, 0x00, {.op = LSB_OP_OFF}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.F1.CC.05.95.28.A6.A9.05.55.B1.17.DF.5A.69.87.C4.A8.4A.5F.85.F6.9C.A9.19",
     {0xA5, 0, 0, 0, 0}, 0xE15324, 3, 90, 0x00, {.op = LSB_OP_ON}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.F6.6A.38.C1.58.0C.C9.6C.81.3E",
     {0xB3, 0, 0, 0, 0}, 0x005324, 3, 85, 0x00, {.op = LSB_OP_ON}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.6F.4A.85.BE.C5.56.60.96.C3.A0.2C.89.E0.11.71.92.AE.3B",
     {0xA5, 0, 0, 0, 0}, 0xE15324, 3, 89, 0x00, {.op = LSB_OP_ON}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.BC.20.70.8B.14.46.C9.26.20.E4",
     {0xB5, 0, 0, 0, 0}, 0x005324, 1, 31, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 0.0f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.02.4A.85.D9.C5.54.60.96.CB.A0.2C.89.87.11.79.92.32.58",
     {0xAD, 0, 0, 0, 0}, 0xE15324, 1, 62, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 0.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.63.39.97.07.DF.34.39.97.A2.2B.85.4D.C8.9E.78.5E.3A.4A.5F.85.F6.9C.A9.19",
     {0xAD, 0, 0, 0, 0}, 0xE15324, 1, 63, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 0.0f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.39.82.4A.85.A3.C5.54.60.96.CB.A0.2C.89.FD.11.79.92.16.8D",
     {0xAD, 250, 0, 0, 0}, 0xE15324, 1, 68, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 1.0f}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.69.F5.A5.5D.C1.93.21.1B.12.FA",
     {0xB5, 0, 3, 232, 0}, 0x005324, 1, 34, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 1.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.E3.C3.ED.7D.DF.4E.43.ED.A2.51.FF.37.B2.9E.78.24.40.4A.5F.85.F6.9C.A9.19",
     {0xAD, 250, 0, 0, 0}, 0xE15324, 1, 69, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 1.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.EF.C5.1B.8B.23.B8.B5.1B.5E.A4.09.C1.44.62.87.D1.B6.4A.5F.85.F6.9C.A9.19",
     {0xAE, 0, 0, 0, 0}, 0xE15324, 1, 79, 0x00, {.op = LSB_OP_CT, .value = 1.0f}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.84.18.48.B3.2E.7E.C9.1E.30.29",
     {0xB7, 0, 0, 0, 0}, 0x005324, 1, 39, 0x00, {.op = LSB_OP_CT, .value = 1.0f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.71.4A.85.A9.C5.54.60.96.C8.A0.2C.89.F7.11.7A.92.44.C8",
     {0xAE, 0, 0, 0, 0}, 0xE15324, 1, 78, 0x00, {.op = LSB_OP_CT, .value = 1.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.0D.3F.03.93.23.A0.AD.03.5E.BC.11.D9.5C.62.87.C9.AE.4A.5F.85.F6.9C.A9.19",
     {0xAE, 250, 0, 0, 0}, 0xE15324, 1, 87, 0x00, {.op = LSB_OP_CT, .value = 0.0f}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.60.FC.AC.54.CA.9A.21.12.F5.A2",
     {0xB7, 0, 3, 232, 0}, 0x005324, 1, 43, 0x00, {.op = LSB_OP_CT, .value = 0.0f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.39.93.4A.85.B1.C5.54.60.96.C8.A0.2C.89.EF.11.7A.92.6B.A9",
     {0xAE, 250, 0, 0, 0}, 0xE15324, 1, 86, 0x00, {.op = LSB_OP_CT, .value = 0.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.FD.BE.09.99.58.AA.A7.09.25.CD.1B.D3.56.19.87.B8.A4.4A.5F.85.F6.9C.A9.19",
     {0xD5, 0, 0, 0, 0}, 0xE15324, 1, 38, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.98.04.54.AF.54.62.C9.02.7D.81",
     {0xD1, 0, 0, 0, 0}, 0x005324, 1, 59, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.61.4A.85.C2.C5.54.60.96.B3.A0.2C.89.9C.11.01.92.2A.FE",
     {0xD5, 0, 0, 0, 0}, 0xE15324, 1, 37, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.F1.BC.05.95.5A.A6.AB.05.27.C3.17.DF.5A.1B.87.B6.A8.4A.5F.85.F6.9C.A9.19",
     {0xD7, 0, 0, 0, 0}, 0xE15324, 1, 40, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.9F.03.53.A8.5A.65.C9.05.9E.A0",
     {0xD8, 0, 0, 0, 0}, 0x005324, 1, 60, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.61.4A.85.C0.C5.54.60.96.B1.A0.2C.89.9E.11.03.92.D9.F4",
     {0xD7, 0, 0, 0, 0}, 0xE15324, 1, 39, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.9D.01.51.AA.5A.67.C9.07.3E.14",
     {0xDA, 0, 0, 0, 0}, 0x005324, 1, 62, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.60.4A.85.CC.C5.54.60.96.BC.A0.2C.89.92.11.0E.92.84.DC",
     {0xDA, 0, 0, 0, 0}, 0xE15324, 1, 43, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.07.4E.F3.63.A8.50.5D.F3.D5.38.E1.29.AC.E9.78.4D.5E.4A.5F.85.F6.9C.A9.19",
     {0xDA, 0, 0, 0, 0}, 0xE15324, 1, 44, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.9C.00.50.AB.58.66.C9.06.18.77",
     {0xD9, 0, 0, 0, 0}, 0x005324, 1, 63, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.FB.B0.0F.9F.56.AC.A1.0F.2B.C5.1D.D5.50.17.87.B0.A2.4A.5F.85.F6.9C.A9.19",
     {0xDB, 0, 0, 0, 0}, 0xE15324, 1, 46, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.67.4A.85.CA.C5.54.60.96.BD.A0.2C.89.94.11.0F.92.D4.A0",
     {0xDB, 0, 0, 0, 0}, 0xE15324, 1, 45, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.71.24.85.15.C2.26.2B.85.BF.24.97.5F.DA.83.78.51.28.4A.5F.85.F6.9C.A9.19",
     {0xB0, 0, 0, 0, 0}, 0xE15324, 1, 48, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.E3.7D.2F.D4.58.19.C9.7B.2A.94",
     {0xA6, 2, 0, 0, 0}, 0x005324, 1, 64, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.0E.4A.85.C8.C5.54.60.96.D6.A0.2C.89.96.11.64.92.BF.64",
     {0xB0, 0, 0, 0, 0}, 0xE15324, 1, 47, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.93.C4.67.F7.22.C4.C9.67.5F.D9.75.BD.38.63.87.AC.CA.4A.5F.85.F6.9C.A9.19",
     {0xAF, 0, 0, 0, 0}, 0xE15324, 1, 50, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.E2.7F.2E.D5.59.18.C9.79.34.48",
     {0xA6, 1, 0, 0, 0}, 0x005324, 1, 65, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.0F.4A.85.D6.C5.54.60.96.C9.A0.2C.89.88.11.7B.92.89.11",
     {0xAF, 0, 0, 0, 0}, 0xE15324, 1, 49, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.E9.A6.1D.8D.45.BE.B6.1D.38.C4.0F.C7.42.04.87.B1.B0.4A.5F.85.F6.9C.A9.19",
     {0xC8, 0, 0, 0, 0}, 0xE15324, 4, 47, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.F1.A3.FF.6F.BA.5C.54.FF.C7.26.ED.25.A0.FB.78.53.52.4A.5F.85.F6.9C.A9.19",
     {0xC8, 250, 0, 0, 0}, 0xE15324, 4, 50, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.A1.EE.AF.7D.FA.43.04.AF.C5.74.BD.75.F0.BB.78.01.02.4A.5F.85.F6.9C.A9.19",
     {0xCA, 250, 66, 79, 0}, 0xE15324, 4, 34, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.49.2D.BD.2D.CE.1E.16.BD.B3.10.AF.67.E2.8F.78.65.10.4A.5F.85.F6.9C.A9.19",
     {0xBC, 0, 0, 0, 0}, 0xE15324, 4, 4, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.B5.D0.41.D1.33.E2.EA.41.4E.EE.53.9B.1E.72.87.9B.EC.4A.5F.85.F6.9C.A9.19",
     {0xBE, 0, 0, 0, 0}, 0xE15324, 4, 5, 0x00, {.op = LSB_OP_NONE}},
    // TestEncoderZhijiaNoReverse
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.FB.7E.35.D5.47.01.C9.78.EE.2A",
     {0xA1, 25, 25, 0, 0}, 0x005324, 3, 88, 0x00, {.op = LSB_OP_NIGHT, .cold = 0.1f, .warm = 0.1f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.DA.6B.4A.9C.B8.C5.56.60.96.C1.A0.2C.89.E6.11.73.92.AF.A2",
     {0xA7, 25, 25, 0, 0}, 0xE15324, 3, 95, 0x00, {.op = LSB_OP_NIGHT, .cold = 0.1f, .warm = 0.1f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.36.28.DB.52.CC.78.77.DB.A8.6D.C9.01.84.8D.78.18.76.4A.5F.85.F6.9C.A9.19",
     {0xA7, 25, 25, 0, 0}, 0xE15324, 3, 96, 0x00, {.op = LSB_OP_NIGHT, .cold = 0.1f, .warm = 0.1f}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.C0.A3.0E.08.79.3A.C9.A5.F1.93",
     {0xA4, 255, 255, 0, 0}, 0x005324, 3, 99, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.2F.C4.21.4B.20.82.8D.21.A7.98.33.FB.7E.61.78.ED.8C.4A.5F.85.F6.9C.A9.19",
     {0xA8, 250, 250, 0, 0}, 0xE15324, 3, 118, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.39.4E.4A.7F.92.C5.56.60.96.CE.A0.2C.89.CC.11.7C.92.A6.1B",
     {0xA8, 250, 250, 0, 0}, 0xE15324, 3, 117, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.DB.3E.2F.45.20.8C.83.2F.A7.96.3D.F5.70.61.78.E3.82.4A.5F.85.F6.9C.A9.19",
     {0xA8, 0, 250, 0, 0}, 0xE15324, 3, 120, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.C7.5B.09.0F.79.3D.C9.5D.8D.9D",
     {0xA3, 0, 255, 0, 0}, 0x005324, 3, 100, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.C3.B6.4A.7F.90.C5.56.60.96.CE.A0.2C.89.CE.11.7C.92.19.FC",
     {0xA8, 0, 250, 0, 0}, 0xE15324, 3, 119, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIJIA_V1, "02.01.1A.1B.FF.F9.08.49.13.E1.2B.48.39.B8.4A.85.9E.C5.56.60.96.CE.A0.2C.89.C0.11.7C.92.ED.77",
     {0xA8, 250, 0, 0, 0}, 0xE15324, 3, 121, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02.01.1A.1B.FF.22.9D.D9.C4.D7.47.DA.74.7B.D7.A7.6E.C5.0D.88.9B.78.1B.7A.4A.5F.85.F6.9C.A9.19",
     {0xA8, 250, 0, 0, 0}, 0xE15324, 3, 122, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}},
    {LSB_CODEC_ZHIJIA_V0, "02.01.1A.11.FF.F9.08.49.89.E4.E1.C6.A5.08.F1.79.3C.C9.A3.5A.B3",
     {0xA2, 255, 0, 0, 0}, 0x005324, 3, 101, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}},
    // TestEncoderZhijiaFullAll
    {LSB_CODEC_ZHIJIA_V2, "02011A1BFF229DB62429CB3CF8F45B33E24981117DEC64F64A5F85F69CA919",
     {0xA8, 25, 0, 0, 0}, 0x123456, 0, 16, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 0.1f, .warm = 0.0f}},
    {LSB_CODEC_ZHIJIA_V2, "02011A1BFF229D55C2D328DA020EA1CC18B37BEB9B139E0C4A5F85F69CA919",
     {0xA8, 0, 25, 0, 0}, 0x123456, 0, 12, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 0.1f}},
    {LSB_CODEC_ZHIJIA_V2, "02011A1BFF229D56DBC92EC61814BBCC02A961F1871384164A5F85F69CA919",
     {0xA8, 25, 5, 0, 0}, 0x123456, 0, 10, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 0.1f, .warm = 0.02f}},
    // TestEncoderZhimeiFull
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.9A.20.75.8B.15.D5.EF.26.C1.35.10.11.12.13.14.15.16.17.18.19",
     {0xB4, 0, 0, 0, 0}, 0x0002C0, 4, 31, 0x00, {.op = LSB_OP_PAIR}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.1C.AB.1F.B8.0E.B7.E1.7D.98.82.31.A5.7E.7E.DB.68.10.11.12.13.14.15",
     {0xB4, 170, 102, 85, 0}, 0x00C002, 4, 31, 0x6E, {.op = LSB_OP_PAIR}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.1C.49.36.B8.0E.B7.E1.6C.98.C8.F3.E6.D5.B1.90.BA.10.11.12.13.14.15",
     {0xA5, 2, 0, 0, 0}, 0x00C002, 4, 32, 0x08, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.A5.1D.4A.B4.3B.EA.EF.1B.94.D2.10.11.12.13.14.15.16.17.18.19",
     {0xA5, 2, 0, 0, 0}, 0x0002C0, 4, 32, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.A7.1D.48.B6.2E.E8.EF.1B.6B.DF.10.11.12.13.14.15.16.17.18.19",
     {0xB2, 0, 0, 0, 0}, 0x0002C0, 4, 34, 0x00, {.op = LSB_OP_OFF}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.1A.1B.03.48.46.4B.4A.69.92.A7.6B.C1.6A.94.CA.43.29.72.51.76.38.CE.1E.10.11.12.13.14.15",
     {0xB2, 0, 0, 0, 0}, 0x00C002, 4, 34, 0xF2, {.op = LSB_OP_OFF}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.9E.A0.B3.3A.8C.35.5F.F8.16.39.41.83.68.40.96.14.10.11.12.13.14.15",
     {0xB3, 0, 0, 0, 0}, 0x00C002, 4, 33, 0xD3, {.op = LSB_OP_ON}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.A4.1E.4B.B5.2C.EB.EF.18.ED.08.10.11.12.13.14.15.16.17.18.19",
     {0xB3, 0, 0, 0, 0}, 0x0002C0, 4, 33, 0x00, {.op = LSB_OP_ON}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.E1.E2.70.F3.C9.F2.1C.B1.CB.06.B2.A0.95.EB.AC.D7.10.11.12.13.14.15",
     {0xB5, 0, 0, 0, 0}, 0x00C002, 4, 35, 0xDA, {.op = LSB_OP_BRIGHTNESS, .value = 0.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.A6.1C.49.B7.28.E9.EF.1A.A1.CE.10.11.12.13.14.15.16.17.18.19",
     {0xB5, 0, 0, 0, 0}, 0x0002C0, 4, 35, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 0.0f}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.9E.09.B8.3A.8C.35.5F.FA.16.21.4E.7B.71.E0.31.45.10.11.12.13.14.15",
     {0xB5, 0, 3, 232, 0}, 0x00C002, 4, 36, 0x4A, {.op = LSB_OP_BRIGHTNESS, .value = 1.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.49.F3.A6.5B.C7.06.07.1D.23.A9.10.11.12.13.14.15.16.17.18.19",
     {0xB5, 0, 3, 232, 0}, 0x0002C0, 4, 36, 0x00, {.op = LSB_OP_BRIGHTNESS, .value = 1.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.48.F2.A7.5A.C4.07.07.1C.BE.D6.10.11.12.13.14.15.16.17.18.19",
     {0xB7, 0, 3, 232, 0}, 0x0002C0, 4, 37, 0x00, {.op = LSB_OP_CT, .value = 1.0f}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.E4.8F.71.F0.C6.EF.19.B2.D0.4D.69.63.51.94.4A.DB.10.11.12.13.14.15",
     {0xB7, 0, 3, 232, 0}, 0x00C002, 4, 37, 0x0A, {.op = LSB_OP_CT, .value = 1.0f}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.99.F8.B3.3B.91.3A.64.F7.13.B2.01.E4.E9.CF.B1.3C.10.11.12.13.14.15",
     {0xB7, 0, 0, 0, 0}, 0x00C002, 4, 38, 0x3C, {.op = LSB_OP_CT, .value = 0.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.A3.19.4C.B2.2F.EC.EF.1F.81.A2.10.11.12.13.14.15.16.17.18.19",
     {0xB7, 0, 0, 0, 0}, 0x0002C0, 4, 38, 0x00, {.op = LSB_OP_CT, .value = 0.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.9B.DE.74.99.6A.D4.EF.D8.7C.AF.10.11.12.13.14.15.16.17.18.19",
     {0xCA, 255, 19, 0, 0}, 0x0002C0, 4, 30, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.51.20.D3.83.59.82.AC.DA.5B.F0.07.95.9E.E1.7F.1D.10.11.12.13.14.15",
     {0xCA, 255, 19, 0, 0}, 0x00C002, 4, 30, 0x0C, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.07.F1.13.D1.23.CC.F6.44.AD.6D.54.3B.32.0C.9F.CA.10.11.12.13.14.15",
     {0xA6, 2, 0, 0, 0}, 0x00C002, 4, 40, 0x8B, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.AD.15.42.BC.30.E2.EF.13.23.D0.10.11.12.13.14.15.16.17.18.19",
     {0xA6, 2, 0, 0, 0}, 0x0002C0, 4, 40, 0x00, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.E4.FC.6F.F0.C6.EF.19.A3.D0.1C.DA.0D.81.DD.3A.2D.10.11.12.13.14.15",
     {0xA6, 1, 0, 0, 0}, 0x00C002, 4, 39, 0xF5, {.op = LSB_OP_NONE}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.A2.19.4D.B3.3F.ED.EF.1F.2C.B5.10.11.12.13.14.15.16.17.18.19",
     {0xA6, 1, 0, 0, 0}, 0x0002C0, 4, 39, 0x00, {.op = LSB_OP_NONE}},
    // TestEncoderZhimeiNoReverse
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.B6.15.5C.BE.2C.F9.EF.13.0B.B9.10.11.12.13.14.15.16.17.18.19",
     {0xA1, 25, 25, 0, 0}, 0x0002C0, 1, 51, 0x00, {.op = LSB_OP_NIGHT, .cold = 0.1f, .warm = 0.1f}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.FF.B0.26.D9.2B.D4.FE.47.B2.9B.0F.F6.FB.AE.DD.F0.10.11.12.13.14.15",
     {0xA1, 25, 25, 0, 0}, 0x00C002, 1, 51, 0x42, {.op = LSB_OP_NIGHT, .cold = 0.1f, .warm = 0.1f}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.7B.ED.8E.5D.AF.58.82.C9.36.B6.AE.3D.E1.0B.65.68.10.11.12.13.14.15",
     {0xA7, 1, 0, 0, 0}, 0x00C002, 1, 47, 0x0B, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.AA.11.40.BB.36.E5.EF.17.6A.9A.10.11.12.13.14.15.16.17.18.19",
     {0xA7, 1, 0, 0, 0}, 0x0002C0, 1, 47, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.B5.0D.5F.A4.29.FA.EF.0B.91.B1.10.11.12.13.14.15.16.17.18.19",
     {0xA7, 2, 0, 0, 0}, 0x0002C0, 1, 48, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.0A.85.38.CE.20.C9.F3.78.A5.CD.BE.E9.D4.D4.EC.38.10.11.12.13.14.15",
     {0xA7, 2, 0, 0, 0}, 0x00C002, 1, 48, 0x22, {.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIMEI_V2, "02.01.19.1B.03.F9.08.49.B2.CE.2C.B4.0D.5E.A5.28.FB.EF.0B.26.79.10.11.12.13.14.15.16.17.18.19",
     {0xA7, 3, 0, 0, 0}, 0x0002C0, 1, 49, 0x00, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 1.0f}},
    {LSB_CODEC_ZHIMEI_V1, "02.01.19.1B.03.48.46.4B.4A.16.FF.2B.C2.14.BD.E7.74.99.AE.FA.FD.EF.AB.7A.6E.10.11.12.13.14.15",
     {0xA7, 3, 0, 0, 0}, 0x00C002, 1, 49, 0xA8, {.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 1.0f}},
    // TestEncoderFanlampRemoteV0: lampsmart_pro_v2 [True, [0x30, 0x82, 0x00]], night
    {LSB_CODEC_LAMPSMART_V3, "0201021B03F0083082367AFD5A553140281A76770F9180FFFCBDC6532BA5A9",
     {0x23, 0, 0, 0, 0}, 0x712950E6, 0, 83, 0x2B53, {.op = LSB_OP_NIGHT, .cold = 0.1f, .warm = 0.1f}},
};

static size_t base_advert(const base_frame_t *f, uint8_t *ad, size_t size)
{
    size_t n = from_hex(f->data, ad + 2, size - 2);
    ad[0] = (uint8_t)(n + 1);
    ad[1] = f->ad_type;
    return n + 2;
}

static void check_decoded(lsb_codec_t want_codec, const lsb_cmd_t *want_cmd, uint32_t id,
                          uint8_t index, uint8_t tx, uint16_t seed, lsb_codec_t codec,
                          const lsb_cmd_t *cmd, const lsb_conf_t *conf)
{
    CHECK_EQ(codec, want_codec);
    CHECK(same_cmd(cmd, want_cmd));
    CHECK_EQ(conf->id, id);
    CHECK_EQ(conf->index, index);
    CHECK_EQ(conf->tx_count, tx);
    CHECK_EQ(conf->seed, seed);
}

static void test_decode_published(void)
{
    uint8_t ad[64];
    for (size_t i = 0; i < COUNT_OF(BASE_FRAMES); i++) {
        const base_frame_t *f = &BASE_FRAMES[i];
        CASE("base frame %zu, %s", i, name_of(f->codec));
        size_t      len = base_advert(f, ad, sizeof ad);
        lsb_codec_t codec = LSB_CODEC_COUNT;
        lsb_cmd_t   cmd = {0};
        lsb_conf_t  conf = {0};
        CHECK(lsb_codec_decode(ad, len, &codec, &cmd, &conf));
        check_decoded(f->codec, &f->cmd, f->id, f->index, f->tx, f->seed, codec, &cmd, &conf);
    }
    for (size_t i = 0; i < COUNT_OF(FULL_FRAMES); i++) {
        const full_frame_t *f = &FULL_FRAMES[i];
        CASE("full frame %zu, %s", i, name_of(f->codec));
        size_t      len = from_hex(f->raw, ad, sizeof ad);
        lsb_codec_t codec = LSB_CODEC_COUNT;
        lsb_cmd_t   cmd = {0};
        lsb_conf_t  conf = {0};
        CHECK(lsb_codec_decode(ad, len, &codec, &cmd, &conf));
        check_decoded(f->codec, &f->cmd, f->id, f->index, f->tx, f->seed, codec, &cmd, &conf);
    }
    NOTE("%zu AD structures, %zu complete adverts", COUNT_OF(BASE_FRAMES), COUNT_OF(FULL_FRAMES));
}

static void test_reencode_published(void)
{
    uint8_t ad[64];
    uint8_t out[LSB_ADV_MAX];
    size_t  decode_only = 0;
    size_t  other_flags = 0;
    for (size_t i = 0; i < COUNT_OF(BASE_FRAMES); i++) {
        const base_frame_t *f = &BASE_FRAMES[i];
        CASE("base frame %zu, %s", i, name_of(f->codec));
        size_t      len = base_advert(f, ad, sizeof ad);
        lsb_codec_t codec;
        lsb_cmd_t   cmd;
        lsb_conf_t  conf;
        if (!lsb_codec_decode(ad, len, &codec, &cmd, &conf)) {
            CHECK(!"decodes");
            continue;
        }
        size_t n = lsb_codec_encode(codec, &cmd, &conf, out);
        if (!lsb_codec_info(codec)->encodable) {
            CHECK_EQ(n, 0);
            decode_only++;
            continue;
        }
        // Flags AD, then the published AD structure.
        CHECK_EQ(n, 3 + len);
        CHECK(n == 3 + len && memcmp(out, "\x02\x01", 2) == 0 && out[2] == sent_flags(codec) &&
              memcmp(out + 3, ad, len) == 0);
    }
    for (size_t i = 0; i < COUNT_OF(FULL_FRAMES); i++) {
        const full_frame_t *f = &FULL_FRAMES[i];
        CASE("full frame %zu, %s", i, name_of(f->codec));
        size_t      len = from_hex(f->raw, ad, sizeof ad);
        lsb_codec_t codec;
        lsb_cmd_t   cmd;
        lsb_conf_t  conf;
        if (!lsb_codec_decode(ad, len, &codec, &cmd, &conf)) {
            CHECK(!"decodes");
            continue;
        }
        size_t n = lsb_codec_encode(codec, &cmd, &conf, out);
        CHECK_EQ(n, len);
        if (n != len) {
            continue;
        }
        // Most Zhi Mei frames were captured with Flags 0x19; ha-ble-adv sends
        // 0x1A for every Zhi codec (its test compares the AD type and data
        // only), and 0x19 for LampSmart Pro, and so does this library.
        if (ad[2] != out[2]) {
            other_flags++;
            CHECK_EQ(out[2], sent_flags(codec));
            CHECK(memcmp(out, ad, 2) == 0 && memcmp(out + 3, ad + 3, len - 3) == 0);
        } else {
            CHECK(memcmp(out, ad, len) == 0);
        }
    }
    NOTE("byte for byte; %zu decode-only skipped; %zu published with other Flags", decode_only,
         other_flags);
}

// ---------------------------------------------------------------- lights

static void check_light(const lsb_light_t *got, const lsb_light_t *want, float tolerance)
{
    CHECK_EQ(got->op, want->op);
    switch (want->op) {
    case LSB_OP_BRIGHTNESS:
    case LSB_OP_CT:
        CHECK(near(got->value, want->value, tolerance));
        break;
    case LSB_OP_COLD_WARM:
    case LSB_OP_NIGHT:
        CHECK(near(got->cold, want->cold, tolerance) && near(got->warm, want->warm, tolerance));
        break;
    default:
        break;
    }
}

// What ha-ble-adv's tests expect the published frames to mean.
static void test_light_published(void)
{
    size_t mapped = 0;
    for (size_t i = 0; i < COUNT_OF(FULL_FRAMES); i++) {
        const full_frame_t *f = &FULL_FRAMES[i];
        CASE("full frame %zu, %s, cmd %02X", i, name_of(f->codec), f->cmd.cmd);
        lsb_light_t light;
        bool        ok = lsb_codec_to_light(f->codec, &f->cmd, &light);
        CHECK_EQ(ok, f->light.op != LSB_OP_NONE);
        check_light(&light, &f->light, 1e-6f);
        mapped += ok;
    }
    NOTE("%zu of %zu published commands are light operations", mapped, COUNT_OF(FULL_FRAMES));
}

typedef struct {
    lsb_light_t light;
    bool        ok;
    lsb_cmd_t   cmd;
} light_case_t;

// ha-ble-adv's command bytes. The colour temperature cases are the published
// COLD and WARM frames: 0.0 here is warmest.
static const light_case_t ZHIJIA_V0_LIGHTS[] = {
    {{.op = LSB_OP_PAIR}, true, {0xB4, 0, 0, 0, 0}},
    {{.op = LSB_OP_UNPAIR}, true, {0xB0, 0, 0, 0, 0}},
    {{.op = LSB_OP_ON}, true, {0xB3, 0, 0, 0, 0}},
    {{.op = LSB_OP_OFF}, true, {0xB2, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 1.0f}, true, {0xB5, 0, 3, 232, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 0.0f}, true, {0xB5, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 0.3f}, true, {0xB5, 0, 1, 44, 0}},
    {{.op = LSB_OP_CT, .value = 0.0f}, true, {0xB7, 0, 3, 232, 0}},
    {{.op = LSB_OP_CT, .value = 1.0f}, true, {0xB7, 0, 0, 0, 0}},
    {{.op = LSB_OP_CT, .value = 0.2f}, true, {0xB7, 0, 3, 32, 0}},
    {{.op = LSB_OP_NIGHT}, true, {0xA1, 25, 25, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}, false, {0}},
    {{.op = LSB_OP_NONE}, false, {0}},
};

static const light_case_t ZHIJIA_V1_V2_LIGHTS[] = {
    {{.op = LSB_OP_PAIR}, true, {0xA2, 0, 0, 0, 0}},
    {{.op = LSB_OP_UNPAIR}, true, {0xA3, 0, 0, 0, 0}},
    {{.op = LSB_OP_ON}, true, {0xA5, 0, 0, 0, 0}},
    {{.op = LSB_OP_OFF}, true, {0xA6, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 1.0f}, true, {0xAD, 250, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 0.0f}, true, {0xAD, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 0.7f}, true, {0xAD, 175, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 1.5f}, true, {0xAD, 250, 0, 0, 0}},
    {{.op = LSB_OP_CT, .value = 0.0f}, true, {0xAE, 250, 0, 0, 0}},
    {{.op = LSB_OP_CT, .value = 1.0f}, true, {0xAE, 0, 0, 0, 0}},
    {{.op = LSB_OP_CT, .value = 0.3f}, true, {0xAE, 175, 0, 0, 0}},
    {{.op = LSB_OP_NIGHT}, true, {0xA7, 25, 25, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}, true, {0xA8, 250, 0, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 0.1f, .warm = 0.02f}, true, {0xA8, 25, 5, 0, 0}},
    {{.op = LSB_OP_NONE}, false, {0}},
};

static const light_case_t ZHIMEI_V1_LIGHTS[] = {
    {{.op = LSB_OP_PAIR}, true, {0xB4, 0xAA, 0x66, 0x55, 0}},
    {{.op = LSB_OP_UNPAIR}, true, {0xB0, 0, 0, 0, 0}},
    {{.op = LSB_OP_ON}, true, {0xB3, 0, 0, 0, 0}},
    {{.op = LSB_OP_OFF}, true, {0xB2, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 1.0f}, true, {0xB5, 0, 3, 232, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 0.3f}, true, {0xB5, 0, 1, 44, 0}},
    {{.op = LSB_OP_CT, .value = 1.0f}, true, {0xB7, 0, 3, 232, 0}},
    {{.op = LSB_OP_CT, .value = 0.0f}, true, {0xB7, 0, 0, 0, 0}},
    {{.op = LSB_OP_CT, .value = 0.8f}, true, {0xB7, 0, 3, 32, 0}},
    {{.op = LSB_OP_NIGHT}, true, {0xA1, 25, 25, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}, false, {0}},
    {{.op = LSB_OP_NONE}, false, {0}},
};

static const light_case_t ZHIMEI_V2_LIGHTS[] = {
    {{.op = LSB_OP_PAIR}, true, {0xB4, 0, 0, 0, 0}},
    {{.op = LSB_OP_UNPAIR}, true, {0xB0, 0, 0, 0, 0}},
    {{.op = LSB_OP_ON}, true, {0xB3, 0, 0, 0, 0}},
    {{.op = LSB_OP_OFF}, true, {0xB2, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 1.0f}, true, {0xB5, 0, 3, 232, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 0.3f}, true, {0xB5, 0, 1, 44, 0}},
    {{.op = LSB_OP_CT, .value = 1.0f}, true, {0xB7, 0, 3, 232, 0}},
    {{.op = LSB_OP_CT, .value = 0.0f}, true, {0xB7, 0, 0, 0, 0}},
    {{.op = LSB_OP_CT, .value = 0.8f}, true, {0xB7, 0, 3, 32, 0}},
    {{.op = LSB_OP_NIGHT}, true, {0xA1, 25, 25, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}, false, {0}},
    {{.op = LSB_OP_NONE}, false, {0}},
};

// No brightness or colour temperature: cold and warm levels out of 255.
static const light_case_t LAMPSMART_V1_LIGHTS[] = {
    {{.op = LSB_OP_PAIR}, true, {0x28, 0, 0, 0, 0}},
    {{.op = LSB_OP_UNPAIR}, true, {0x45, 0, 0, 0, 0}},
    {{.op = LSB_OP_ON}, true, {0x10, 0, 0, 0, 0}},
    {{.op = LSB_OP_OFF}, true, {0x11, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 1.0f}, false, {0}},
    {{.op = LSB_OP_CT, .value = 1.0f}, false, {0}},
    {{.op = LSB_OP_NIGHT}, true, {0x23, 0, 0, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 1.0f}, true, {0x21, 0, 255, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}, true, {0x21, 255, 0, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 0.1f, .warm = 0.7f}, true, {0x21, 25, 178, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 1.5f, .warm = -1.0f}, true, {0x21, 255, 0, 0, 0}},
    {{.op = LSB_OP_NONE}, false, {0}},
};

static const light_case_t LAMPSMART_V2_LIGHTS[] = {
    {{.op = LSB_OP_PAIR}, true, {0x28, 0, 0, 0, 0}},
    {{.op = LSB_OP_UNPAIR}, true, {0x45, 0, 0, 0, 0}},
    {{.op = LSB_OP_ON}, true, {0x10, 0, 0, 0, 0}},
    {{.op = LSB_OP_OFF}, true, {0x11, 0, 0, 0, 0}},
    {{.op = LSB_OP_BRIGHTNESS, .value = 1.0f}, false, {0}},
    {{.op = LSB_OP_CT, .value = 1.0f}, false, {0}},
    {{.op = LSB_OP_NIGHT}, true, {0x23, 0, 0, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 0.0f, .warm = 1.0f}, true, {0x21, 0, 0, 255, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 1.0f, .warm = 0.0f}, true, {0x21, 0, 255, 0, 0}},
    {{.op = LSB_OP_COLD_WARM, .cold = 0.1f, .warm = 0.7f}, true, {0x21, 0, 25, 178, 0}},
    {{.op = LSB_OP_NONE}, false, {0}},
};

typedef struct {
    lsb_codec_t         codec;
    const light_case_t *cases;
    size_t              count;
    unsigned            full;   // the scale of brightness and colour temperature
    unsigned            cw_at;  // cold level in arg0 (warm in arg1), or in arg1 (warm in arg2)
} light_codec_t;

#define LIGHTS(codec, cases, full) {codec, cases, COUNT_OF(cases), full, 0}
#define LEVELS(codec, cases, cw_at) {codec, cases, COUNT_OF(cases), 255, cw_at}

static const light_codec_t LIGHT_CODECS[] = {
    LIGHTS(LSB_CODEC_ZHIGUANG_V2, ZHIJIA_V1_V2_LIGHTS, 250),
    LIGHTS(LSB_CODEC_ZHIGUANG_V1, ZHIJIA_V1_V2_LIGHTS, 250),
    LIGHTS(LSB_CODEC_ZHIGUANG_V0, ZHIJIA_V0_LIGHTS, 1000),
    LIGHTS(LSB_CODEC_ZHIGUANG2_V2, ZHIMEI_V2_LIGHTS, 1000),
    LIGHTS(LSB_CODEC_ZHIJIA_V2, ZHIJIA_V1_V2_LIGHTS, 250),
    LIGHTS(LSB_CODEC_ZHIJIA_V1, ZHIJIA_V1_V2_LIGHTS, 250),
    LIGHTS(LSB_CODEC_ZHIJIA_V0, ZHIJIA_V0_LIGHTS, 1000),
    LIGHTS(LSB_CODEC_ZHIMEI_V2, ZHIMEI_V2_LIGHTS, 1000),
    LIGHTS(LSB_CODEC_ZHIMEI_V1, ZHIMEI_V1_LIGHTS, 1000),
    LEVELS(LSB_CODEC_LAMPSMART_V3, LAMPSMART_V2_LIGHTS, 1),
    LEVELS(LSB_CODEC_LAMPSMART_V2, LAMPSMART_V2_LIGHTS, 1),
    LEVELS(LSB_CODEC_LAMPSMART_V1, LAMPSMART_V1_LIGHTS, 0),
    LEVELS(LSB_CODEC_LAMPSMART_VI1, LAMPSMART_V1_LIGHTS, 0),
};

static void test_light_commands(void)
{
    bool covered[LSB_CODEC_COUNT] = {false};
    for (size_t i = 0; i < COUNT_OF(LIGHT_CODECS); i++) {
        const light_codec_t *lc = &LIGHT_CODECS[i];
        covered[lc->codec] = true;
        for (size_t j = 0; j < lc->count; j++) {
            const light_case_t *c = &lc->cases[j];
            CASE("%s, light case %zu (op %d)", name_of(lc->codec), j, (int)c->light.op);
            lsb_cmd_t cmd;
            bool      ok = lsb_codec_from_light(lc->codec, &c->light, &cmd);
            CHECK_EQ(ok, c->ok);
            if (ok && c->ok) {
                CHECK(same_cmd(&cmd, &c->cmd));
                // Back as sent: clamped, and night as both channels at 10%.
                lsb_light_t want = c->light;
                want.value = fminf(want.value, 1.0f);
                want.cold = fmaxf(fminf(want.cold, 1.0f), 0.0f);
                want.warm = fmaxf(fminf(want.warm, 1.0f), 0.0f);
                if (want.op == LSB_OP_NIGHT) {
                    want.cold = want.warm = 0.1f;
                }
                lsb_light_t back;
                CHECK(lsb_codec_to_light(lc->codec, &cmd, &back));
                check_light(&back, &want, 1.0f / lc->full + 1e-6f);
            }
        }
    }
    for (int c = 0; c < LSB_CODEC_COUNT; c++) {
        CASE("%s", name_of((lsb_codec_t)c));
        CHECK_EQ(covered[c], lsb_codec_info((lsb_codec_t)c)->encodable);
    }

    // The remote is only heard.
    lsb_light_t on = {LSB_OP_ON, 0, 0, 0};
    lsb_cmd_t   cmd;
    CASE("zhijia_vr1");
    CHECK(!lsb_codec_from_light(LSB_CODEC_ZHIJIA_REMOTE, &on, &cmd));
    NOTE("%zu codecs", COUNT_OF(LIGHT_CODECS));
}

// Every value the lamp can be sent survives to_light and back, so the
// bridge's state never drifts by a step.
static void test_light_steps(void)
{
    size_t steps = 0;
    for (size_t i = 0; i < COUNT_OF(LIGHT_CODECS); i++) {
        const light_codec_t *lc = &LIGHT_CODECS[i];
        lsb_light_t          probe = {LSB_OP_BRIGHTNESS, 1.0f, 1.0f, 0.0f};
        lsb_cmd_t            br_cmd = {0}, ct_cmd = {0}, cw_cmd = {0};
        bool                 has_br = lsb_codec_from_light(lc->codec, &probe, &br_cmd);
        probe.op = LSB_OP_CT;
        bool has_ct = lsb_codec_from_light(lc->codec, &probe, &ct_cmd);
        probe.op = LSB_OP_COLD_WARM;
        bool has_cw = lsb_codec_from_light(lc->codec, &probe, &cw_cmd);
        CASE("%s", name_of(lc->codec));
        CHECK(has_br == has_ct && (has_br || has_cw));

        for (unsigned v = 0; v <= lc->full; v++) {
            lsb_cmd_t sent[3] = {{br_cmd.cmd, 0, 0, 0, 0}, {ct_cmd.cmd, 0, 0, 0, 0},
                                 {cw_cmd.cmd, 0, 0, 0, 0}};
            for (int k = 0; k < 2; k++) {
                if (lc->full == 250) {
                    sent[k].arg0 = (uint8_t)v;
                } else {
                    sent[k].arg1 = (uint8_t)(v / 256);
                    sent[k].arg2 = (uint8_t)(v % 256);
                }
            }
            uint8_t *levels = lc->cw_at ? &sent[2].arg1 : &sent[2].arg0;
            levels[0] = (uint8_t)v;
            levels[1] = (uint8_t)(lc->full - v);
            for (int k = has_br ? 0 : 2; k < (has_cw ? 3 : 2); k++) {
                CASE("%s, cmd %02X, step %u", name_of(lc->codec), sent[k].cmd, v);
                lsb_light_t light;
                lsb_cmd_t   again;
                CHECK(lsb_codec_to_light(lc->codec, &sent[k], &light));
                CHECK(lsb_codec_from_light(lc->codec, &light, &again));
                CHECK(same_cmd(&again, &sent[k]));
                steps++;
            }
        }

        // And light values land within a step of where they started.
        for (int k = 0; k <= 100; k++) {
            float       x = (float)k / 100.0f;
            lsb_light_t ops[3] = {{LSB_OP_BRIGHTNESS, x, 0, 0}, {LSB_OP_CT, x, 0, 0},
                                  {LSB_OP_COLD_WARM, 0, x, 1.0f - x}};
            for (int j = has_br ? 0 : 2; j < (has_cw ? 3 : 2); j++) {
                CASE("%s, op %d, value %.2f", name_of(lc->codec), (int)ops[j].op, (double)x);
                lsb_cmd_t   cmd;
                lsb_light_t back;
                CHECK(lsb_codec_from_light(lc->codec, &ops[j], &cmd));
                CHECK(lsb_codec_to_light(lc->codec, &cmd, &back));
                check_light(&back, &ops[j], 1.0f / lc->full + 1e-6f);
            }
        }
    }
    NOTE("%zu command steps, 101 values per control", steps);
}

// ---------------------------------------------------------------- encode and decode

// What a codec carries of a command and a config, as decoding gives it back.
static void carried(lsb_codec_t codec, const lsb_cmd_t *cmd, const lsb_conf_t *conf,
                    lsb_cmd_t *want_cmd, lsb_conf_t *want_conf)
{
    const lsb_codec_info_t *info = lsb_codec_info(codec);
    *want_cmd = *cmd;
    *want_conf = *conf;
    want_conf->id &= info->id_mask;
    if (!is_lampsmart(codec)) {
        want_cmd->param = 0;
    }
    if (codec == LSB_CODEC_ZHIMEI_V1) {
        want_conf->seed &= 0xFF;
    } else if (!is_lampsmart(codec)) {
        want_conf->seed = 0;
    }
    if (is_lampsmart_v1(codec)) {
        // Four bits of index; arg2 only in RGB; Pair's arguments are the ID's.
        want_conf->index &= 0x0F;
        if (cmd->cmd == 0x28) {
            want_cmd->arg0 = want_cmd->arg1 = 0;
        }
        if (cmd->cmd != 0x22) {
            want_cmd->arg2 = 0;
        }
    }
}

static void test_encode_decode(void)
{
    static const lsb_conf_t confs[] = {
        {0x00000000, 0, 0, 0, {0}},
        {0x00000001, 1, 1, 0, {0}},
        {0x00123456, 1, 124, 0, {0}},
        {0x00E15324, 3, 98, 0x6E, {0}},
        {0xA5C3E1F0, 7, 63, 0xF5, {0}},
        {0xFFFFFFFF, 255, 255, 0x01, {0}},
        {0x01234567, 2, 9, 0xBEEF, {0x31, 0x81, 0x00}},
    };
    static const lsb_cmd_t cmds[] = {
        {0xA2, 0, 0, 0, 0},       {0xB4, 0, 0, 0, 0},       {0xB4, 0xAA, 0x66, 0x55, 0},
        {0xA5, 0, 0, 0, 0},       {0xAD, 250, 0, 0, 0},     {0xB5, 0, 3, 232, 0},
        {0xA8, 25, 5, 0, 0},      {0xCA, 250, 66, 79, 0},   {0x00, 0, 0, 0, 0},
        {0xFF, 0xFF, 0xFF, 0xFF, 0}, {0x21, 0, 255, 0, 0x40}, {0x22, 1, 2, 3, 0},
        {0x28, 0, 0, 0, 0},       {0x10, 0, 0, 0, 0x01},
    };
    size_t frames = 0;
    for (int c = 0; c < LSB_CODEC_COUNT; c++) {
        lsb_codec_t             codec = (lsb_codec_t)c;
        const lsb_codec_info_t *info = lsb_codec_info(codec);
        if (!info->encodable) {
            continue;
        }
        bool has_seed = codec == LSB_CODEC_ZHIMEI_V1 || is_lampsmart(codec);
        bool v2 = codec == LSB_CODEC_LAMPSMART_V3 || codec == LSB_CODEC_LAMPSMART_V2;
        for (size_t i = 0; i < COUNT_OF(confs); i++) {
            for (size_t j = 0; j < COUNT_OF(cmds); j++) {
                CASE("%s, conf %zu, cmd %02X", info->name, i, cmds[j].cmd);
                uint8_t out[LSB_ADV_MAX], again[LSB_ADV_MAX];
                size_t  n = lsb_codec_encode(codec, &cmds[j], &confs[i], out);
                CHECK(n > 0 && n <= LSB_ADV_MAX);
                CHECK(lsb_codec_encode(codec, &cmds[j], &confs[i], again) == n &&
                      memcmp(out, again, n) == 0);
                CHECK_EQ(out[2], sent_flags(codec));

                lsb_cmd_t  want_cmd;
                lsb_conf_t want;
                carried(codec, &cmds[j], &confs[i], &want_cmd, &want);
                lsb_codec_t got_codec = LSB_CODEC_COUNT;
                lsb_cmd_t   cmd = {0};
                lsb_conf_t  conf = {0};
                CHECK(lsb_codec_decode(out, n, &got_codec, &cmd, &conf));
                CHECK_EQ(got_codec, codec);
                CHECK(same_cmd(&cmd, &want_cmd));
                CHECK_EQ(conf.id, want.id);
                CHECK_EQ(conf.index, want.index);
                CHECK_EQ(conf.tx_count, want.tx_count);
                if (!has_seed) {
                    CHECK_EQ(conf.seed, 0);
                } else if (confs[i].seed) {
                    CHECK_EQ(conf.seed, want.seed);
                } else if (codec == LSB_CODEC_ZHIMEI_V1) {
                    CHECK(conf.seed >= 1 && conf.seed <= 0xF5);
                } else if (v2) {
                    CHECK_EQ(conf.seed, 0x573F);  // the app's
                } else {
                    CHECK(conf.seed >= 1 && conf.seed <= 0xFF);  // the app's are 8 bits
                }
                if (v2 && confs[i].variant[0]) {
                    CHECK(memcmp(conf.variant, confs[i].variant, 3) == 0);
                } else if (v2) {
                    static const uint8_t v3[3] = {0x20, 0x82, 0x00}, v2_default[3] = {0x10, 0x80, 0x00};
                    CHECK(memcmp(conf.variant, codec == LSB_CODEC_LAMPSMART_V3 ? v3 : v2_default, 3) == 0);
                } else {
                    CHECK(!conf.variant[0] && !conf.variant[1] && !conf.variant[2]);
                }
                frames++;
            }
        }
    }

    // Nothing to send with: the remote, an unknown codec, missing arguments.
    uint8_t    out[LSB_ADV_MAX];
    lsb_cmd_t  on = {0xA5, 0, 0, 0, 0};
    lsb_conf_t conf = {0x123456, 1, 0, 0, {0}};
    CASE("refusals");
    CHECK_EQ(lsb_codec_encode(LSB_CODEC_ZHIJIA_REMOTE, &on, &conf, out), 0);
    CHECK_EQ(lsb_codec_encode(LSB_CODEC_COUNT, &on, &conf, out), 0);
    CHECK_EQ(lsb_codec_encode(LSB_CODEC_ZHIJIA_V2, NULL, &conf, out), 0);
    CHECK_EQ(lsb_codec_encode(LSB_CODEC_ZHIJIA_V2, &on, NULL, out), 0);
    NOTE("%zu frames, each 31 bytes or less", frames);
}

static void test_tx_steps(void)
{
    static const struct {
        lsb_codec_t codec;
        uint8_t     from;
        uint8_t     to;
    } steps[] = {
        {LSB_CODEC_ZHIGUANG_V2, 0, 2},   {LSB_CODEC_ZHIGUANG_V2, 123, 0},
        {LSB_CODEC_ZHIGUANG_V1, 124, 1}, {LSB_CODEC_ZHIGUANG_V0, 124, 0},
        {LSB_CODEC_ZHIGUANG2_V2, 7, 8},  {LSB_CODEC_ZHIJIA_V2, 98, 100},
        {LSB_CODEC_ZHIJIA_V1, 48, 50},   {LSB_CODEC_ZHIJIA_V0, 24, 25},
        {LSB_CODEC_ZHIMEI_V2, 124, 0},   {LSB_CODEC_ZHIMEI_V1, 31, 32},
        {LSB_CODEC_ZHIMEI_V1, 200, 76},  {LSB_CODEC_LAMPSMART_V3, 16, 17},
        {LSB_CODEC_LAMPSMART_V2, 124, 0}, {LSB_CODEC_LAMPSMART_V1, 2, 3},
        {LSB_CODEC_LAMPSMART_VI1, 124, 0},
    };
    for (size_t i = 0; i < COUNT_OF(steps); i++) {
        CASE("%s from %u", name_of(steps[i].codec), steps[i].from);
        lsb_conf_t conf = {0x123456, 1, steps[i].from, 0x42, {0}};
        lsb_codec_next_tx(steps[i].codec, &conf);
        CHECK_EQ(conf.tx_count, steps[i].to);
        CHECK_EQ(conf.id, 0x123456);
        CHECK_EQ(conf.seed, 0x42);
    }
    NOTE("v1/v2 Zhi Jia and Zhi Guang step by 2, the rest by 1, modulo 125");
}

// ---------------------------------------------------------------- AD structures

static size_t put_structure(uint8_t *p, uint8_t ad_type, const uint8_t *data, size_t len)
{
    p[0] = (uint8_t)(len + 1);
    p[1] = ad_type;
    memcpy(p + 2, data, len);
    return len + 2;
}

static bool decode_as(const uint8_t *adv, size_t len, lsb_codec_t want)
{
    lsb_codec_t codec = LSB_CODEC_COUNT;
    lsb_cmd_t   cmd;
    lsb_conf_t  conf;
    return lsb_codec_decode(adv, len, &codec, &cmd, &conf) && codec == want;
}

static void test_ad_structures(void)
{
    uint8_t zhijia[40], zhimei[40], adv[80];
    // zhijia_v2 PAIR and zhimei_v2 OFF, as AD data.
    size_t zhijia_len = from_hex("22.9D.AB.CB.5F.CF.2F.FC.F3.5F.52.EC.4D.85.00.6E.87.99.F2.4A.5F.85.F6.9C.A9.19",
                                 zhijia, sizeof zhijia);
    size_t zhimei_len = from_hex("F9.08.49.B2.CE.2C.81.3B.6B.90.08.CE.EF.3D.6F.C8.10.11.12.13.14.15.16.17.18.19",
                                 zhimei, sizeof zhimei);

    // Any AD type, after other structures and empty ones.
    CASE("zhijia_v2 under other AD types");
    static const uint8_t ad_types[] = {0xFF, 0x03, 0x07, 0x16, 0x09};
    for (size_t i = 0; i < COUNT_OF(ad_types); i++) {
        size_t n = put_structure(adv, ad_types[i], zhijia, zhijia_len);
        CHECK(decode_as(adv, n, LSB_CODEC_ZHIJIA_V2));
    }
    size_t n = 0;
    n += put_structure(adv + n, 0x01, (const uint8_t *)"\x06", 1);
    n += put_structure(adv + n, 0x03, (const uint8_t *)"\xAA\xFE", 2);
    adv[n++] = 0x00;
    n += put_structure(adv + n, 0x16, zhijia, zhijia_len);
    CASE("zhijia_v2 after other structures");
    CHECK(decode_as(adv, n, LSB_CODEC_ZHIJIA_V2));
    CHECK(lsb_codec_decode(adv, n, NULL, NULL, NULL));
    CASE("zhijia_v2 cut short");
    CHECK(!lsb_codec_decode(adv, n - 1, NULL, NULL, NULL));

    // The same bytes are Zhi Mei v2 under 0x03 and Zhi Guang 2 under 0xFF.
    CASE("zhimei_v2 / zhiguang2_v2 by AD type");
    n = put_structure(adv, 0x03, zhimei, zhimei_len);
    CHECK(decode_as(adv, n, LSB_CODEC_ZHIMEI_V2));
    n = put_structure(adv, 0xFF, zhimei, zhimei_len);
    CHECK(decode_as(adv, n, LSB_CODEC_ZHIGUANG2_V2));
    n = put_structure(adv, 0x16, zhimei, zhimei_len);
    CHECK(decode_as(adv, n, LSB_CODEC_ZHIGUANG2_V2));

    // A changed byte fails the checksum of codecs that carry one.
    size_t corrupted = 0;
    for (size_t i = 0; i < COUNT_OF(FULL_FRAMES); i++) {
        const full_frame_t *f = &FULL_FRAMES[i];
        if (f->codec == LSB_CODEC_ZHIJIA_V2) {
            continue;  // no checksum, only padding and pivot checks
        }
        CASE("full frame %zu, %s, one byte changed", i, name_of(f->codec));
        n = from_hex(f->raw, adv, sizeof adv);
        adv[12] ^= 0x01;
        CHECK(!lsb_codec_decode(adv, n, NULL, NULL, NULL));
        corrupted++;
    }

    CASE("empty");
    CHECK(!lsb_codec_decode(NULL, 0, NULL, NULL, NULL));
    CHECK(!lsb_codec_decode(adv, 0, NULL, NULL, NULL));
    NOTE("any AD type, own type first; %zu corrupted frames refused", corrupted);
}

// ---------------------------------------------------------------- LampSmart Pro

typedef struct {
    uint8_t     ad_type;
    const char *data;
} structure_t;

static bool decode_structure(const structure_t *f, lsb_codec_t *codec, lsb_cmd_t *cmd,
                             lsb_conf_t *conf)
{
    uint8_t data[40], adv[48];
    size_t  len = from_hex(f->data, data, sizeof data);
    adv[0] = (uint8_t)(len + 1);
    adv[1] = f->ad_type;
    memcpy(adv + 2, data, len);
    return lsb_codec_decode(adv, len + 2, codec, cmd, conf);
}

static void test_lampsmart(void)
{
    // The V2 variant bytes, decoded from the published frames above.
    static const struct {
        size_t  base;
        uint8_t variant[3];
    } variants[] = {
        {11, {0x30, 0x82, 0x00}},
        {13, {0x21, 0x80, 0x00}},
        {14, {0x20, 0x82, 0x00}},
        {15, {0x31, 0x82, 0x00}},
    };
    for (size_t i = 0; i < COUNT_OF(variants); i++) {
        const base_frame_t *f = &BASE_FRAMES[variants[i].base];
        CASE("base frame %zu, variant", variants[i].base);
        structure_t s = {f->ad_type, f->data};
        lsb_codec_t codec;
        lsb_cmd_t   cmd;
        lsb_conf_t  conf;
        CHECK(decode_structure(&s, &codec, &cmd, &conf) && codec == LSB_CODEC_LAMPSMART_V3);
        CHECK(memcmp(conf.variant, variants[i].variant, 3) == 0);
    }

    // LampSmart remotes send the app's V2 frames under AD type 0x16 (ha-ble-adv's
    // lampsmart_pro_v3/r1, other_v2, other_v3): heard as the app's codecs.
    static const struct {
        structure_t s;
        lsb_codec_t codec;
        lsb_cmd_t   cmd;
        uint32_t    id;
        uint8_t     tx;
        uint16_t    seed;
        uint8_t     variant[3];
    } remotes[] = {
        {{0x16, "F0.08.10.00.EA.44.8A.9E.16.71.9D.AB.3F.D0.3A.70.1E.AB.BB.7F.86.41.8D.BE.E9.57"},
         LSB_CODEC_LAMPSMART_V3, {0x28, 0, 0, 0, 0}, 0x01FB1E1B, 83, 0xBE8D, {0x10, 0x00, 0x62}},
        {{0x16, "F0.08.10.80.0B.9B.DA.CF.BE.B3.DD.56.3B.E9.1C.FC.27.A9.3A.A5.38.2D.3F.D4.6A.50"},
         LSB_CODEC_LAMPSMART_V2, {0x11, 0, 0, 0, 0}, 0x7CD354F0, 1, 0xD43F, {0x10, 0x80, 0x00}},
        {{0x16, "F0.08.10.80.33.BC.2E.B0.49.EA.58.76.C0.1D.99.5E.9C.D6.B8.0E.6E.14.2B.A5.30.A9"},
         LSB_CODEC_LAMPSMART_V3, {0x11, 0, 0, 0, 0}, 0xBFF3D365, 1, 0xA52B, {0x10, 0x80, 0x00}},
    };
    for (size_t i = 0; i < COUNT_OF(remotes); i++) {
        CASE("remote frame %zu", i);
        lsb_codec_t codec = LSB_CODEC_COUNT;
        lsb_cmd_t   cmd = {0};
        lsb_conf_t  conf = {0};
        CHECK(decode_structure(&remotes[i].s, &codec, &cmd, &conf));
        check_decoded(remotes[i].codec, &remotes[i].cmd, remotes[i].id, 0, remotes[i].tx,
                      remotes[i].seed, codec, &cmd, &conf);
        CHECK(memcmp(conf.variant, remotes[i].variant, 3) == 0);
    }

    // Not LampSmart Pro: the FanLamp Pro app (device type 0x0400, arg2 0x83 on
    // every V1 command) and the remotes that XOR the seed with 1. All are in
    // ha-ble-adv's TestEncoderFanlamp, which refuses them as lampsmart_pro_*.
    static const structure_t others[] = {
        {0x03, "77.F8.B6.5F.2B.5E.00.FC.31.51.50.FE.D2.08.24.0A.73.FC.08.66.F4.90.14.AF.B4.E5"},
        {0x03, "77.F8.B6.5F.2B.5E.00.FC.31.51.CC.FE.D2.4C.2E.0A.33.FC.7E.10.F4.E6.C0.1C.7B.74"},
        {0x03, "77.F8.B6.5F.2B.5E.00.FC.31.51.50.FE.D2.08.24.0A.3B.FC.D6.B8.4A.4E.31.20.A9.3E"},
        {0x03, "F0.08.10.80.B8.52.E1.22.C6.F2.D3.A7.67.7C.A4.9F.67.F6.B6.A2.22.8B.53.2B.01.6B"},
        {0x03, "F0.08.20.80.B8.52.E1.22.C6.F2.D3.A7.67.7C.A4.9F.67.F6.B6.B7.41.8B.53.2B.E9.59"},
        {0x03, "F0.08.20.82.36.38.FD.5F.91.3D.7A.8B.1B.7D.77.0F.91.80.FF.FF.A5.C6.53.2B.D5.2A"},
        {0x03, "F0.08.30.82.FD.F0.93.59.87.F4.03.02.D9.DF.08.52.B2.EA.71.93.89.69.3F.57.C5.B3"},
        {0x16, "F9.08.49.13.F0.69.25.4E.31.51.BA.32.08.0A.24.CB.3B.7C.71.DC.8B.B8.97.08.D0.4C"},
        {0x03, "77.F8.B6.5F.2B.5E.00.FC.31.51.50.CB.92.08.24.CB.BB.FC.14.C6.9E.B0.E9.EA.73.A4"},
    };
    for (size_t i = 0; i < COUNT_OF(others); i++) {
        CASE("other frame %zu", i);
        lsb_codec_t codec;
        lsb_cmd_t   cmd;
        lsb_conf_t  conf;
        CHECK(!decode_structure(&others[i], &codec, &cmd, &conf));
    }

    // Pair puts the ID's low bits in V1's arguments, and only those bits of
    // a wider ID reach the lamp; given no seed, V1 picks an 8-bit one per
    // frame and V2 the app's fixed 0x573F.
    lsb_cmd_t  pair = {0x28, 0, 0, 0, 0};
    lsb_conf_t conf = {0x00F950A8, 0, 4, 0x0040, {0}};
    uint8_t    out[LSB_ADV_MAX], want[40];
    CASE("lampsmart_v1 pair");
    size_t n = lsb_codec_encode(LSB_CODEC_LAMPSMART_V1, &pair, &conf, out);
    size_t w = from_hex(BASE_FRAMES[10].data, want, sizeof want);
    CHECK(n == w + 5 && memcmp(out + 5, want, w) == 0);
    CASE("seeds");
    conf.seed = 0;
    lsb_codec_t got;
    lsb_cmd_t   cmd;
    lsb_conf_t  back;
    uint16_t    seeds[2];
    for (int k = 0; k < 2; k++) {
        lsb_cmd_t on = {0x10, 0, 0, 0, 0};
        conf.tx_count = (uint8_t)(10 + k);
        n = lsb_codec_encode(LSB_CODEC_LAMPSMART_V1, &on, &conf, out);
        CHECK(lsb_codec_decode(out, n, &got, &cmd, &back) && back.seed >= 1 && back.seed <= 0xFF);
        seeds[k] = back.seed;
        n = lsb_codec_encode(LSB_CODEC_LAMPSMART_V3, &on, &conf, out);
        CHECK(lsb_codec_decode(out, n, &got, &cmd, &back) && back.seed == 0x573F);
        CHECK(back.variant[0] == 0x20 && back.variant[1] == 0x82 && back.variant[2] == 0x00);
    }
    CHECK(seeds[0] != seeds[1]);
    NOTE("%zu variants, %zu remote frames heard, %zu others refused", COUNT_OF(variants),
         COUNT_OF(remotes), COUNT_OF(others));
}

// ---------------------------------------------------------------- table

static void test_table(void)
{
    static const struct {
        lsb_codec_t codec;
        const char *name;
        const char *family;
        uint32_t    id_mask;
        bool        encodable;
    } expected[] = {
        {LSB_CODEC_ZHIGUANG_V2, "zhiguang_v2", "zhiguang", 0xFFFFFF, true},
        {LSB_CODEC_ZHIGUANG_V1, "zhiguang_v1", "zhiguang", 0xFFFFFF, true},
        {LSB_CODEC_ZHIGUANG_V0, "zhiguang_v0", "zhiguang", 0xFFFF, true},
        {LSB_CODEC_ZHIGUANG2_V2, "zhiguang2_v2", "zhiguang", 0xFFFF, true},
        {LSB_CODEC_ZHIJIA_V2, "zhijia_v2", "zhijia", 0xFFFFFF, true},
        {LSB_CODEC_ZHIJIA_V1, "zhijia_v1", "zhijia", 0xFFFFFF, true},
        {LSB_CODEC_ZHIJIA_V0, "zhijia_v0", "zhijia", 0xFFFF, true},
        {LSB_CODEC_ZHIMEI_V2, "zhimei_v2", "zhimei", 0xFFFF, true},
        {LSB_CODEC_ZHIMEI_V1, "zhimei_v1", "zhimei", 0xFFFFFFFF, true},
        {LSB_CODEC_LAMPSMART_V3, "lampsmart_v3", "lampsmart", 0xFFFFFFFF, true},
        {LSB_CODEC_LAMPSMART_V2, "lampsmart_v2", "lampsmart", 0xFFFFFFFF, true},
        {LSB_CODEC_LAMPSMART_V1, "lampsmart_v1", "lampsmart", 0xFFF0FF, true},
        {LSB_CODEC_LAMPSMART_VI1, "lampsmart_vi1", "lampsmart", 0xFFF0FF, true},
        {LSB_CODEC_ZHIJIA_REMOTE, "zhijia_vr1", "zhijia", 0xFFFFFF, false},
    };
    CHECK_EQ(COUNT_OF(expected), LSB_CODEC_COUNT);
    for (size_t i = 0; i < COUNT_OF(expected); i++) {
        const lsb_codec_info_t *info = lsb_codec_info(expected[i].codec);
        CASE("%s", expected[i].name);
        if (!info) {
            CHECK(!"has info");
            continue;
        }
        CHECK(strcmp(info->name, expected[i].name) == 0);
        CHECK(strcmp(info->family, expected[i].family) == 0);
        CHECK_EQ(info->id_mask, expected[i].id_mask);
        CHECK_EQ(info->encodable, expected[i].encodable);
        CHECK_EQ(info->interval_ms, 30);
        CHECK_EQ(info->repeat, 9);
        CHECK_EQ(info->gap_ms, 750);
        CHECK_EQ(info->app_seed, is_lampsmart(expected[i].codec));
        CHECK_EQ(lsb_codec_from_name(info->name), expected[i].codec);
        for (size_t j = 0; j < i; j++) {
            CHECK(strcmp(info->name, lsb_codec_info(expected[j].codec)->name) != 0);
        }
    }
    CASE("unknown");
    CHECK(lsb_codec_info(LSB_CODEC_COUNT) == NULL);
    CHECK_EQ(lsb_codec_from_name("zhijia"), LSB_CODEC_COUNT);
    CHECK_EQ(lsb_codec_from_name(""), LSB_CODEC_COUNT);
    CHECK_EQ(lsb_codec_from_name(NULL), LSB_CODEC_COUNT);

    static const struct {
        const char *family;
        size_t      count;
        lsb_codec_t codecs[4];
    } families[] = {
        {"zhiguang", 4,
         {LSB_CODEC_ZHIGUANG_V2, LSB_CODEC_ZHIGUANG_V1, LSB_CODEC_ZHIGUANG_V0, LSB_CODEC_ZHIGUANG2_V2}},
        {"zhijia", 3, {LSB_CODEC_ZHIJIA_V2, LSB_CODEC_ZHIJIA_V1, LSB_CODEC_ZHIJIA_V0}},
        {"zhimei", 2, {LSB_CODEC_ZHIMEI_V2, LSB_CODEC_ZHIMEI_V1}},
        {"lampsmart", 4,
         {LSB_CODEC_LAMPSMART_V3, LSB_CODEC_LAMPSMART_V2, LSB_CODEC_LAMPSMART_V1, LSB_CODEC_LAMPSMART_VI1}},
        {"fanlamp", 0, {0}},
    };
    for (size_t i = 0; i < COUNT_OF(families); i++) {
        CASE("family %s", families[i].family);
        lsb_codec_t out[LSB_CODEC_COUNT];
        size_t      n = lsb_codec_family(families[i].family, out, COUNT_OF(out));
        CHECK_EQ(n, families[i].count);
        CHECK(n == families[i].count && memcmp(out, families[i].codecs, n * sizeof out[0]) == 0);
        CHECK_EQ(lsb_codec_family(families[i].family, out, 1), families[i].count ? 1 : 0);
    }
    lsb_codec_t out[2];
    CASE("family limits");
    CHECK_EQ(lsb_codec_family("zhiguang", out, 2), 2);
    CHECK_EQ(lsb_codec_family(NULL, out, 2), 0);
    CHECK_EQ(lsb_codec_family("zhiguang", out, 0), 0);
    NOTE("%d codecs, 4 families", LSB_CODEC_COUNT);
}

// ---------------------------------------------------------------- main

int main(void)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } tests[] = {
        {"decode published frames", test_decode_published},
        {"re-encode published frames", test_reencode_published},
        {"published frames as light operations", test_light_published},
        {"light operations as commands", test_light_commands},
        {"light values through every step", test_light_steps},
        {"encode then decode", test_encode_decode},
        {"tx_count steps", test_tx_steps},
        {"AD structures", test_ad_structures},
        {"LampSmart Pro", test_lampsmart},
        {"codec table", test_table},
    };
    int failed_tests = 0;
    for (size_t i = 0; i < COUNT_OF(tests); i++) {
        int failed = s_failed;
        int checks = s_checks;
        s_note[0] = '\0';
        s_case[0] = '\0';
        tests[i].run();
        bool ok = s_failed == failed;
        failed_tests += !ok;
        printf("%s %s%s%s (%d checks)\n", ok ? "ok  " : "FAIL", tests[i].name, s_note[0] ? ": " : "",
               s_note, s_checks - checks);
    }
    printf("%zu tests, %d checks, %d failed tests, %d failed checks\n", COUNT_OF(tests), s_checks,
           failed_tests, s_failed);
    return failed_tests ? 1 : 0;
}
