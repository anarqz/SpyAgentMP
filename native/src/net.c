// Infinity: the player's account, friends, invitations and the list of servers (net.h). Its library, infinity.dll or
// libinfinity.so in the mod's folder, is loaded while the game runs. Two threads: one hands out what Infinity tells, one
// does what waits on a server.
// Adapted from MTFRecompMP e3f177d (native/src/net.c, AGPL-3.0-or-later, the same authors).
#include "net.h"

#include "infinity_load.h"
#include "mod.h"
#include "plat.h"
#include "seatapi.h"
#include "syslink.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SPYMP_APP_ID
#error "native/build_plugin.py gives the App ID"
#endif

static void *g_library;
static Infinity *_Atomic g_inf;
static atomic_int g_users, g_stop, g_missing;
static PlatThread *g_events;

// ---- the worker
enum { JOBS = 32 };
typedef struct Job { void (*run)(void *); void *arg; } Job;
static Job g_jobs[JOBS];
static int g_njobs;
static PlatLock g_jobs_lock = PLAT_LOCK_INIT;
static PlatEvent *g_jobs_there;

static void worker(void *arg) {
    (void)arg;
    while (!atomic_load(&g_stop)) {
        Job j = {0};
        plat_lock(&g_jobs_lock);
        if (g_njobs) {
            j = g_jobs[0];
            memmove(g_jobs, g_jobs + 1, (size_t)--g_njobs * sizeof g_jobs[0]);
        }
        plat_unlock(&g_jobs_lock);
        if (!j.run) {
            plat_event_wait(g_jobs_there, 500);
            continue;
        }
        j.run(j.arg);
        free(j.arg);
    }
}

int net_post(void (*job)(void *), void *arg) {
    plat_lock(&g_jobs_lock);
    const int ok = g_jobs_there && !atomic_load(&g_stop) && g_njobs < JOBS;
    if (ok) g_jobs[g_njobs++] = (Job){job, arg};
    plat_unlock(&g_jobs_lock);
    if (ok) plat_event_set(g_jobs_there);
    else free(arg);
    return ok;
}

int net_post_text(void (*job)(void *), const char *text) {
    const size_t n = strlen(text) + 1;
    char *copy = malloc(n);
    if (!copy) return 0;
    memcpy(copy, text, n);
    return net_post(job, copy);
}

// ---- what there is to say
static PlatLock g_lock = PLAT_LOCK_INIT;   // everything below
static char g_note[256], g_pass_why[256], g_pass_for[256], g_invited_by[32];
static int g_note_kept;
static char g_follow[256];                 // where a friend plays, until the server list was looked at,
static uint64_t g_follow_from;             // since when
static uint64_t g_follow_again;            // when the list is asked for once more; 0: it is on its way
static NetServer g_servers[NET_SERVERS];
static int g_nservers, g_list, g_waiting;       // g_list: NET_LIST_*
static char g_silent[256];                 // the server in use, when it doesn't answer
static atomic_int g_measuring, g_everyone;   // g_everyone: a page shows the list, so how far each server is

int net_note(char *text, size_t cap) {
    plat_lock(&g_lock);
    snprintf(text, cap, "%s", g_note);
    plat_unlock(&g_lock);
    return text[0] != 0;
}
static void note_set(const char *text, int kept) {
    plat_lock(&g_lock);
    snprintf(g_note, sizeof g_note, "%s", text ? text : "");
    g_note_kept = kept;
    plat_unlock(&g_lock);
}
void net_note_set(const char *text) { note_set(text, 0); }
int net_note_kept(void) {
    plat_lock(&g_lock);
    const int kept = g_note_kept;
    plat_unlock(&g_lock);
    return kept;
}

// ---- the library
void *net_library(void) { return g_library; }
int net_missing(void) { return atomic_load(&g_missing); }

Infinity *net_hold(void) {
    atomic_fetch_add(&g_users, 1);
    Infinity *inf = atomic_load(&g_inf);
    if (!inf) atomic_fetch_sub(&g_users, 1);
    return inf;
}
void net_release(void) { atomic_fetch_sub(&g_users, 1); }

static void on_log(void *user, const char *line) {
    (void)user;
    mod_log("infinity: %s", line);
}

int net_player(char *name, size_t cap, char *why, size_t why_cap) {
    if (name && cap) name[0] = 0;
    if (why && why_cap) why[0] = 0;
    Infinity *inf = net_hold();
    if (!inf) return 0;
    InfinityAccount a = {.size = sizeof a};
    const int known = infinity_account(inf, &a) == INFINITY_OK;
    net_release();
    if (known && a.state == INFINITY_ACCOUNT_HELD && why && why_cap) snprintf(why, why_cap, "%s", a.message);
    if (!known || a.state != INFINITY_SIGNED_IN || !a.name[0]) return 0;
    if (name && cap) snprintf(name, cap, "%s", a.name);
    return 1;
}

int net_pass(const char *server, char *out, size_t cap, char *why, size_t why_cap) {
    why[0] = 0;
    Infinity *inf = net_hold();
    if (!inf) return INFINITY_E_SIGNED_OUT;
    plat_lock(&g_lock);
    if (strcmp(g_pass_for, server)) snprintf(g_pass_for, sizeof g_pass_for, "%s", server), g_pass_why[0] = 0;
    plat_unlock(&g_lock);
    const int r = infinity_server_pass(inf, server, out, (uint32_t)cap);
    net_release();
    plat_lock(&g_lock);
    if (r == INFINITY_OK) g_pass_why[0] = 0;
    else snprintf(why, why_cap, "%s", g_pass_why);
    plat_unlock(&g_lock);
    return r;
}

void net_playing_on(const char *server) {
    Infinity *inf = net_hold();
    if (!inf) return;
    infinity_playing_on(inf, server);
    net_release();
}

int net_waiting(char *from, size_t cap) {
    plat_lock(&g_lock);
    const int n = g_waiting;
    snprintf(from, cap, "%s", g_invited_by);
    plat_unlock(&g_lock);
    return n;
}

static void count_waiting(Infinity *inf) {
    enum { MOST = 200 };
    static InfinityFriend f[MOST];   // the events thread's only
    InfinityInvite v[8];
    memset(f, 0, sizeof f), memset(v, 0, sizeof v);
    f[0].size = sizeof f[0], v[0].size = sizeof v[0];
    const int n = infinity_friends(inf, f, MOST), invites = infinity_invites(inf, v, 8);
    int asks = 0;
    for (int i = 0; i < n && i < MOST; i++) asks += f[i].state == INFINITY_FRIEND_ASKS_YOU;
    plat_lock(&g_lock);
    g_waiting = asks + (invites > 0 ? invites : 0);
    snprintf(g_invited_by, sizeof g_invited_by, "%s", invites > 0 ? v[0].from : "");
    plat_unlock(&g_lock);
}

// ---- the servers
static int nearer(const void *x, const void *y) {
    const NetServer *a = x, *b = y;
    if (a->official != b->official) return a->official ? -1 : 1;
    const unsigned da = (unsigned)a->ms, db = (unsigned)b->ms;   // -1, not known, is the farthest
    return da != db ? (da < db ? -1 : 1) : strcmp(a->name, b->name);
}

int net_servers(NetServer *out, int cap, int *failed) {
    plat_lock(&g_lock);
    const int n = g_nservers < cap ? g_nservers : cap;
    memcpy(out, g_servers, (size_t)n * sizeof *out);
    if (failed) *failed = g_list == NET_LIST_FAILED;
    plat_unlock(&g_lock);
    return n;
}

int net_list(int *officials) {
    plat_lock(&g_lock);
    const int r = g_list;
    *officials = 0;
    for (int i = 0; i < g_nservers; i++) *officials += g_servers[i].official != 0;
    plat_unlock(&g_lock);
    return r;
}

int net_listed(const char *base) {
    int r = -1;
    plat_lock(&g_lock);
    for (int i = 0; i < g_nservers && r < 0; i++)
        if (!strcmp(g_servers[i].address, base)) r = g_servers[i].official != 0;
    plat_unlock(&g_lock);
    return r;
}

uint32_t net_later(uint32_t ms) {
    uint32_t by = 0;
    plat_random(&by, sizeof by);
    return ms + by % (ms / 4 + 1);
}

void net_look(void) {
    atomic_store(&g_everyone, 1);
    net_browse();
}

void net_browse(void) {
    Infinity *inf = net_hold();
    if (!inf) return;
    infinity_browse(inf);
    net_release();
}

void net_silent(const char *base) {
    plat_lock(&g_lock);
    snprintf(g_silent, sizeof g_silent, "%s", base);
    plat_unlock(&g_lock);
    net_browse();   // on_listings goes on
}

#ifdef SPYMP_TESTING
int net_test_silent(void) { return g_silent[0] != 0; }
void net_test_list(const char *const *servers) {   // address, "1" for an official one, ..., NULL
    g_list = NET_LIST_READ, g_nservers = 0;
    for (; servers[0]; servers += 2, g_nservers++) {
        snprintf(g_servers[g_nservers].address, sizeof g_servers[0].address, "%s", servers[0]);
        g_servers[g_nservers].official = servers[1][0] == '1';
    }
}
#endif

void net_answered(const char *base) {
    plat_lock(&g_lock);
    if (!strcmp(g_silent, base)) g_silent[0] = 0;
    plat_unlock(&g_lock);
}

static void pick_job(void *arg);

static void measure(void *arg) {   // how far the servers are
    (void)arg;
    static NetServer s[NET_SERVERS];
    const int n = net_servers(s, NET_SERVERS, NULL);
    int officials = 1;
    for (int i = 0; i < n && i < 20 && !atomic_load(&g_stop); i++) {
        if (officials && !s[i].official) {   // those were the first
            officials = 0, net_post(pick_job, NULL);
            if (!atomic_exchange(&g_everyone, 0)) break;
        }
        int ms = -1;
        for (int k = 0; k < 2; k++)   // the first one connects
            if (seatapi_ping(s[i].address, 1500, &ms).status / 100 != 2) {
                ms = -1;
                break;
            }
        plat_lock(&g_lock);
        for (int k = 0; k < g_nservers; k++)
            if (!strcmp(g_servers[k].address, s[i].address)) g_servers[k].ms = ms;
        plat_unlock(&g_lock);
    }
    plat_lock(&g_lock);   // in order once, at the end: the rows of the page don't jump about
    qsort(g_servers, (size_t)g_nservers, sizeof g_servers[0], nearer);
    plat_unlock(&g_lock);
    if (officials) net_post(pick_job, NULL);
    atomic_store(&g_measuring, 0);
}

static void follow_job(void *address);

// Where the player was to go, to a friend or as the game was started. Not taken: failed, the list can't be read; else it
// isn't in the list.
static void not_followed(const char *base, int failed) {
    char shown[128], text[256];
    snprintf(shown, sizeof shown, "%.120s", base);
    snprintf(text, sizeof text, failed ? mod_tr("spyagentmp.server.unchecked", "The server list can't be read to check %s, so nothing changed. Try again later.")
                                       : mod_tr("spyagentmp.server.unlisted", "%s isn't in the server list, so nothing changed. If you trust it, type it under Server."), shown);
    note_set(text, 1);   // the player may want to type the address
    mod_log("server: %s is not followed: %s", own_kind(base), failed ? "no server list" : "not in the server list");
}

// Which server of the list this address means, "" none. A friend with an earlier version may name the official server by an
// address that it had: it is the one that the list has now, when there is only one. (Called with g_lock.)
static void listed_as(const char *base, char *out, size_t cap) {
    const NetServer *only = NULL;
    int officials = 0;
    out[0] = 0;
    for (int i = 0; i < g_nservers; i++) {
        if (!strcmp(g_servers[i].address, base)) {
            snprintf(out, cap, "%s", base);
            return;
        }
        if (g_servers[i].official) only = &g_servers[i], officials++;
    }
    if (officials == 1 && own_older_official(base)) snprintf(out, cap, "%s", only->address);
}

static void on_listings(Infinity *inf, const InfinityEvent *e) {
    static InfinityListing all[NET_SERVERS];
    static NetServer fresh[NET_SERVERS];
    memset(all, 0, sizeof all);
    all[0].size = sizeof all[0];
    const int n = e->error ? 0 : infinity_listings(inf, all, NET_SERVERS);
    int k = 0;
    for (int i = 0; i < n && i < NET_SERVERS; i++) {
        NetServer *s = &fresh[k];
        if (all[i].kind != INFINITY_LISTING_SERVER || !seatapi_base(all[i].address, s->address, sizeof s->address)) continue;
        snprintf(s->name, sizeof s->name, "%s", all[i].name);
        s->players = all[i].players, s->max_players = all[i].max_players, s->official = all[i].official;
        s->ms = -1;
        k++;
    }
    plat_lock(&g_lock);
    g_list = e->error ? NET_LIST_FAILED : NET_LIST_READ;
    if (!e->error) {
        for (int i = 0; i < k; i++)
            for (int j = 0; j < g_nservers; j++)
                if (!strcmp(fresh[i].address, g_servers[j].address)) fresh[i].ms = g_servers[j].ms;
        memcpy(g_servers, fresh, (size_t)k * sizeof fresh[0]);
        g_nservers = k;
        qsort(g_servers, (size_t)k, sizeof g_servers[0], nearer);
    }
    char to[sizeof g_follow], there[sizeof g_follow];
    memcpy(to, g_follow, sizeof to);
    // right after the start the network may not be there yet: the list is asked for again for a little while
    enum { A_LITTLE = 10000, AGAIN = 2000 };
    if (to[0] && e->error && plat_ms() - g_follow_from < A_LITTLE) to[0] = 0, g_follow_again = plat_ms() + AGAIN;
    else g_follow[0] = 0;
    listed_as(to, there, sizeof there);
    plat_unlock(&g_lock);
    if (e->error) mod_log("infinity: the server list can't be read: %s", e->text);
    if (to[0] && there[0] && !e->error) net_post_text(follow_job, there);
    else if (to[0]) not_followed(to, e->error != 0);
    if (k && !atomic_exchange(&g_measuring, 1) && !plat_thread_start(measure, NULL)) atomic_store(&g_measuring, 0);
}

// How a server is chosen. By the mod itself: the first one; in place of one that is gone, for good; or only while the game
// runs. That fails in silence.
enum { LISTED, TYPED, FOLLOWS, FIRST, INSTEAD, STANDS_IN };

static int choose(const char *address, int how) {   // 1: it is the one in use now
    const int quiet = how >= FIRST;
    char base[256], here[256];
    SeatApiStatus st;
    memset(&st, 0, sizeof st);
    if (!seatapi_base(address, base, sizeof base)) {
        if (!quiet) net_note_set(mod_tr("spyagentmp.server.bad", "That isn't a server address."));
        return 0;
    }
    own_server(here, sizeof here);
    SyslinkView v;
    syslink_view(&v);
    const int stays = own_standing_in() && how == FOLLOWS && !strcmp(here, base);   // a friend is there: no choice of a server
    if (!strcmp(here, base) && v.state == SYSLINK_READY && (stays || !own_standing_in())) {
        if (!quiet) net_note_set(mod_tr("spyagentmp.server.here", "You are on that server already: look in Multiplayer, Infinity."));
        return 1;
    }
    if (v.room && strcmp(here, base)) {
        mod_log("server: %s is not taken during a match", own_kind(base));
        if (!quiet) net_note_set(mod_tr("spyagentmp.server.in_match", "You are in a match. Leave it first, then try again."));
        return 0;
    }
    SeatApiResult r = seatapi_status(base, &st);
    free(st.lobby_ca);
    if (r.status != 200 || !st.lobby[0]) {
        mod_log("server: %s is not taken (%d %s)", own_kind(base), r.status, r.code);
        if (!quiet) net_note_set(r.status ? mod_tr("spyagentmp.server.not_ours", "That server isn't one for this game.")
                                          : mod_tr("spyagentmp.server.offline", "No server answers there."));
        return 0;
    }
    if (!quiet) net_note_set(NULL);
    if (how == STANDS_IN) own_stand_in(base, st.identity);
    else if (!stays) own_select(base, st.identity, quiet ? OWN_SAID_NOBODY : how == TYPED ? OWN_SAID_TYPED : OWN_SAID_LIST);
    mod_log("server: %s (%s) is chosen", own_kind(base), st.name);
    mod_follow_name();
    syslink_wake();
    if ((how != FOLLOWS && how != INSTEAD && how != STANDS_IN) || !strcmp(here, base)) return 1;
    char text[256];
    snprintf(text, sizeof text, how == STANDS_IN ? mod_tr("spyagentmp.server.stands_in", "Your server doesn't answer. You play on %s for now.")
                                              : mod_tr("spyagentmp.server.moved", "You play on %s now."), st.name[0] ? st.name : base);
    net_note_set(text);
    return 1;
}
static void choose_job(void *address) { choose(address, LISTED); }
static void typed_job(void *address) { choose(address, TYPED); }
static void follow_job(void *address) { choose(address, FOLLOWS); }

void net_choose(const char *address, int typed) {
    plat_lock(&g_lock);
    g_follow[0] = 0;   // the last word counts
    plat_unlock(&g_lock);
    net_post_text(typed ? typed_job : choose_job, address);
}

static int answers(const char *base) {
    SeatApiStatus st;
    memset(&st, 0, sizeof st);
    const SeatApiResult r = seatapi_status(base, &st);
    free(st.lobby_ca);
    return r.status == 200;
}

// The list was read, and its official servers are measured. Whoever has no server yet gets the nearest official one that
// answers. For whoever has one that is neither in the list nor answers, it stands in while the game runs: that server may
// only be starting again. (For good, when nobody chose that one, or when it is the official server under an address that it
// had before.) Not for one that is to stay (own_chosen).
static void pick_job(void *arg) {
    (void)arg;
    static NetServer s[NET_SERVERS];   // the worker's only
    char here[256];
    own_server(here, sizeof here);
    const int chosen = own_chosen(), listed = here[0] ? net_listed(here) : -1, n = net_servers(s, NET_SERVERS, NULL);
    plat_lock(&g_lock);
    const int follows = g_follow[0] != 0, was_silent = here[0] && !strcmp(g_silent, here);
    plat_unlock(&g_lock);
    qsort(s, (size_t)n, sizeof s[0], nearer);   // (the list itself is put in order when all are measured)
    const int silent = was_silent && !answers(here);   // it may be back since
    const int wanted = chosen == OWN_NOT_CHOSEN ? listed != 1 || silent : chosen != OWN_KEPT && listed < 0 && silent;
    int officials = 0;
    net_list(&officials);
    const int for_good = !own_standing_in() && (chosen == OWN_FIRST || (officials == 1 && own_older_official(here)));
    const int how = chosen == OWN_NOT_CHOSEN ? FIRST : for_good ? INSTEAD : STANDS_IN;
    int taken = 0;
    if (wanted && !follows)
        for (int i = 0; i < n && i < 5 && s[i].official && !taken && !atomic_load(&g_stop); i++)
            if (!silent || strcmp(s[i].address, here)) taken = choose(s[i].address, how);
    // the next start may be without the list
    own_server(here, sizeof here);
    char was[256];
    const int known = mod_setting("official", was, sizeof was) && net_listed(was) == 1;
    if (here[0] && net_listed(here) == 1) {
        if (own_remember(here)) syslink_wake();
    }
    else if (!known && n && s[0].official) own_remember(s[0].address), syslink_wake();
}

// INFINITY_EV_PLAY: a friend's or an inviter's client named this address, or whoever started the game. It is anybody's, so
// it is taken only when Infinity lists it (on_listings goes on).
static void follow(Infinity *inf, const char *address) {
    char base[256], here[256];
    own_server(here, sizeof here);
    if (!seatapi_base(address, base, sizeof base) || !strcmp(here, base)) {
        plat_lock(&g_lock);
        g_follow[0] = 0;   // the last word counts
        plat_unlock(&g_lock);
        net_post_text(follow_job, address);   // which says so
        return;
    }
    plat_lock(&g_lock);
    snprintf(g_follow, sizeof g_follow, "%s", base);
    g_follow_from = plat_ms(), g_follow_again = 0;
    plat_unlock(&g_lock);
    infinity_browse(inf);   // the list, at most ten seconds old
}

// A list that never comes: nobody is moved minutes later. One that could not be read: again.
static void follow_ends(Infinity *inf) {
    enum { MOST = 30000 };
    char to[sizeof g_follow] = "";
    plat_lock(&g_lock);
    if (g_follow[0] && plat_ms() - g_follow_from > MOST) memcpy(to, g_follow, sizeof to), g_follow[0] = 0;
    const int again = g_follow[0] && g_follow_again && plat_ms() >= g_follow_again;
    if (again) g_follow_again = 0;
    plat_unlock(&g_lock);
    if (to[0]) not_followed(to, 1);
    if (again) infinity_browse(inf);
}

// ---- what Infinity tells
static void on_event(Infinity *inf, const InfinityEvent *e) {
    static uint32_t was = ~0u;
    switch (e->kind) {
    case INFINITY_EV_ACCOUNT: {
        InfinityAccount a = {.size = sizeof a};
        infinity_account(inf, &a);
        if (a.state != was) mod_log("infinity: account state %u%s%s", (unsigned)a.state, a.message[0] ? ": " : "", a.message);
        was = a.state;
        mod_follow_name();
        syslink_wake();
        count_waiting(inf);
        break;
    }
    case INFINITY_EV_INVITE: mod_log("infinity: %s invites you to play", e->name);   // and it is counted, as below
    // fall through
    case INFINITY_EV_FRIENDS: count_waiting(inf); break;
    case INFINITY_EV_LISTINGS: on_listings(inf, e); break;
    case INFINITY_EV_PASS:
        if (e->error) mod_log("infinity: no pass (%d)", (int)e->error);
        if (e->error && !strstr(e->text, "://")) {   // the reason, or only which server it is about
            plat_lock(&g_lock);
            snprintf(g_pass_why, sizeof g_pass_why, "%s", e->text);
            plat_unlock(&g_lock);
        }
        syslink_wake();
        break;
    case INFINITY_EV_PLAY:
        if (e->text[0]) follow(inf, e->text);
        else mod_log("infinity: asked to play in a room, which this game has none of");
        break;
    case INFINITY_EV_ASKED:
        if (e->text[0]) net_note_set(e->text);
        break;
    default: break;
    }
}

static void events(void *arg) {
    Infinity *inf = arg;
    while (!atomic_load(&g_stop)) {
        InfinityEvent e = {.size = sizeof e};
        while (infinity_poll(inf, &e)) {
            on_event(inf, &e);
            e.size = sizeof e;
        }
        follow_ends(inf);
        plat_sleep_ms(50);
    }
}

void net_start(void) {
    atomic_store(&g_stop, 0);
    g_jobs_there = plat_event_new(0);
    if (!g_jobs_there || !plat_thread_start(worker, NULL)) mod_log("net: no worker thread");

    char path[700];
#ifdef _WIN32
    snprintf(path, sizeof path, "%s/infinity.dll", mod_folder());
    for (char *c = path; *c; c++) if (*c == '/') *c = '\\';
#else
    snprintf(path, sizeof path, "%s/libinfinity.so", mod_folder());
#endif
    g_library = plat_dl_open(path);
    if (!infinity_load(g_library, plat_dl_sym)) {
        mod_log("infinity: its library is missing or too old (%lu): no Infinity account, friends or server list", plat_last_error());
        atomic_store(&g_missing, 1);
        return;
    }
    // A copy started with --instance N is another player's, with Infinity accounts of its own in its data folder, where 2.3.x
    // kept them too. Otherwise they are the user's, shared with the other Infinity games.
    if (mod_instance() > 0 && !plat_getenv("INFINITY_ACCOUNTS_DIR", NULL, 0)) plat_setenv("INFINITY_ACCOUNTS_DIR", mod_data());
    plat_mkdirs(mod_data());
    const InfinityConfig c = {.size = sizeof c, .app_key = SPYMP_APP_ID, .version = SPYMP_VERSION, .data_folder = mod_data(), .log = on_log};
    Infinity *inf = NULL;
    const int r = infinity_open(&c, &inf);
    if (r != INFINITY_OK) {
        mod_log("infinity: it could not start (%d)", r);
        atomic_store(&g_missing, 1);
        return;
    }
    infinity_browse(inf);   // which server is the official one, and whether the one in use is still listed
    atomic_store(&g_inf, inf);
    g_events = plat_thread_new(events, inf);
}

void net_stop(void) {
    atomic_store(&g_stop, 1);
    Infinity *inf = atomic_exchange(&g_inf, NULL);
    if (!inf) return;
    if (g_events) plat_thread_join(g_events);
    g_events = NULL;
    for (int t = 0; atomic_load(&g_users) && t < 500; t += 10) plat_sleep_ms(10);
    if (atomic_load(&g_users)) return;   // somebody is still in a call: the process ends without the goodbye
    infinity_playing_on(inf, NULL);
    infinity_close(inf);
}
