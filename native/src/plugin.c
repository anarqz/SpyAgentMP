// SpyAgentMP: the entry point GoldenEye 007 XBLA PC calls (ge_plugin.h), and the wiring of everything else.
//
// At the game's start, in order:
//   1. check the API's size, and keep the game's table;
//   2. Infinity (net.c): its library in the mod's folder, the player's account and friends;
//   3. the Online page (page.c), and the look for a newer version;
//   4. System Link over the internet (syslink.c): the seat on the server in use and the transport, idle until the player is
//      in an online match, and Multiplayer > Infinity, where matches are made and joined.
#include "ge_plugin.h"
#include "mod.h"
#include "net.h"
#include "page.h"
#include "syslink.h"

#include "plat.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static const GePluginApi *g_api;
static GePlugin *g_self;
static char g_folder[600], g_data[600];

// ---- mod.h, over the game's table
void mod_log(const char *fmt, ...) {
    char line[1024], clean[1200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    mod_clean(line, clean, sizeof clean);
    g_api->log(g_self, GE_LOG_INFO, clean);
}
const char *mod_folder(void) { return g_folder; }
const char *mod_data(void) { return g_data; }
const char *mod_game_version(void) { return g_api->port_version ? g_api->port_version : "?"; }
int mod_instance(void) { return g_api->instance; }

int mod_setting(const char *key, char *out, size_t cap) {
    out[0] = 0;
    if (g_api->setting_get(g_self, key, out, (uint32_t)cap) && out[0]) return 1;
    out[0] = 0;
    return 0;
}
void mod_setting_set(const char *key, const char *value) { g_api->setting_set(g_self, key, value ? value : ""); }

// Its menus no longer let the name be changed while somebody is signed in. The game takes it at its next input poll.
void mod_follow_name(void) {
    static PlatLock one = PLAT_LOCK_INIT;
    if (!GE_PLUGIN_HAS(g_api, lock_player_name) || !g_api->lock_player_name) return;
    plat_lock(&one);
    char base[256], name[32] = "";
    if (own_server(base, sizeof base)) {
        OwnAccount a;
        if (own_read(base, &a)) snprintf(name, sizeof name, "%s", a.name);
        memset(&a, 0, sizeof a);
    } else {
        net_player(name, sizeof name, NULL, 0);
    }
    g_api->lock_player_name(g_self, name[0] ? name : NULL);
    plat_unlock(&one);
}

static void on_exit_game(void *user) {
    (void)user;
    syslink_stop();   // the seat first: nobody asks for one after that
    net_stop();       // (the look for updates needs no goodbye, and could wait for its answer)
}

GE_PLUGIN_EXPORT int ge_plugin_init(const GePluginApi *api, uint32_t api_version, GePlugin *self, const char **message) {
    (void)api_version;
    if (!api || api->version < 1 || !GE_PLUGIN_HAS(api, on_exit)) {
        *message = "this game is older than SpyAgentMP's plugin API";
        return 1;
    }
    g_api = api;
    g_self = self;
    snprintf(g_folder, sizeof g_folder, "%s", api->mod_dir(self));
    snprintf(g_data, sizeof g_data, "%s", api->data_dir(self));

    if (!api->page_set(self, spymp_page())) {
        *message = "the game refused the Online page";
        return 3;
    }
    // (a bug report takes the logs that have this line, page.c)
    mod_log("SpyAgentMP " SPYMP_VERSION " on GoldenEye %s (build %.16s), instance %d", mod_game_version(),
            api->game_build ? api->game_build : "?", api->instance);
    own_start();
    net_start();
    mod_follow_name();
    spymp_page_start();
    api->on_exit(self, on_exit_game, NULL);
    syslink_start(api, self);
    if (GE_PLUGIN_HAS(api, online_set) && api->online_set) {
        if (api->online_set(self, syslink_online())) spymp_page_matches(0);   // Multiplayer > Infinity has them
        else mod_log("another mod has the online matches of the Multiplayer menu");
    }
    return 0;
}
