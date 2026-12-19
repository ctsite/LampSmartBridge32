// SPDX-License-Identifier: GPL-3.0-or-later

#include "lsb_settings_doc.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *lsb_json_str(const cJSON *obj, const char *name, const char *def)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsString(it) && it->valuestring ? it->valuestring : def;
}

double lsb_json_num(const cJSON *obj, const char *name, double def)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsNumber(it) ? it->valuedouble : def;
}

bool lsb_json_bool(const cJSON *obj, const char *name, bool def)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsBool(it) ? cJSON_IsTrue(it) : def;
}

cJSON *lsb_json_obj(cJSON *obj, const char *name)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (cJSON_IsObject(it)) {
        return it;
    }
    cJSON *fresh = cJSON_CreateObject();
    lsb_json_set_item(obj, name, fresh);
    return fresh;
}

void lsb_json_set_item(cJSON *obj, const char *name, cJSON *item)
{
    if (!obj || !item) {
        cJSON_Delete(item);
        return;
    }
    if (cJSON_GetObjectItemCaseSensitive(obj, name)) {
        cJSON_ReplaceItemInObjectCaseSensitive(obj, name, item);
    } else {
        cJSON_AddItemToObject(obj, name, item);
    }
}

void lsb_json_set_str(cJSON *obj, const char *name, const char *value)
{
    if (!value) {
        cJSON_DeleteItemFromObjectCaseSensitive(obj, name);
        return;
    }
    lsb_json_set_item(obj, name, cJSON_CreateString(value));
}

void lsb_json_set_num(cJSON *obj, const char *name, double value)
{
    lsb_json_set_item(obj, name, cJSON_CreateNumber(value));
}

void lsb_json_set_bool(cJSON *obj, const char *name, bool value)
{
    lsb_json_set_item(obj, name, cJSON_CreateBool(value));
}

void lsb_json_set_null(cJSON *obj, const char *name)
{
    lsb_json_set_item(obj, name, cJSON_CreateNull());
}

int lsb_version_compare(const char *a, const char *b)
{
    if (!a || !b) {
        return a ? 1 : (b ? -1 : 0);
    }
    while (*a || *b) {
        if (*a == '-' || *b == '-' || !*a || !*b) {
            break;
        }
        long x = strtol(a, (char **)&a, 10);
        long y = strtol(b, (char **)&b, 10);
        if (x != y) {
            return x < y ? -1 : 1;
        }
        if (*a == '.') {
            a++;
        }
        if (*b == '.') {
            b++;
        }
    }
    // Numeric parts equal so far: more parts wins, a pre-release loses.
    bool a_pre = *a == '-', b_pre = *b == '-';
    if (*a && !a_pre && !*b) {
        return 1;
    }
    if (*b && !b_pre && !*a) {
        return -1;
    }
    if (a_pre != b_pre) {
        return a_pre ? -1 : 1;
    }
    return strcmp(a, b) < 0 ? -1 : (strcmp(a, b) > 0 ? 1 : 0);
}

bool lsb_settings_key_valid(const char *key)
{
    size_t n = key ? strlen(key) : 0;
    if (n == 0 || n > 15) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!isalnum((unsigned char)key[i]) && key[i] != '_') {
            return false;
        }
    }
    return true;
}

bool lsb_settings_lang_valid(const char *code)
{
    size_t n = code ? strlen(code) : 0;
    if (n < 2 || n > LSB_LANG_MAX) {
        return false;
    }
    size_t i = 0;
    while (i < n && code[i] >= 'a' && code[i] <= 'z') {
        i++;
    }
    if (i < 2 || i > 3) {
        return false;
    }
    while (i < n) {
        if (code[i++] != '-') {
            return false;
        }
        size_t start = i;
        while (i < n && isalnum((unsigned char)code[i])) {
            i++;
        }
        if (i - start < 1 || i - start > 8) {
            return false;
        }
    }
    return true;
}
