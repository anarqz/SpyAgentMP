// The server in use, and servers that keep name-and-PIN accounts of their own: signing in, the consent to the server's
// privacy policy, and friends there. Such an account is for that one server, and its PIN is never sent to another one.
//
// The settings are those of 2.3.x: what is in use as server, identity, pin_name, pin, consent18 and pin_discord; and what
// is kept for each place that has accounts (a server, or an Identity service) as acct.<key>.server, .name, .pin, .consent,
// .privacy and .discord, with the keys in acct.list.
// Adapted from MTFRecompMP e3f177d (native/src/own.c, AGPL-3.0-or-later, the same authors).
#include "net.h"

#include "mod.h"
#include "plat.h"
#include "seatapi.h"
#include "syslink.h"

#include <inttypes.h>

#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- what is kept
static PlatLock g_kept = PLAT_LOCK_INIT;   // one at a time: the page, the worker and the seat's thread all come here
static int same(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

// A setting that is there already is not written again: each time is a write of the whole file.
static void put(const char *key, const char *value) {
    char was[300];
    mod_setting(key, was, sizeof was);
    if (strcmp(was, value ? value : "")) mod_setting_set(key, value);
}

static void slot_get(uint64_t slot, const char *field, char *out, size_t cap) {
    char key[48];
    snprintf(key, sizeof key, "acct.%016" PRIx64 ".%s", slot, field);
    mod_setting(key, out, cap);
}
static void slot_put(uint64_t slot, const char *field, const char *value) {
    char key[48];
    snprintf(key, sizeof key, "acct.%016" PRIx64 ".%s", slot, field);
    put(key, value);
}

// Where the accounts of this place are: under the key of its address. But the official server's are under the key of the
// first address it had, in every version up to 2.4.1: that one, whatever it is called now, unless they are of another
// server that is in the list too. Those versions knew the official server by three addresses (here as finished keys).
#define FIRST_OFFICIAL 0xb707203be6a38717ull
static uint64_t key_of(const char *origin) {
    uint64_t h = 1469598103934665603ull;   // FNV-1a, with 2.3.x's own offset
    for (const char *p = origin; *p; p++) h = (h ^ (uint64_t)(unsigned char)tolower((unsigned char)*p)) * 1099511628211ull;
    return h;
}
int own_older_official(const char *base) {
    const uint64_t key = key_of(base);
#ifdef SPYMP_TESTING
    if (key == 0x61b7bb1b5f7193bbull) return 1;   // http://spyagentmp.localhost:3
#endif
    return key == FIRST_OFFICIAL || key == 0xed82dfc3d5b89da8ull || key == 0x2366cfbe62b08c92ull;
}
static int signed_out(uint64_t slot) {   // the mark of own_forget: a server, and no name
    char server[300], name[64];
    slot_get(slot, "server", server, sizeof server);
    slot_get(slot, "name", name, sizeof name);
    return server[0] && !name[0];
}
static uint64_t slot_of(const char *origin) {
    const uint64_t h = key_of(origin);
    char v[300];
    slot_get(h, "name", v, sizeof v);
    if (v[0]) return h;
    if (signed_out(h)) return h;
    slot_get(FIRST_OFFICIAL, "server", v, sizeof v);
    if (v[0] && same(v, origin)) return FIRST_OFFICIAL;
    const int listed = net_listed(origin);
    if (!listed || (!own_older_official(origin) && !own_official(origin))) return h;
    char was[256];
    if (mod_setting("official", was, sizeof was) && signed_out(key_of(was))) return h;   // there, before the server moved
    return listed > 0 && v[0] && net_listed(v) >= 0 ? h : FIRST_OFFICIAL;
}

static int slot_read(uint64_t slot, OwnAccount *a) {
    char consent[8];
    memset(a, 0, sizeof *a);
    slot_get(slot, "name", a->name, sizeof a->name);
    slot_get(slot, "pin", a->pin, sizeof a->pin);
    slot_get(slot, "consent", consent, sizeof consent);
    a->consent = !strcmp(consent, "1");
    if (!seatapi_name_ok(a->name) || !seatapi_pin_ok(a->pin)) memset(a, 0, sizeof *a);
    return a->name[0] != 0;
}
// acct.list = "key,key,...": the settings can't be listed.
static void list_set(uint64_t slot, int on) {
    enum { MOST = 16 };
    char mine[20], list[MOST * 17 + 1], next[sizeof list] = "";
    snprintf(mine, sizeof mine, "%016" PRIx64, slot);
    size_t n = 0;
    int count = 0;
    mod_setting("acct.list", list, sizeof list);
    for (char *t = list, *end; t && *t; t = end) {
        end = strchr(t, ',');
        if (end) *end++ = 0;
        if (strlen(t) != 16 || !strcmp(t, mine) || count == MOST) continue;
        n += (size_t)snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", t);
        count++;
    }
    if (on && count < MOST) snprintf(next + n, sizeof next - n, "%s%s", n ? "," : "", mine);
    mod_setting_set("acct.list", next);
}
static void slot_write(const char *origin, int identity, const OwnAccount *a) {
    char server[300];
    const int on = a->name[0] != 0;
    const uint64_t slot = slot_of(origin);
    list_set(slot, on);
    snprintf(server, sizeof server, "%s%s", origin, identity ? SEATAPI_IDENTITY_TAG : "");
    slot_put(slot, "server", on ? server : NULL);
    slot_put(slot, "name", a->name);
    slot_put(slot, "pin", a->pin);
    slot_put(slot, "consent", on ? (a->consent ? "1" : "0") : NULL);
    if (!on) slot_put(slot, "discord", NULL), slot_put(slot, "privacy", NULL);
}

// Where the account in use belongs to: 1, and its address. identity: it is no server's own.
static int in_use(char *origin, size_t cap, int *identity) {
    char v[256];
    *identity = mod_setting("identity", v, sizeof v);
    if (!*identity && !mod_setting("server", v, sizeof v)) return 0;
    return seatapi_base(v, origin, cap);
}
static void in_use_read(OwnAccount *a) {
    char v[8];
    memset(a, 0, sizeof *a);
    mod_setting("pin_name", a->name, sizeof a->name);
    mod_setting("pin", a->pin, sizeof a->pin);
    a->consent = mod_setting("consent18", v, sizeof v) && !strcmp(v, "1");
    if (!seatapi_name_ok(a->name) || !seatapi_pin_ok(a->pin)) memset(a, 0, sizeof *a);
}
static void in_use_write(const OwnAccount *a) {
    mod_setting_set("pin_name", a->name);
    mod_setting_set("pin", a->pin);
    mod_setting_set("consent18", a->consent ? "1" : "0");
}
// Settings written by hand have an account in use and none that is kept. Which server it is for can't be known: a launcher
// may have written another one since, and the PIN would go there. So the account in use counts for nothing by itself, and
// the player is asked. (2.3.x keeps every account that signed in.)
static int by_hand(void) {
    char list[32];
    return !mod_setting("acct.list", list, sizeof list);
}

static void kept_write(const char *base, const OwnAccount *a) {
    char origin[256];
    int identity;
    slot_write(base, 0, a);
    if (in_use(origin, sizeof origin, &identity) && !identity && same(origin, base)) in_use_write(a);
}

int own_read(const char *server, OwnAccount *a) {
    char base[256];
    memset(a, 0, sizeof *a);
    if (!seatapi_base(server, base, sizeof base)) return 0;
    plat_lock(&g_kept);
    const int r = slot_read(slot_of(base), a);
    plat_unlock(&g_kept);
    return r;
}

static void own_keep(const char *base, const OwnAccount *a) {
    plat_lock(&g_kept);
    kept_write(base, a);
    plat_unlock(&g_kept);
}

// Signed out: this account goes from every slot where it would be found again, by this version or by one before: the
// official server's from under its first key too. What stays there is another player's, or that of a server which is in the
// list too: a mark keeps it from being signed in by itself, also when that one leaves the list. Signing in ends that.
void own_forget(const char *server) {
    const OwnAccount none = {0};
    OwnAccount a, was;
    plat_lock(&g_kept);
    slot_read(slot_of(server), &was);
    kept_write(server, &none);
    if (slot_read(slot_of(server), &a) && same(a.name, was.name)) kept_write(server, &none);
    if (key_of(server) != FIRST_OFFICIAL && slot_read(FIRST_OFFICIAL, &a) && net_listed(server) && (own_official(server) || own_older_official(server)))
        slot_put(key_of(server), "server", server);
    plat_unlock(&g_kept);
    memset(&a, 0, sizeof a), memset(&was, 0, sizeof was);
    mod_follow_name();
    syslink_wake();
}

// ---- the server in use: `server`, else the official one that the list had last, `official`. Beside them, new in 2.4.2:
// `server_by` is "list <address>", "typed <address>" or, when nobody chose it, "first <address>" for what this mod wrote as
// server (another address there is a launcher's), and `own_accounts` the server in use when it said that it keeps accounts of
// its own. While that server is gone another one may stand in, which no setting tells.
static char g_stand_in[256], g_stand_in_identity[256];   // and whose accounts it takes, "" its own
int own_standing_in(void) {
    plat_lock(&g_kept);
    const int r = g_stand_in[0] != 0;
    plat_unlock(&g_kept);
    return r;
}
static void stand_in_identity(const char *identity) {
    if (!identity[0] || !seatapi_base(identity, g_stand_in_identity, sizeof g_stand_in_identity) || same(g_stand_in_identity, g_stand_in))
        g_stand_in_identity[0] = 0;
}
void own_stand_in(const char *server, const char *identity) {
    plat_lock(&g_kept);
    if (!seatapi_base(server, g_stand_in, sizeof g_stand_in)) g_stand_in[0] = 0;
    stand_in_identity(identity);
    plat_unlock(&g_kept);
}
static int current(char *base, size_t cap) {
    char v[256];
    if (g_stand_in[0]) {
        snprintf(base, cap, "%s", g_stand_in);
        return 1;
    }
    if (mod_setting("server", v, sizeof v) && seatapi_base(v, base, cap)) return 1;
    if (!mod_setting("official", v, sizeof v) || !seatapi_base(v, base, cap)) base[0] = 0;
    return 0;
}

int own_server(char *base, size_t cap) {
    char v[256];
    OwnAccount a;
    plat_lock(&g_kept);
    current(base, cap);
    const int own = g_stand_in[0] ? !g_stand_in_identity[0] : base[0] && !mod_setting("identity", v, sizeof v) &&
                    ((mod_setting("own_accounts", v, sizeof v) && same(v, base)) || slot_read(slot_of(base), &a));
    plat_unlock(&g_kept);
    memset(&a, 0, sizeof a);
    return own;
}

int own_official(const char *base) {
    char was[256];
    const int listed = net_listed(base);
    return listed < 0 ? mod_setting("official", was, sizeof was) && same(base, was) : listed;
}

const char *own_kind(const char *base) { return !base[0] ? "no server" : own_official(base) ? "the official server" : "a community server"; }

int own_remember(const char *official) {   // 1: it was another one
    char was[256];
    plat_lock(&g_kept);
    const int news = !mod_setting("official", was, sizeof was) || !same(was, official);
    char name[64];
    slot_get(key_of(official), "name", name, sizeof name);
    if (news && was[0] && !name[0] && signed_out(key_of(was))) slot_put(key_of(official), "server", official);   // still nobody
    put("official", official);
    plat_unlock(&g_kept);
    return news;
}

// An address of the player's own network, or of this PC. Infinity's list never has one, so nothing takes its place by
// itself, not even when an earlier version didn't note who chose it.
static int own_network(const char *base) {
    char host[256];
    const char *p = strstr(base, "://");
    p = p ? p + 3 : base;
    if (*p == '[') {
        unsigned first = 0;
        return !strncmp(p, "[::1]", 5) || (sscanf(p + 1, "%4x", &first) == 1 && ((first & 0xfe00) == 0xfc00 || (first & 0xffc0) == 0xfe80));
    }
    size_t n = 0;
    for (; p[n] && !strchr(":/", p[n]) && n + 1 < sizeof host; n++) host[n] = (char)tolower((unsigned char)p[n]);
    host[n] = 0;
    if (!strchr(host, '.') || (n > 6 && !strcmp(host + n - 6, ".local"))) return 1;   // localhost too
    unsigned a, b, c, d;
    char more;
    if (sscanf(host, "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &more) != 4) return 0;
    return a == 10 || a == 127 || (a == 172 && b / 16 == 1) || (a == 192 && b == 168) || (a == 169 && b == 254);
}

int own_chosen(void) {
    char base[256], by[300];
    plat_lock(&g_kept);
    int r = !current(base, sizeof base) ? OWN_NOT_CHOSEN : own_network(base) ? OWN_KEPT : OWN_BY_LIST;
    if (g_stand_in[0]) r = OWN_BY_LIST;
    else if (r && mod_setting("server_by", by, sizeof by)) {
        const char *at = strchr(by, ' ');
        if (!at || !same(at + 1, base) || !strncmp(by, "typed ", 6)) r = OWN_KEPT;
        else if (r == OWN_BY_LIST && !strncmp(by, "first ", 6)) r = OWN_FIRST;
    }
    plat_unlock(&g_kept);
    return r;
}
static void chosen_by(const char *base, int how) {
    char by[300];
    snprintf(by, sizeof by, "%s %s", how == OWN_SAID_TYPED ? "typed" : how == OWN_SAID_LIST ? "list" : "first", base);
    put("server_by", by);
}

static void kept_select(const char *server, const char *identity) {
    char was[256] = "", now[256], base[256], v[256];
    int was_identity = 0;
    if (!seatapi_base(server, base, sizeof base) || !seatapi_base(identity[0] ? identity : server, now, sizeof now)) return;
    const int to_identity = identity[0] && !same(now, base);   // a server that names itself keeps its own
    const int had = in_use(was, sizeof was, &was_identity);
    if (!had || !same(was, now) || was_identity != to_identity || !by_hand()) {
        OwnAccount a, kept;
        in_use_read(&a);
        // an Infinity account is where `identity` says, which only a choice of the player's changes: 2.3.x finds it again
        if (had && was_identity && a.name[0] && by_hand()) slot_write(was, 1, &a);
        // what 2.3.x reads of the account in use is this place's from here on, or nobody's
        const uint64_t slot = slot_of(now);
        slot_read(slot, &kept);
        if (strcmp(kept.name, a.name) || strcmp(kept.pin, a.pin) || kept.consent != a.consent) {
            char discord[8];
            in_use_write(&kept);
            slot_get(slot, "discord", discord, sizeof discord);
            mod_setting_set("pin_discord", discord);
        }
        memset(&a, 0, sizeof a), memset(&kept, 0, sizeof kept);
    }
    if (!had || !same(was, now) || was_identity != to_identity) {
        mod_setting_set("identity", to_identity ? now : NULL);
        mod_setting_set("identity_name", NULL);
    }
    if (!mod_setting("server", v, sizeof v)) chosen_by(base, OWN_SAID_NOBODY);
    put("own_accounts", to_identity ? NULL : base);
    mod_setting_set("server", base);
}

void own_select(const char *server, const char *identity, int how) {
    char base[256];
    char was[256];
    if (!seatapi_base(server, base, sizeof base)) return;
    plat_lock(&g_kept);
    g_stand_in[0] = 0;
    const int new = !current(was, sizeof was) || !same(was, base);
    kept_select(server, identity);
    if (new || how == OWN_SAID_TYPED) chosen_by(base, how);   // else it stays whose choice it was
    plat_unlock(&g_kept);
}

void own_follow(const char *server, const char *identity) {
    char base[256], theirs[256] = "", known[256] = "", now[256];
    if (identity[0] && (!seatapi_base(identity, theirs, sizeof theirs) || same(theirs, server))) theirs[0] = 0;
    plat_lock(&g_kept);
    current(base, sizeof base);
    if (mod_setting("identity", now, sizeof now)) seatapi_base(now, known, sizeof known);
    if (g_stand_in[0]) {
        if (same(base, server)) stand_in_identity(theirs);
    } else if (same(base, server)) {
        if (!same(known, theirs)) kept_select(server, theirs);
        put("own_accounts", theirs[0] ? NULL : base);
    }
    plat_unlock(&g_kept);
}

// ---- signing in, on the worker
static PlatLock g_lock = PLAT_LOCK_INIT;
static atomic_int g_busy;
static char g_new_pin[8], g_new_pin_of[256];
static char g_policy[SEATAPI_PRIVACY_VERSION_MAX + 1], g_policy_of[256];   // which policy the page asks the consent to
static uint64_t g_policy_at;           // when it was last asked for; 0: never
static ModFriend g_friends[128];
static int g_nfriends;
static char g_friends_of[256];
static uint64_t g_friends_at;

typedef struct Ask { char server[256], name[17], pin[48]; int act; } Ask;
enum { ASK_SIGN_IN, ASK_CREATE, ASK_ACCEPT, ASK_POLICY, ASK_FRIENDS, ASK_ADD, ASK_REMOVE };

int own_busy(void) { return atomic_load(&g_busy); }

static void say_refused(const SeatApiResult *r) {
    const char *text = r->message[0] && !strstr(r->message, "://") ? r->message : mod_tr("spyagentmp.own.refused", "The server refused. Try again later.");
    if (!r->status) text = mod_tr("spyagentmp.own.offline", "The server doesn't answer. Check your connection.");
    else if (!strcmp(r->code, "PIN_WRONG")) text = mod_tr("spyagentmp.own.pin_wrong", "Wrong PIN.");
    else if (!strcmp(r->code, "PROFILE_NOT_FOUND")) text = mod_tr("spyagentmp.own.no_such", "No such gamertag here.");
    else if (!strcmp(r->code, "NAME_REGISTERED") || !strcmp(r->code, "NAME_RESERVED"))
        text = mod_tr("spyagentmp.own.taken", "That gamertag is taken. Pick another.");
    net_note_set(text);
    mod_log("own account: refused (%d %s)", r->status, r->code);
}

static void read_policy(const char *server) {
    char text[64];   // the player reads it in the browser: only its version matters here
    SeatApiPrivacy p;
    memset(&p, 0, sizeof p);
    const SeatApiResult r = seatapi_privacy_get(server, text, sizeof text, &p);
    if (r.status != 200 && r.status != 404) return;
    plat_lock(&g_lock);
    snprintf(g_policy, sizeof g_policy, "%s", p.version);
    snprintf(g_policy_of, sizeof g_policy_of, "%s", server);
    plat_unlock(&g_lock);
}

void own_policy_changed(const char *server) {
    OwnAccount a;
    plat_lock(&g_kept);
    if (slot_read(slot_of(server), &a)) {
        a.consent = 0;
        kept_write(server, &a);
    }
    plat_unlock(&g_kept);
    memset(&a, 0, sizeof a);
    plat_lock(&g_lock);
    g_policy_of[0] = 0, g_policy_at = 0;
    plat_unlock(&g_lock);
}

static void sign_in(const Ask *q) {
    char pin[SEATAPI_PIN_LEN + 1] = "";
    OwnAccount a, before;
    memset(&a, 0, sizeof a);
    own_read(q->server, &before);
    snprintf(a.name, sizeof a.name, "%s", q->name);
    snprintf(a.pin, sizeof a.pin, "%s", q->pin);
    if (q->act == ASK_CREATE) {
        const SeatApiResult r = seatapi_register_with(q->server, q->name, q->pin[0] ? q->pin : NULL, pin);
        if (r.status / 100 != 2 || !seatapi_pin_ok(pin)) {
            say_refused(&r);
            return;
        }
        snprintf(a.pin, sizeof a.pin, "%s", pin);
        plat_lock(&g_lock);
        snprintf(g_new_pin, sizeof g_new_pin, "%s", pin);
        snprintf(g_new_pin_of, sizeof g_new_pin_of, "%s", q->server);
        plat_unlock(&g_lock);
    }
    SeatApiPresence p;
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status == 404 && !strcmp(r.code, "PROFILE_NOT_FOUND") && q->act != ASK_CREATE && same(before.name, a.name) && !strcmp(before.pin, a.pin)) {
        r = seatapi_restore(q->server, a.name, a.pin);   // it lapsed, and it is theirs
        if (r.status / 100 == 2) r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    }
    if (r.status / 100 != 2) {
        if (q->act == ASK_CREATE) own_keep(q->server, &a);   // it is made: never lose its PIN
        say_refused(&r);
        return;
    }
    if (p.name[0]) snprintf(a.name, sizeof a.name, "%s", p.name);
    a.consent = p.privacy_known ? p.privacy_accepted : (same(before.name, a.name) && before.consent);
    seatapi_presence_end(q->server, p.token);
    own_keep(q->server, &a);
    net_note_set(NULL);
    mod_log("own account: %s on %s", a.name, own_kind(q->server));
    syslink_again();   // a seat was refused to this very name and PIN perhaps: the server takes them now
    memset(&a, 0, sizeof a), memset(&before, 0, sizeof before), memset(&p, 0, sizeof p);
}

static void accept_policy(const Ask *q) {
    OwnAccount a;
    SeatApiPresence p;
    char version[sizeof g_policy];
    if (!own_read(q->server, &a)) return;
    plat_lock(&g_lock);
    snprintf(version, sizeof version, "%s", !strcmp(g_policy_of, q->server) ? g_policy : "");
    plat_unlock(&g_lock);
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status / 100 == 2) {
        if (version[0]) r = seatapi_privacy_put(q->server, p.token, 1, version);
        if (r.status == 404) r.status = 204;   // a server that keeps no consent: it is kept here
        if (r.status == 409) read_policy(q->server);   // it changed: the player reads the new one first
        seatapi_presence_end(q->server, p.token);
    }
    if (r.status / 100 == 2) {
        a.consent = 1;
        own_keep(q->server, &a);
        net_note_set(NULL);
    } else if (r.status == 409) {
        net_note_set(mod_tr("spyagentmp.own.policy_new", "The privacy policy has changed. Read it again, then accept it."));
    } else {
        say_refused(&r);
    }
    memset(&a, 0, sizeof a), memset(&p, 0, sizeof p);
}

static uint32_t friend_state(const char *state) {
    return !strcmp(state, "playing") ? INFINITY_FRIEND_PLAYING : !strcmp(state, "online") ? INFINITY_FRIEND_ONLINE : INFINITY_FRIEND_OFFLINE;
}
static int take(ModFriend *to, int n, int cap, const SeatApiFriend *from, int count, int state) {
    for (int i = 0; i < count && n < cap; i++, n++) {
        memset(&to[n], 0, sizeof to[n]);
        snprintf(to[n].name, sizeof to[n].name, "%s", from[i].name);
        snprintf(to[n].game, sizeof to[n].game, "%s", from[i].game_name);
        to[n].state = state < 0 ? friend_state(from[i].state) : (uint32_t)state;
    }
    return n;
}

static void do_friends(const Ask *q) {
    OwnAccount a;
    SeatApiPresence p;
    if (!own_read(q->server, &a)) return;
    SeatApiResult r = seatapi_sign_in(q->server, a.name, a.pin, &p);
    if (r.status / 100 == 2 && q->act != ASK_FRIENDS) {
        r = q->act == ASK_ADD ? seatapi_friend_request(q->server, p.token, q->name) : seatapi_friend_remove(q->server, p.token, q->name);
        if (r.status / 100 == 2) net_note_set(NULL);
    }
    if (r.status / 100 != 2 && q->act != ASK_FRIENDS) say_refused(&r);
    SeatApiFriends *f = p.token[0] ? calloc(1, sizeof *f) : NULL;
    if (f && seatapi_friends(q->server, p.token, f).status == 200) {
        plat_lock(&g_lock);
        const int most = (int)(sizeof g_friends / sizeof g_friends[0]);
        g_nfriends = take(g_friends, 0, most, f->incoming, f->nincoming, INFINITY_FRIEND_ASKS_YOU);
        g_nfriends = take(g_friends, g_nfriends, most, f->friends, f->nfriends, -1);
        g_nfriends = take(g_friends, g_nfriends, most, f->outgoing, f->noutgoing, INFINITY_FRIEND_ASKED);
        snprintf(g_friends_of, sizeof g_friends_of, "%s", q->server);
        plat_unlock(&g_lock);
    }
    free(f);
    if (p.token[0]) seatapi_presence_end(q->server, p.token);
    memset(&a, 0, sizeof a), memset(&p, 0, sizeof p);
}

static void ask_job(void *arg) {
    Ask *q = arg;
    const int act = q->act;
    if (act == ASK_POLICY) read_policy(q->server);
    else if (act == ASK_ACCEPT) accept_policy(q);
    else if (act == ASK_SIGN_IN || act == ASK_CREATE) sign_in(q);
    else do_friends(q);
    memset(q, 0, sizeof *q);
    atomic_store(&g_busy, 0);
    if (act == ASK_ACCEPT || act == ASK_SIGN_IN || act == ASK_CREATE) mod_follow_name(), syslink_wake();
}

static int ask(int act, const char *server, const char *name, const char *pin) {
    if (atomic_exchange(&g_busy, 1)) return 0;
    Ask *q = calloc(1, sizeof *q);
    if (q) {
        q->act = act;
        snprintf(q->server, sizeof q->server, "%s", server);
        snprintf(q->name, sizeof q->name, "%s", name ? name : "");
        snprintf(q->pin, sizeof q->pin, "%s", pin ? pin : "");
        if (net_post(ask_job, q)) return 1;
    }
    atomic_store(&g_busy, 0);
    return 0;
}

static const char *name_rule(void) { return mod_tr("spyagentmp.own.name_rule", "3 to 16 letters, digits, _ or -."); }

void own_sign_in(const char *server, const char *name, const char *pin, int create) {
    if (!seatapi_name_ok(name)) net_note_set(name_rule());
    else if (pin[0] ? !seatapi_pin_ok(pin) : !create) net_note_set(mod_tr("spyagentmp.own.pin_rule", "A PIN is six digits."));
    else ask(create ? ASK_CREATE : ASK_SIGN_IN, server, name, pin);
}

void own_accept(const char *server) { ask(ASK_ACCEPT, server, NULL, NULL); }

void own_policy(const char *server) {
    const uint64_t now = plat_ms();
    plat_lock(&g_lock);
    const int again = strcmp(g_policy_of, server) && (!g_policy_at || now - g_policy_at > 5000);
    if (again) g_policy_at = now;
    plat_unlock(&g_lock);
    if (again) ask(ASK_POLICY, server, NULL, NULL);
}

int own_new_pin(const char *server, char pin[8]) {
    plat_lock(&g_lock);
    snprintf(pin, 8, "%s", !strcmp(g_new_pin_of, server) ? g_new_pin : "");
    plat_unlock(&g_lock);
    return pin[0] != 0;
}

int own_friends(const char *server, ModFriend *out, int cap) {
    const uint64_t now = plat_ms();
    plat_lock(&g_lock);
    const int n = strcmp(g_friends_of, server) ? 0 : g_nfriends < cap ? g_nfriends : cap;
    memcpy(out, g_friends, (size_t)n * sizeof *out);
    const int again = !g_friends_at || now - g_friends_at > 10000;
    if (again) g_friends_at = now;
    plat_unlock(&g_lock);
    if (again) ask(ASK_FRIENDS, server, NULL, NULL);
    return n;
}

void own_friend(const char *server, const char *name, int add) {
    if (!seatapi_name_ok(name)) net_note_set(name_rule());
    else ask(add ? ASK_ADD : ASK_REMOVE, server, name, NULL);
}
