// SpyAgentMP's tests, without the game: the mod's sources against fakes of what GoldenEye 007 XBLA PC and the servers give.
// Grow a fake API table here as plugin.c grows.
#include "mod.h"
#include "net.h"
#include "page.h"
#include "seatapi.h"
#include "syslink.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- plugin.c's, which needs the game: its log to stderr, and settings in memory
void mod_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
const char *mod_folder(void) { return "."; }
const char *mod_data(void) { return "."; }
const char *mod_game_version(void) { return "test"; }
int mod_instance(void) { return 0; }
void mod_follow_name(void) {}

static struct { char key[64], value[300]; } kept[64];
static int find(const char *key) {
    for (int i = 0; i < 64; i++) if (!strcmp(kept[i].key, key)) return i;
    return -1;
}
int mod_setting(const char *key, char *out, size_t cap) {
    const int i = find(key);
    snprintf(out, cap, "%s", i < 0 ? "" : kept[i].value);
    return out[0] != 0;
}
void mod_setting_set(const char *key, const char *value) {
    int i = find(key);
    if (i < 0) i = find("");
    snprintf(kept[i].key, sizeof kept[i].key, "%s", key);
    snprintf(kept[i].value, sizeof kept[i].value, "%s", value ? value : "");
}
static const char *setting(const char *key) {
    static char v[300];
    mod_setting(key, v, sizeof v);
    return v;
}
static void settings(const char *const *pairs) {   // these and no others
    memset(kept, 0, sizeof kept);
    for (; pairs[0]; pairs += 2) mod_setting_set(pairs[0], pairs[1]);
}

static int failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

// The text without its spaces: rows break at spaces and drop them.
static void unspaced(const char *s, char *out, size_t cap) {
    size_t n = 0;
    for (; *s && n + 1 < cap; s++)
        if (*s != ' ') out[n++] = *s;
    out[n] = 0;
}

// About shows NobodyPlaysLonelyNow's attribution line whole and unchanged (its rows open the link), the license and
// the source, and fits the game's page.
static void about_page(void) {
    CHECK(!strcmp(spymp_attribution, "Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow"));
    GePluginRow rows[16];
    spymp_page_about(1);
    const int n = spymp_page()->rows(NULL, rows, 16);
    CHECK(n > 0 && n <= 13);
    char shown[512] = "", want[512], got[512];
    int link = 0, license = 0, source = 0;
    for (int i = 0; i < n; i++) {
        if (rows[i].kind == GE_ROW_ACTION && (!link || rows[i].action == link)) {
            if (!link && strncmp(rows[i].label, "Built on", 8)) continue;
            link = rows[i].action;
            strncat(shown, rows[i].label, sizeof shown - strlen(shown) - 1);
        }
        if (!strcmp(rows[i].label, "License: GNU AGPL-3.0-or-later +")) license = 1;
        if (!strncmp(rows[i].label, "Source:", 7) && rows[i].kind == GE_ROW_ACTION) source = 1;
        if (getenv("SPYMP_TEST_SHOW")) fprintf(stderr, "row %2d kind %d %-38s|%s\n", i, rows[i].kind, rows[i].label, rows[i].value ? rows[i].value : "");
    }
    unspaced(spymp_attribution, want, sizeof want);
    unspaced(shown, got, sizeof got);
    CHECK(link && !strcmp(got, want));
    CHECK(license && source);
    spymp_page_about(0);
}

// No address of a computer gets through, and what only looks like one stays.
static void clean_text(void) {
    static const char *const both[][2] = {
        {"a=candidate:1 1 UDP 2122317823 192.168.0.12 50312 typ host", "a=candidate:1 1 UDP 2122317823 <address> 50312 typ host"},
        {"1.2.3.4:5000 <-> (10.0.0.1), 8.8.8.8.", "<address>:5000 <-> (<address>), <address>."},
        {"peer=2001:db8::12:5 fe80::1%3 [::1]:80 ::ffff:1.2.3.4", "peer=<address> <address>%3 [<address>]:80 <address>"},
        {"remote:2001:db8:0:1:2:3:4:5: refused", "remote:<address>: refused"},
        {"GET https://play.example.net:7000/seat/v1/status failed", "GET https://<address>/seat/v1/status failed"},
        {"http://1.2.3.4:7002, http://[2001:db8::1]:80/x", "http://<address>, http://<address>/x"},
        {"https://github.com@evil.example.net/ https://notgithub.com/", "https://<address>/ https://<address>/"},
        {"https://spyagentmp.infinitymp.dev/a https://api.github.com/b", NULL},
        {"[12:30:11.250] 2026-12-26 12:30:11 Windows 10.0.26300, driver 32.0.15.7270, v1.1.1, 1.2.3.4.5", NULL},
        {"std::string Foo::bar 1:2 ::", NULL}, {"", NULL},
    };
    char got[300];
    for (size_t i = 0; i < sizeof both / sizeof both[0]; i++) {
        mod_clean(both[i][0], got, sizeof got);
        const char *want = both[i][1] ? both[i][1] : both[i][0];
        if (strcmp(got, want)) fprintf(stderr, "FAIL mod_clean: %s\n  is     %s\n  not    %s\n", both[i][0], got, want), failures++;
    }
    mod_clean("::1 ::1", got, 6);   // no room: cut, never past the end
    CHECK(!strcmp(got, "<addr"));

    // a log: only this version's, line by line, and without what is too long for one
    static const char from[] = "spymp-test-from.log", to[] = "spymp-test-to.log";
    FILE *f = fopen(from, "wb");
    CHECK(f != NULL);
    if (!f) return;
    fputs("SpyAgentMP 9.9.9 on GoldenEye\r\nfrom 1.2.3.4\r\n", f);
    for (int i = 0; i < 5000; i++) fputs("5.6.7.8 ", f);
    fputs("\nthe end", f);
    fclose(f);
    static char all[100000];
    CHECK(!mod_clean_copy(from, to, "SpyAgentMP 9.9.8 on") && (f = fopen(to, "rb")) == NULL);
    CHECK(mod_clean_copy(from, to, "SpyAgentMP 9.9.9 on") && (f = fopen(to, "rb")) != NULL);
    if (f) {
        all[fread(all, 1, sizeof all - 1, f)] = 0;
        fclose(f);
        CHECK(!strncmp(all, "SpyAgentMP 9.9.9 on GoldenEye\r\nfrom <address>\r\n<address> ", 57));
        CHECK(!strstr(all, "5.6.7") && strstr(all, " (cut)\nthe end"));
    }
    remove(from), remove(to);
    CHECK(!mod_clean_copy(from, to, NULL));   // there is none
}

#define OFFICIAL "https://spyagentmp.infinitymp.dev"
#define OTHER "https://play.example.net"
#define OTHER_KEY "6f7a9cbae69e0eab"   // as 2.3.x makes it
#define IDENTITY "https://id.example.net"
#define SET(...) settings((const char *const[]){__VA_ARGS__, NULL})

// The settings that 2.3.x left, and what it finds again when it is put back.
static void old_settings(void) {
    char base[256];
    OwnAccount a;
    // nothing at all, and what 2.3.x has after a sign-in: the official server, with an Infinity account
    SET(NULL);
    CHECK(own_server(base, sizeof base) == 0 && !strcmp(base, OFFICIAL));
    SET("server", "http://216.238.102.237:7002", "identity", IDENTITY, "pin_name", "Ann", "pin", "123456", "consent18", "1");
    own_start();
    CHECK(!strcmp(setting("server"), OFFICIAL));
    CHECK(own_server(base, sizeof base) == 0 && !strcmp(base, OFFICIAL));
    CHECK(!own_read(OFFICIAL, &a));   // an Infinity account's PIN is no server's own
    CHECK(!strcmp(setting("pin"), "123456") && !strcmp(setting("identity"), IDENTITY));   // and 2.3.x finds it again

    // written by hand: nobody knows which server it was for, as a launcher may have written another one since
    SET("server", OTHER, "pin_name", "Rafa", "pin", "222222", "consent18", "1");
    CHECK(own_server(base, sizeof base) == 1 && !strcmp(base, OTHER));
    CHECK(!own_read(OTHER, &a) && !own_read("https://another.example.net", &a) && !own_read(OFFICIAL, &a));
    CHECK(!strcmp(setting("pin"), "222222"));   // and it stays where it was, until another place is chosen
    own_select(OFFICIAL, IDENTITY);
    CHECK(!setting("pin")[0] && !setting("acct.list")[0]);
    own_select(OTHER, "");
    CHECK(!own_read(OTHER, &a) && !setting("pin")[0]);

    // one that signed in with 2.3.x: a server with accounts of its own, and one of those
    SET("server", OTHER, "pin_name", "Rafa", "pin", "222222", "consent18", "1", "acct.list", OTHER_KEY, "acct." OTHER_KEY ".server", OTHER,
        "acct." OTHER_KEY ".name", "Rafa", "acct." OTHER_KEY ".pin", "222222", "acct." OTHER_KEY ".consent", "1");
    CHECK(own_read(OTHER, &a) && !strcmp(a.name, "Rafa") && !strcmp(a.pin, "222222") && a.consent);
    CHECK(!own_read("https://another.example.net", &a) && !own_read(OFFICIAL, &a));
    // to the official one and back: the account is kept, and never the other server's
    own_select(OFFICIAL, IDENTITY);
    CHECK(own_server(base, sizeof base) == 0 && !strcmp(base, OFFICIAL) && !strcmp(setting("identity"), IDENTITY));
    CHECK(!setting("pin")[0] && !setting("pin_name")[0]);
    CHECK(own_read(OTHER, &a) && !strcmp(a.pin, "222222"));
    own_select(OTHER, "");
    CHECK(own_server(base, sizeof base) == 1 && !setting("identity")[0]);
    CHECK(!strcmp(setting("pin_name"), "Rafa") && !strcmp(setting("pin"), "222222") && !strcmp(setting("consent18"), "1"));

    // a launcher writes only the server: the PIN in use, which is another server's, never goes there
    mod_setting_set("server", "https://another.example.net");
    CHECK(own_server(base, sizeof base) == 1 && !own_read(base, &a));
    own_follow(base, IDENTITY);   // the server says it takes Infinity accounts
    CHECK(own_server(base, sizeof base) == 0 && !setting("pin")[0]);
    CHECK(own_read(OTHER, &a) && !strcmp(a.pin, "222222"));
    own_follow(OTHER, "");   // a late answer of a server that is no longer in use
    CHECK(own_server(base, sizeof base) == 0 && !strcmp(base, "https://another.example.net"));

    // the policy changed: asked again; signed out: gone, here and in what 2.3.x reads
    own_select(OTHER, "");
    own_policy_changed(OTHER);
    CHECK(own_read(OTHER, &a) && !a.consent && !strcmp(setting("consent18"), "0"));
    own_forget(OTHER);
    CHECK(!own_read(OTHER, &a) && !setting("pin")[0] && !setting("acct.list")[0]);

}

int main(void) {
    char url[64];
    CHECK(syslink_service_of("https://spyagentmp.anarqz.dev", url, sizeof url) && !strcmp(url, "https://spyagentmp.anarqz.dev"));
    CHECK(syslink_service_of("https://spyagentmp.infinitymp.dev", url, sizeof url) && !strcmp(url, "https://spyagentmp.infinitymp.dev"));
    CHECK(syslink_service_of("http://216.238.102.237:7002", url, sizeof url) && !strcmp(url, "http://216.238.102.237:7003"));
    CHECK(syslink_service_of("https://play.example.net:7000", url, sizeof url) && !strcmp(url, "https://play.example.net:7001"));
    CHECK(!syslink_service_of("http://play.example.net", url, sizeof url));
    CHECK(!syslink_service_of("http://play.example.net:65535", url, sizeof url));
    // The official server moved to infinitymp.dev: its old addresses are read as the new one, others as they are.
    char base[300];
    CHECK(seatapi_base("http://216.238.102.237:7002", base, sizeof base) && !strcmp(base, "https://spyagentmp.infinitymp.dev"));
    CHECK(seatapi_base("HTTPS://SpyAgentMP.anarqz.dev/", base, sizeof base) && !strcmp(base, "https://spyagentmp.infinitymp.dev"));
    CHECK(seatapi_base("https://spyagentmp.infinitymp.dev", base, sizeof base) && !strcmp(base, "https://spyagentmp.infinitymp.dev"));
    CHECK(seatapi_base("https://play.example.net:7000", base, sizeof base) && !strcmp(base, "https://play.example.net:7000"));
    CHECK(seatapi_retired("https://spyagentmp.anarqz.dev") && !seatapi_retired("https://spyagentmp.infinitymp.dev"));
    about_page();
    clean_text();
    old_settings();
    if (failures) return 1;
    puts("spyagentmp tests: ok");
    return 0;
}
