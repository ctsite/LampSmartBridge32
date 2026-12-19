// SPDX-License-Identifier: GPL-3.0-or-later
//
// Light operations to codec commands and back, for each codec's main light:
// ha-ble-adv's translator lists (TRANS_* in codecs/zhijia.py,
// codecs/zhimei.py and codecs/fanlamp.py). Ported from NicoIIT/ha-ble-adv (MIT; notice in
// THIRD_PARTY_NOTICES.md).
//
// Colour temperature here runs from 0.0 warmest to 1.0 coldest, which is
// ha-ble-adv's ATTR_CT_REV. The Zhi Jia and Zhi Guang lists carry ATTR_CT
// (0.0 cold, 1.0 warm), so they send 1 - value; the Zhi Mei lists, Zhi
// Guang 2's included, carry ATTR_CT_REV and send the value as is. The
// published COLD and WARM frames of both agree.
//
// Choices ha-ble-adv leaves open:
// - Night: ha-ble-adv only listens for it (A7 25,25 on Zhi Jia v1/v2, A1
//   25,25 on Zhi Jia v0 and Zhi Mei). Here it is also sent, with the bytes
//   the app's night button sends. Heard, it reads as both channels at 10%,
//   ha-ble-adv's state for it.
// - Cold and warm levels: ha-ble-adv sends A8 (cold, warm out of 250) only
//   in zhijia_v2's "fl" set, and hears it from the remote and, with fixed
//   levels, from the app's shortcut buttons on every v1/v2 codec. Here A8 is
//   sent and heard at any levels on all Zhi Jia and Zhi Guang v1/v2 codecs.
//   Zhi Jia v0 and Zhi Mei only have fixed presets, heard but not sent.
// - Out of range: values sent are clamped to 0.0..1.0, and heard values
//   above full scale read as 1.0.
// - LampSmart Pro has no brightness or colour temperature command: the app
//   sends both as cold and warm levels out of 255 (21), which this library
//   leaves to the caller to compute. Night (23) is sent and heard as Zhi
//   Jia's is. Heard, "all off" (6F) is off, and the fixed-level shortcuts
//   (21 with mode 01 or 02) are levels; the step commands mean nothing here.
// - Second light, fan, timer and RGB commands have no meaning here.

#include "lsb_codec_priv.h"

#define NIGHT_LEVEL 25  // both channels, out of 250 or 255

static double unit(float value)
{
    if (!(value > 0.0f)) {
        return 0.0;  // NaN too
    }
    return value > 1.0f ? 1.0 : value;
}

// copy(attr, arg, full): int(full * value), so truncated, as ha-ble-adv
// does. The tiny bias absorbs float storage: 0.7f is 0.69999999, which would
// otherwise truncate one step below what Python gets for 0.7, and every
// step read back by to_light would not survive the round trip.
static unsigned scale(double value, unsigned full)
{
    return (unsigned)(value * full + 0.001);
}

static float level(unsigned v, unsigned full)
{
    return v >= full ? 1.0f : (float)((double)v / full);
}

// split_copy(attr, ["arg2", "arg1"], 1000.0): thousandths, low byte in arg2.
static void put_thousandths(lsb_cmd_t *out, double value)
{
    unsigned v = scale(value, 1000);
    out->arg2 = (uint8_t)(v % 256);
    out->arg1 = (uint8_t)(v / 256);
}

static float get_thousandths(const lsb_cmd_t *in)
{
    return level(in->arg1 * 256u + in->arg2, 1000);
}

static bool command(lsb_cmd_t *out, uint8_t cmd)
{
    out->cmd = cmd;
    return true;
}

static bool night_command(lsb_cmd_t *out, uint8_t cmd)
{
    out->cmd = cmd;
    out->arg0 = NIGHT_LEVEL;
    out->arg1 = NIGHT_LEVEL;
    return true;
}

static bool is_night(const lsb_cmd_t *in)
{
    return in->arg0 == NIGHT_LEVEL && in->arg1 == NIGHT_LEVEL;
}

static bool light_op(lsb_light_t *out, lsb_op_t op, float value)
{
    out->op = op;
    out->value = value;
    return true;
}

static bool night(lsb_light_t *out)
{
    out->op = LSB_OP_NIGHT;
    out->cold = 0.1f;
    out->warm = 0.1f;
    return true;
}

static bool cold_warm(lsb_light_t *out, float cold, float warm)
{
    out->op = LSB_OP_COLD_WARM;
    out->cold = cold;
    out->warm = warm;
    return true;
}

// A7 on Zhi Jia v0 and Zhi Mei: the app's cold, warm and natural buttons.
static bool preset(const lsb_cmd_t *in, lsb_light_t *out)
{
    switch (in->arg0) {
    case 1:
        return cold_warm(out, 1.0f, 0.0f);
    case 2:
        return cold_warm(out, 0.0f, 1.0f);
    case 3:
        return cold_warm(out, 1.0f, 1.0f);
    default:
        return false;
    }
}

// ---------------------------------------------------------------- Zhi Jia v0

static bool zhijia_v0_from(const lsb_light_t *in, lsb_cmd_t *out)
{
    switch (in->op) {
    case LSB_OP_PAIR:
        return command(out, 0xB4);
    case LSB_OP_UNPAIR:
        return command(out, 0xB0);
    case LSB_OP_ON:
        return command(out, 0xB3);
    case LSB_OP_OFF:
        return command(out, 0xB2);
    case LSB_OP_BRIGHTNESS:
        put_thousandths(out, unit(in->value));
        return command(out, 0xB5);
    case LSB_OP_CT:
        put_thousandths(out, 1.0 - unit(in->value));
        return command(out, 0xB7);
    case LSB_OP_NIGHT:
        return night_command(out, 0xA1);
    default:
        return false;
    }
}

static bool zhijia_v0_to(const lsb_cmd_t *in, lsb_light_t *out)
{
    switch (in->cmd) {
    case 0xB4:
        return light_op(out, LSB_OP_PAIR, 0.0f);
    case 0xB0:
        return light_op(out, LSB_OP_UNPAIR, 0.0f);
    case 0xB3:
        return light_op(out, LSB_OP_ON, 0.0f);
    case 0xB2:
        return light_op(out, LSB_OP_OFF, 0.0f);
    case 0xB5:
        return light_op(out, LSB_OP_BRIGHTNESS, get_thousandths(in));
    case 0xB7:
        return light_op(out, LSB_OP_CT, (float)(1.0 - get_thousandths(in)));
    case 0xA1:
        return is_night(in) && night(out);
    case 0xA2:
        return in->arg0 == 255 && in->arg1 == 0 && cold_warm(out, 1.0f, 0.0f);
    case 0xA3:
        return in->arg0 == 0 && in->arg1 == 255 && cold_warm(out, 0.0f, 1.0f);
    case 0xA4:
        return in->arg0 == 255 && in->arg1 == 255 && cold_warm(out, 1.0f, 1.0f);
    case 0xA7:
        return preset(in, out);
    default:
        return false;
    }
}

// ---------------------------------------------------------------- Zhi Jia v1, v2

static bool zhijia_v1_v2_from(const lsb_light_t *in, lsb_cmd_t *out)
{
    switch (in->op) {
    case LSB_OP_PAIR:
        return command(out, 0xA2);
    case LSB_OP_UNPAIR:
        return command(out, 0xA3);
    case LSB_OP_ON:
        return command(out, 0xA5);
    case LSB_OP_OFF:
        return command(out, 0xA6);
    case LSB_OP_BRIGHTNESS:
        out->arg0 = (uint8_t)scale(unit(in->value), 250);
        return command(out, 0xAD);
    case LSB_OP_CT:
        out->arg0 = (uint8_t)scale(1.0 - unit(in->value), 250);
        return command(out, 0xAE);
    case LSB_OP_COLD_WARM:
        out->arg0 = (uint8_t)scale(unit(in->cold), 250);
        out->arg1 = (uint8_t)scale(unit(in->warm), 250);
        return command(out, 0xA8);
    case LSB_OP_NIGHT:
        return night_command(out, 0xA7);
    default:
        return false;
    }
}

// The remote's list (TRANS_VR1) is this one's subset: pair, unpair, on, off
// and cold/warm levels.
static bool zhijia_v1_v2_to(const lsb_cmd_t *in, lsb_light_t *out, bool remote)
{
    switch (in->cmd) {
    case 0xA2:
        return light_op(out, LSB_OP_PAIR, 0.0f);
    case 0xA3:
        return light_op(out, LSB_OP_UNPAIR, 0.0f);
    case 0xA5:
        return light_op(out, LSB_OP_ON, 0.0f);
    case 0xA6:
        return light_op(out, LSB_OP_OFF, 0.0f);
    case 0xA8:
        return cold_warm(out, level(in->arg0, 250), level(in->arg1, 250));
    case 0xAD:
        return !remote && light_op(out, LSB_OP_BRIGHTNESS, level(in->arg0, 250));
    case 0xAE:
        return !remote && light_op(out, LSB_OP_CT, (float)(1.0 - level(in->arg0, 250)));
    case 0xA7:
        return !remote && is_night(in) && night(out);
    default:
        return false;
    }
}

// ---------------------------------------------------------------- Zhi Mei v1, v2

// Zhi Mei v1 pairs with fixed arguments; v2 and Zhi Guang 2 with none.
static bool zhimei_from(const lsb_light_t *in, lsb_cmd_t *out, bool v1)
{
    switch (in->op) {
    case LSB_OP_PAIR:
        if (v1) {
            out->arg0 = 0xAA;
            out->arg1 = 0x66;
            out->arg2 = 0x55;
        }
        return command(out, 0xB4);
    case LSB_OP_UNPAIR:
        return command(out, 0xB0);
    case LSB_OP_ON:
        return command(out, 0xB3);
    case LSB_OP_OFF:
        return command(out, 0xB2);
    case LSB_OP_BRIGHTNESS:
        put_thousandths(out, unit(in->value));
        return command(out, 0xB5);
    case LSB_OP_CT:
        put_thousandths(out, unit(in->value));
        return command(out, 0xB7);
    case LSB_OP_NIGHT:
        return night_command(out, 0xA1);
    default:
        return false;
    }
}

static bool zhimei_to(const lsb_cmd_t *in, lsb_light_t *out, bool v1)
{
    switch (in->cmd) {
    case 0xB4:
        if (v1 && !(in->arg0 == 0xAA && in->arg1 == 0x66 && in->arg2 == 0x55)) {
            return false;
        }
        return light_op(out, LSB_OP_PAIR, 0.0f);
    case 0xB0:
        return light_op(out, LSB_OP_UNPAIR, 0.0f);
    case 0xB3:
        return light_op(out, LSB_OP_ON, 0.0f);
    case 0xB2:
        return light_op(out, LSB_OP_OFF, 0.0f);
    case 0xB5:
        return light_op(out, LSB_OP_BRIGHTNESS, get_thousandths(in));
    case 0xB7:
        return light_op(out, LSB_OP_CT, get_thousandths(in));
    case 0xA1:
        return is_night(in) && night(out);
    case 0xA7:
        return preset(in, out);
    default:
        return false;
    }
}

// ---------------------------------------------------------------- LampSmart Pro

// TRANS_FANLAMP_V1 and V2 differ only in where 21 keeps its levels: V1 has
// mode, cold, warm in param, arg0, arg1; V2 in arg0, arg1, arg2.
static bool fanlamp_from(const lsb_light_t *in, lsb_cmd_t *out, bool v2)
{
    switch (in->op) {
    case LSB_OP_PAIR:
        return command(out, 0x28);
    case LSB_OP_UNPAIR:
        return command(out, 0x45);
    case LSB_OP_ON:
        return command(out, 0x10);
    case LSB_OP_OFF:
        return command(out, 0x11);
    case LSB_OP_COLD_WARM: {
        uint8_t cold = (uint8_t)scale(unit(in->cold), 255);
        uint8_t warm = (uint8_t)scale(unit(in->warm), 255);
        if (v2) {
            out->arg1 = cold;
            out->arg2 = warm;
        } else {
            out->arg0 = cold;
            out->arg1 = warm;
        }
        return command(out, 0x21);
    }
    case LSB_OP_NIGHT:
        return command(out, 0x23);
    case LSB_OP_BRIGHTNESS:
    case LSB_OP_CT:
    default:
        return false;
    }
}

static bool fanlamp_to(const lsb_cmd_t *in, lsb_light_t *out, bool v2)
{
    switch (in->cmd) {
    case 0x10:
        return light_op(out, LSB_OP_ON, 0.0f);
    case 0x11:
    case 0x6F:
        return light_op(out, LSB_OP_OFF, 0.0f);
    case 0x23:
        return night(out);
    case 0x28:
        return light_op(out, LSB_OP_PAIR, 0.0f);
    case 0x45:
        return light_op(out, LSB_OP_UNPAIR, 0.0f);
    case 0x21: {
        uint8_t mode = v2 ? in->arg0 : in->param;
        uint8_t cold = v2 ? in->arg1 : in->arg0;
        uint8_t warm = v2 ? in->arg2 : in->arg1;
        switch (mode) {
        case 0x00:
        case 0x40:
            return cold_warm(out, level(cold, 255), level(warm, 255));
        case 0x01:
            return cold == 127 && warm == 127 && cold_warm(out, 0.5f, 0.5f);
        case 0x02:
            return cold == 255 && warm == 255 && cold_warm(out, 1.0f, 1.0f);
        default:
            return false;
        }
    }
    default:
        return false;
    }
}

// ---------------------------------------------------------------- public

bool lsb_codec_from_light(lsb_codec_t codec, const lsb_light_t *in, lsb_cmd_t *out)
{
    const lsb_codec_def_t *def = lsb_codec_def(codec);
    if (!def || !def->info.encodable || !in || !out) {
        return false;
    }
    *out = (lsb_cmd_t){0};
    switch (def->lights) {
    case LSB_LIGHTS_ZHIJIA_V0:
        return zhijia_v0_from(in, out);
    case LSB_LIGHTS_ZHIJIA_V1_V2:
        return zhijia_v1_v2_from(in, out);
    case LSB_LIGHTS_ZHIMEI_V1:
        return zhimei_from(in, out, true);
    case LSB_LIGHTS_ZHIMEI_V2:
        return zhimei_from(in, out, false);
    case LSB_LIGHTS_FANLAMP_V1:
        return fanlamp_from(in, out, false);
    case LSB_LIGHTS_FANLAMP_V2:
        return fanlamp_from(in, out, true);
    case LSB_LIGHTS_ZHIJIA_REMOTE:
        break;
    }
    return false;
}

bool lsb_codec_to_light(lsb_codec_t codec, const lsb_cmd_t *in, lsb_light_t *out)
{
    const lsb_codec_def_t *def = lsb_codec_def(codec);
    if (!def || !in || !out) {
        return false;
    }
    *out = (lsb_light_t){.op = LSB_OP_NONE};
    bool ok = false;
    switch (def->lights) {
    case LSB_LIGHTS_ZHIJIA_V0:
        ok = zhijia_v0_to(in, out);
        break;
    case LSB_LIGHTS_ZHIJIA_V1_V2:
        ok = zhijia_v1_v2_to(in, out, false);
        break;
    case LSB_LIGHTS_ZHIJIA_REMOTE:
        ok = zhijia_v1_v2_to(in, out, true);
        break;
    case LSB_LIGHTS_ZHIMEI_V1:
        ok = zhimei_to(in, out, true);
        break;
    case LSB_LIGHTS_ZHIMEI_V2:
        ok = zhimei_to(in, out, false);
        break;
    case LSB_LIGHTS_FANLAMP_V1:
        ok = fanlamp_to(in, out, false);
        break;
    case LSB_LIGHTS_FANLAMP_V2:
        ok = fanlamp_to(in, out, true);
        break;
    }
    if (!ok) {
        *out = (lsb_light_t){.op = LSB_OP_NONE};
    }
    return ok;
}
