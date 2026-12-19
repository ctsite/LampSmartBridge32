// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host tests for the update rules (components/lsb_ota/src/lsb_ota_rules.c).

#include <stdio.h>
#include <string.h>

#include "lsb_ota_rules.h"

static int checks, failed;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failed++;                                                                                                  \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #cond);                                                          \
        }                                                                                                              \
    } while (0)

static int sign(int v)
{
    return v < 0 ? -1 : (v > 0 ? 1 : 0);
}

static void cmp(const char *a, const char *b, int want)
{
    int got = sign(otar_version_compare(a, b));
    int back = sign(otar_version_compare(b, a));
    checks += 2;
    if (got != want || back != -want) {
        failed++;
        printf("compare(%s, %s) = %d, back %d; want %d\n", a ? a : "NULL", b ? b : "NULL", got, back, want);
    }
}

static void test_versions(void)
{
    cmp("0.1.0", "0.1.0", 0);
    cmp("0.1.1", "0.1.0", 1);
    cmp("0.2.0", "0.1.9", 1);
    cmp("0.10.0", "0.9.0", 1);
    cmp("1.0.0", "0.99.99", 1);
    cmp("0.4", "0.4.0", 0);
    cmp("0.4.1", "0.4", 1);
    cmp("0.2.0-rc1", "0.2.0", -1);
    cmp("0.2.0-rc2", "0.2.0-rc1", 1);
    cmp("0.2.0-rc1", "0.1.9", 1);
    cmp("0.2.0+abc", "0.2.0", 0);
    cmp("0.2.0+abc", "0.2.0+abd", 0);
    cmp("", "0.1.0", -1);
    cmp("junk", "0.0.1", -1);
    cmp("junk", "", 0);
    cmp("0.1.0.", "0.1.0", 0);
    cmp("1..2", "1.0.2", -1);
    cmp(NULL, "0.1.0", -1);
    cmp(NULL, NULL, 0);
    cmp("99999999999999999999.0", "1.0", 1);
}

static void test_names(void)
{
    char out[64];
    CHECK(strcmp(otar_tag_version("v0.2.0"), "0.2.0") == 0);
    CHECK(strcmp(otar_tag_version("0.2.0"), "0.2.0") == 0);
    CHECK(strcmp(otar_tag_version("version"), "version") == 0);
    CHECK(strcmp(otar_tag_version(NULL), "") == 0);

    CHECK(otar_asset_name(out, sizeof(out), "0.2.0", "esp32-4mb"));
    CHECK(strcmp(out, "lampsmartbridge32-0.2.0-esp32-4mb.bin") == 0);
    CHECK(!otar_asset_name(out, sizeof(out), "0.2.0/../x", "esp32-4mb") && out[0] == '\0');
    CHECK(!otar_asset_name(out, sizeof(out), "", "esp32-4mb"));
    CHECK(!otar_asset_name(out, sizeof(out), "0.2.0", ""));
    CHECK(!otar_asset_name(out, 20, "0.2.0", "esp32-4mb") && out[0] == '\0');
    CHECK(!otar_asset_name(out, 0, "0.2.0", "esp32-4mb"));

    otar_source_name("https://ctsite.github.io/LampSmartBridge32/firmware/release.json", out, sizeof(out));
    CHECK(strcmp(out, "ctsite.github.io/LampSmartBridge32/firmware") == 0);
    otar_source_name("http://10.0.0.2:8000/release.json?x=1", out, sizeof(out));
    CHECK(strcmp(out, "10.0.0.2:8000") == 0);
    otar_source_name("https://example.org/updates/", out, sizeof(out));
    CHECK(strcmp(out, "example.org/updates") == 0);
    otar_source_name("https://example.org", out, sizeof(out));
    CHECK(strcmp(out, "example.org") == 0);
    otar_source_name("https://example.org/a/release.json", out, 10);
    CHECK(strcmp(out, "example.o") == 0);
    otar_source_name(NULL, out, sizeof(out));
    CHECK(out[0] == '\0');
}

struct notes {
    char lines[8][40];
    int n;
};

static void add(const char *line, void *ctx)
{
    struct notes *n = ctx;
    if (n->n < 8) {
        snprintf(n->lines[n->n++], sizeof(n->lines[0]), "%s", line);
    }
}

static void test_bullets(void)
{
    struct notes n = {0};
    const char *body = "0.2.0\r\n\r\n- First change.\n  * Second  \nPlain text\n-not a bullet\n-  \n- Third\n";
    CHECK(otar_bullets(body, 12, 40, add, &n) == 3);
    CHECK(n.n == 3);
    CHECK(strcmp(n.lines[0], "First change.") == 0);
    CHECK(strcmp(n.lines[1], "Second") == 0);
    CHECK(strcmp(n.lines[2], "Third") == 0);

    memset(&n, 0, sizeof(n));
    CHECK(otar_bullets(body, 2, 40, add, &n) == 2);

    // Cut to the line length, never inside a UTF-8 character.
    memset(&n, 0, sizeof(n));
    CHECK(otar_bullets("- 智光智光", 12, 8, add, &n) == 1);
    CHECK(strcmp(n.lines[0], "智光") == 0);

    memset(&n, 0, sizeof(n));
    CHECK(otar_bullets("", 12, 40, add, &n) == 0);
    CHECK(otar_bullets(NULL, 12, 40, add, &n) == 0);
    CHECK(otar_bullets("- x", 12, 40, NULL, NULL) == 1);
}

int main(void)
{
    test_versions();
    test_names();
    test_bullets();
    printf("test_ota_rules: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
