// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsb_mqtt_rules.h"

#include <stdio.h>
#include <string.h>

bool mqr_name_ok(const char *s, size_t max)
{
    if (!s) {
        return false;
    }
    size_t n = strlen(s);
    if (n == 0 || n > max) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

void mqr_topic(const char *stored, const char *bridge_id, char *out, size_t len)
{
    if (mqr_name_ok(stored, MQR_TOPIC_MAX)) {
        snprintf(out, len, "%s", stored);
    } else {
        snprintf(out, len, "lampsmart_%s", bridge_id ? bridge_id : "");
    }
}

bool mqr_split_cmnd(const char *topic, const char *device, char *lamp, size_t lamp_len, const char **cmd)
{
    if (!topic || !device || !device[0] || strncmp(topic, "cmnd/", 5) != 0) {
        return false;
    }
    const char *p = topic + 5;
    size_t dn = strlen(device);
    if (strncmp(p, device, dn) != 0 || p[dn] != '/') {
        return false;
    }
    p += dn + 1;
    const char *slash = strchr(p, '/');
    if (!slash || slash == p || !slash[1] || strchr(slash + 1, '/')) {
        return false;
    }
    size_t un = (size_t)(slash - p);
    if (un >= lamp_len) {
        return false;
    }
    memcpy(lamp, p, un);
    lamp[un] = '\0';
    *cmd = slash + 1;
    return true;
}

bool mqr_split_dev_cmnd(const char *topic, const char *device, const char **cmd)
{
    if (!topic || !device || !device[0] || strncmp(topic, "cmnd/", 5) != 0) {
        return false;
    }
    const char *p = topic + 5;
    size_t dn = strlen(device);
    if (strncmp(p, device, dn) != 0 || p[dn] != '/' || !p[dn + 1] || strchr(p + dn + 1, '/')) {
        return false;
    }
    *cmd = p + dn + 1;
    return true;
}
