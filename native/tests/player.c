// A player without the game: loads a built SpyAgentMP (this one, or a released one: the plugin API is the same) as GoldenEye
// 007 XBLA PC does, shows its page and its Multiplayer > Infinity 30 times a second, and does what its input says, a line each:
//
//     player <library> <mod folder> <data folder> [instance]
//
//     host | join <host's name> | leave         Create Match, Join Match, back
//     say <text>                                a System Link broadcast to port 1001, as the game's search for matches
//     to <slot> <text>                          a packet to that player's port 1000
//     press <words>                             the first row of the page that begins so
//     type <words>|<text>                       the same for a text field
//     rows                                      the page as it is, a line each
//     quit                                      the game's exit
//
// It says, a line each: "state N text", "matches name players/max ...", "name <gamertag>" (the locked player name), "got <address>
// <from port> <text>" and "log ...". Its settings are settings.ini in the data folder. No window, no game.
#include "ge_plugin.h"
#include "plat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SETTINGS = 64, LINES = 32, ROWS = 16 };

static PlatLock g_out = PLAT_LOCK_INIT, g_set = PLAT_LOCK_INIT, g_in = PLAT_LOCK_INIT;
static char g_mod[600], g_data[600], g_settings[700];
static struct { char key[64], value[512]; } g_kept[SETTINGS];
static char g_lines[LINES][400];
static int g_nlines, g_ended;
static const GeSyslinkTransport *g_transport;
static const GePluginPage *g_page;
static const GePluginOnline *g_online;
static void (*g_exit)(void *);
static void *g_exit_user;

static void say(const char *what, const char *text) {
    plat_lock(&g_out);
    printf("%s %s\n", what, text);
    fflush(stdout);
    plat_unlock(&g_out);
}

// ---- the game's side
static const char *mod_dir(GePlugin *p) { return (void)p, g_mod; }
static const char *data_dir(GePlugin *p) { return (void)p, g_data; }
static const char *mod_name(GePlugin *p) { return (void)p, "spyagentmp"; }
static void game_log(GePlugin *p, int level, const char *text) { (void)p, (void)level, say("log", text); }

static void settings_read(void) {
    FILE *f = fopen(g_settings, "r");
    char line[600];
    for (int n = 0; f && n < SETTINGS && fgets(line, sizeof line, f);) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        snprintf(g_kept[n].key, sizeof g_kept[n].key, "%.63s", line);
        snprintf(g_kept[n].value, sizeof g_kept[n].value, "%.511s", eq + 1);
        n++;
    }
    if (f) fclose(f);
}
static int setting_get(GePlugin *p, const char *key, char *out, uint32_t cap) {
    (void)p;
    int found = 0;
    plat_lock(&g_set);
    for (int i = 0; i < SETTINGS && !found; i++)
        if (g_kept[i].key[0] && !strcmp(g_kept[i].key, key)) snprintf(out, cap, "%s", g_kept[i].value), found = 1;
    plat_unlock(&g_set);
    return found;
}
static void setting_set(GePlugin *p, const char *key, const char *value) {
    (void)p;
    plat_lock(&g_set);
    int at = -1;
    for (int i = 0; i < SETTINGS; i++) {
        if (!strcmp(g_kept[i].key, key)) { at = i; break; }
        if (at < 0 && !g_kept[i].key[0]) at = i;
    }
    if (at >= 0) {
        snprintf(g_kept[at].key, sizeof g_kept[at].key, "%s", key);
        snprintf(g_kept[at].value, sizeof g_kept[at].value, "%s", value ? value : "");
    }
    FILE *f = fopen(g_settings, "w");
    for (int i = 0; f && i < SETTINGS; i++)
        if (g_kept[i].key[0]) fprintf(f, "%s=%s\n", g_kept[i].key, g_kept[i].value);
    if (f) fclose(f);
    plat_unlock(&g_set);
}

static int syslink_set(GePlugin *p, const GeSyslinkTransport *t) { return (void)p, g_transport = t, 1; }
static int syslink_deliver(uint16_t port, uint32_t from, uint16_t from_port, const uint8_t *data, uint32_t len) {
    char line[1600];
    snprintf(line, sizeof line, "%u.%u.%u.%u %u %u %.*s", from >> 24, from >> 16 & 255, from >> 8 & 255, from & 255, from_port, port,
             (int)len, (const char *)data);
    say("got", line);
    return 1;
}
static uint32_t lan_address(void) { return 0x7F000001u; }
static const char *player_name(void) { return "Player"; }
static void set_player_name(const char *name) { (void)name; }
static void lock_player_name(GePlugin *p, const char *name) {
    static char was[64] = "-";
    (void)p;
    if (!strcmp(was, name ? name : "")) return;
    snprintf(was, sizeof was, "%s", name ? name : "");
    say("name", was);
}
static int page_set(GePlugin *p, const GePluginPage *page) { return (void)p, g_page = page, 1; }
static int online_set(GePlugin *p, const GePluginOnline *online) { return (void)p, g_online = online, 1; }
static void on_exit_game(GePlugin *p, void (*fn)(void *), void *user) { (void)p, g_exit = fn, g_exit_user = user; }

// ---- what to do
static void input(void *arg) {
    (void)arg;
    char line[400];
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        for (int waits = 1; waits;) {
            plat_lock(&g_in);
            if (g_nlines < LINES) snprintf(g_lines[g_nlines++], sizeof g_lines[0], "%s", line), waits = 0;
            plat_unlock(&g_in);
            if (waits) plat_sleep_ms(20);
        }
    }
    plat_store(&g_ended, 1);
}

static void send_text(uint32_t to, uint16_t to_port, const char *text) {
    if (g_transport && g_transport->active(g_transport->user))
        g_transport->send(g_transport->user, to, to_port, 1000, (const uint8_t *)text, (uint32_t)strlen(text));
    else say("log", "player: the transport is not active");
}

static void show(const GePluginRow *rows, int n) {
    for (int i = 0; i < n; i++) {
        char line[300];
        snprintf(line, sizeof line, "%d|%s|%s", rows[i].kind, rows[i].label ? rows[i].label : "", rows[i].value ? rows[i].value : "");
        say("row", line);
        if (strlen(rows[i].label ? rows[i].label : "") > 63) say("log", "player: a row is longer than the game's");
    }
    say("rows", "end");
}

// 1: the exit.
static int act(char *line, const GePluginRow *rows, int n, const GeOnlineMatch *matches, int nmatches) {
    char *rest = strchr(line, ' ');
    if (rest) *rest++ = 0;
    else rest = line + strlen(line);
    if (!strcmp(line, "quit")) return 1;
    if (!strcmp(line, "host")) g_online->host(g_online->user);
    else if (!strcmp(line, "leave")) g_online->leave(g_online->user);
    else if (!strcmp(line, "join")) {
        for (int i = 0; i < nmatches; i++)
            if (!strcmp(matches[i].host, rest)) {
                g_online->join(g_online->user, matches[i].id);
                return 0;
            }
        say("log", "player: no such match");
    } else if (!strcmp(line, "say")) send_text(0xFFFFFFFFu, 1001, rest);
    else if (!strcmp(line, "to")) {
        const int slot = atoi(rest);
        const char *text = strchr(rest, ' ');
        send_text(0x0A580000u | (uint32_t)slot, 1000, text ? text + 1 : "");
    } else if (!strcmp(line, "rows")) show(rows, n);
    else if (!strcmp(line, "press") || !strcmp(line, "type")) {
        const int field = line[0] == 't';
        char *text = field ? strchr(rest, '|') : NULL;
        if (text) *text++ = 0;
        for (int i = 0; i < n; i++)
            if (rows[i].kind == (field ? GE_ROW_FIELD : GE_ROW_ACTION) && !strncmp(rows[i].label, rest, strlen(rest))) {
                if (field) g_page->field_set(g_page->user, rows[i].action, text ? text : "");
                else g_page->act(g_page->user, rows[i].action);
                return 0;
            }
        say("log", "player: no such row");
        show(rows, n);
    } else say("log", "player: what?");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    plat_no_error_dialogs();
    snprintf(g_mod, sizeof g_mod, "%s", argv[2]);
    snprintf(g_data, sizeof g_data, "%s", argv[3]);
    snprintf(g_settings, sizeof g_settings, "%s/settings.ini", g_data);
    settings_read();
    static GePluginApi api;
    api = (GePluginApi){.size = sizeof api, .version = GE_PLUGIN_API_VERSION, .port_version = "player", .title_id = "584108A9", .game_build = "test",
                        .instance = argc > 4 ? atoi(argv[4]) : 0, .mod_dir = mod_dir, .data_dir = data_dir, .mod_name = mod_name, .log = game_log,
                        .setting_get = setting_get, .setting_set = setting_set, .syslink_set = syslink_set, .syslink_deliver = syslink_deliver,
                        .lan_address = lan_address, .player_name = player_name, .set_player_name = set_player_name, .page_set = page_set,
                        .on_exit = on_exit_game, .lock_player_name = lock_player_name, .online_set = online_set};
    void *lib = plat_dl_open(argv[1]);
    GePluginInitFn init = NULL;
    void *found = lib ? plat_dl_sym(lib, "ge_plugin_init") : NULL;
    memcpy(&init, &found, sizeof init);
    const char *message = "it is not there";
    if (!init || init(&api, GE_PLUGIN_API_VERSION, (GePlugin *)&api, &message)) {
        say("log", message);
        return 1;
    }
    if (!g_page || !g_online || !plat_thread_start(input, NULL)) return 1;
    say("ready", api.port_version);
    char was[400] = "", said[400] = "";
    for (int end = 0; !end;) {
        GePluginRow rows[ROWS];
        GeOnlineMatch matches[16];
        char text[128] = "", line[400];
        const int n = g_page->rows(g_page->user, rows, ROWS);
        const int state = g_online->state(g_online->user, text, sizeof text);
        const int nmatches = g_online->matches(g_online->user, matches, 16);
        snprintf(line, sizeof line, "%d %s", state, text);
        if (strcmp(line, was)) say("state", line), snprintf(was, sizeof was, "%s", line);
        size_t at = 0;
        line[0] = 0;
        for (int i = 0; i < nmatches && at < sizeof line - 60; i++)
            at += (size_t)snprintf(line + at, sizeof line - at, "%s %d/%d ", matches[i].host, matches[i].players, matches[i].max_players);
        if (strcmp(line, said)) say("matches", line), snprintf(said, sizeof said, "%s", line);
        line[0] = 0;
        int got = 0;
        plat_lock(&g_in);
        if (g_nlines) {
            got = 1;
            snprintf(line, sizeof line, "%s", g_lines[0]);
            memmove(g_lines, g_lines + 1, (size_t)--g_nlines * sizeof g_lines[0]);
        }
        plat_unlock(&g_in);
        if (got) end = act(line, rows, n, matches, nmatches);
        else if (plat_load(&g_ended)) end = 1;
        plat_sleep_ms(33);
    }
    const uint64_t from = plat_ms();
    if (g_exit) g_exit(g_exit_user);
    char took[64];
    snprintf(took, sizeof took, "in %u ms", (unsigned)(plat_ms() - from));
    say("ended", took);
    _Exit(0);   // exit() may wait for the thread that reads the input
}
