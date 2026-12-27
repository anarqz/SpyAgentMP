// The Online page over GoldenEye's menu rows (ge_plugin.h): see page.h.
//
// The game asks for the page's rows every frame it shows it (rows()), and tells a press (act()) or a typed text
// (field_set()) afterwards. The page is built anew each time: an element returns 1 in the build where it was pressed. So
// each element's id becomes its row's action number (a hash), a press is kept until the next build, and the element with
// that number answers 1 there. All of it runs on the game's menu thread.
//
// The rows are few (the game's page holds ten at full spacing, sixteen at most) and short (about 38 characters): paragraphs
// are wrapped into rows, what doesn't fit is a view of its own, and what the game cannot draw (pictures, QR codes, a
// policy's text) is left out: the sign-in address as text, the policy in the browser.
#include "page.h"

#include "infinity_load.h"
#include "infinity_page.h"
#include "infinity_product.h"
#include "infinity_report.h"
#include "infinity_update.h"
#include "mod.h"
#include "net.h"
#include "plat.h"
#include "seatapi.h"
#include "syslink.h"

#include "parts/src/os.h"   // infinity-sdk: a folder's files

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    ROWS_MAX = 13,   // the page's rows; the game adds Done, and sixteen is its most
    TEXT_MAX = 64,   // the game's custom strings hold 64 characters
    WRAP = 38,       // what fits on one line of the 4:3 page
};

typedef struct Build {
    GePluginRow *out;
    int n, max;
} Build;

enum { VIEW_MAIN, VIEW_MATCHES, VIEW_SERVERS, VIEW_FRIENDS, VIEW_ONE, VIEW_UPDATES, VIEW_BUG, VIEW_ABOUT };
static int g_view;                            // what the page shows
static int g_from;                            // the first entry of a list that is longer than the page
static char g_text[ROWS_MAX][2][TEXT_MAX];    // the rows' strings, valid until the next rows()
static int g_pressed;                         // the action pressed since the last build; 0 none
static int g_field_action;                    // a FIELD row's new text since the last build
static char g_field_text[256];
static uint64_t g_last_build;                 // plat_ms of the last build; long ago: the page was opened again

static void show(int view) {
    if (g_view == VIEW_SERVERS || !net_note_kept()) net_note_set(NULL);
    g_view = view, g_from = 0;
}

static int action_of(const char *id, const char *suffix) {
    uint32_t h = 2166136261u;
    for (const char *s = id; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    for (const char *s = suffix; s && *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return (int)((h & 0x7FFFFFFFu) | 1u);
}

// How many bytes of s are whole characters when it is cut after n.
static size_t whole(const char *s, size_t n) {
    size_t at = n;
    while (at > 0 && ((unsigned char)s[at] & 0xC0) == 0x80) at--;
    return at ? at : n;
}
static void copy_text(char out[TEXT_MAX], const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n >= TEXT_MAX) n = whole(s, TEXT_MAX - 1);
    if (n) memcpy(out, s, n);
    out[n] = 0;
}

// A row; label and value are copied (cut to what the game draws). NULL when the page is full.
static GePluginRow *add(Build *b, int kind, const char *label, const char *value, int action) {
    if (b->n >= b->max || b->n >= ROWS_MAX) return NULL;
    const int i = b->n++;
    copy_text(g_text[i][0], label);
    copy_text(g_text[i][1], value);
    GePluginRow *r = &b->out[i];
    memset(r, 0, sizeof *r);
    r->kind = kind;
    r->label = g_text[i][0];
    r->value = value && value[0] ? g_text[i][1] : NULL;
    r->action = action;
    return r;
}

// A paragraph as rows of at most WRAP characters, broken at spaces and line ends (a word longer than a row, an address, is
// split across rows), every row with action (0: none), and no more than most rows.
static void add_wrapped(Build *b, int kind, const char *text, int action, int most) {
    const char *s = text ? text : "";
    for (int rows = 0; rows < most; rows++) {
        char line[WRAP + 8];
        s += strspn(s, " \r\n");
        if (!*s) return;
        const size_t len = strcspn(s, "\r\n");
        size_t cut = len;
        if (len > WRAP) {
            cut = WRAP;
            while (cut > 0 && s[cut] != ' ') cut--;
            if (cut == 0) {   // one long word: an address breaks after a '/', anything else where the row ends
                cut = WRAP;
                while (cut > 1 && s[cut - 1] != '/') cut--;
                if (cut <= 1) cut = whole(s, WRAP);
            }
        }
        const int more = rows == most - 1 && s[cut + strspn(s + cut, " \r\n")];
        snprintf(line, sizeof line, "%.*s%s", (int)(more && cut > WRAP - 3 ? whole(s, WRAP - 3) : cut), s, more ? "..." : "");
        if (!add(b, kind, line, NULL, action)) return;
        s += cut;
    }
}
static void say(Build *b, int kind, const char *text) { add_wrapped(b, kind, text, 0, ROWS_MAX); }

static int pressed(int action) {
    if (!action || g_pressed != action) return 0;
    g_pressed = 0;
    return 1;
}

// An action row; 1 in the build after it was pressed.
static int act_row(Build *b, const char *label, const char *value, const char *id) {
    const int action = action_of(id, NULL);
    add(b, GE_ROW_ACTION, label, value, action);
    return pressed(action);
}
static int back_row(Build *b, const char *id) { return act_row(b, mod_tr("spyagentmp.sl.back", "Back"), NULL, id); }

// A text field; 1 in the build after the player ended typing, with the text in buf.
static int field_row(Build *b, const char *id, const char *label, char *buf, int cap, int flags, int most) {
    const int action = action_of(id, NULL), got = g_field_action == action;
    if (got) {
        snprintf(buf, (size_t)cap, "%s", g_field_text);
        g_field_action = 0;
    }
    char shown[TEXT_MAX];
    snprintf(shown, sizeof shown, "%.60s:", label ? label : "");
    GePluginRow *r = add(b, GE_ROW_FIELD, shown, buf, action);
    if (r) r->flags = flags, r->max_len = most < cap - 1 ? most : cap - 1;
    return got;
}

// A question: in place of a dialog, which the game has none of, its text, then yes and Cancel. 1 yes, -1 no, 0 no answer yet.
static int question(Build *b, const char *id, const char *text, const char *yes) {
    const int y = action_of(id, ".yes"), n = action_of(id, ".no");
    say(b, GE_ROW_WARN, text);
    // the row that led here may still be above it, with the same word
    char sure[TEXT_MAX];
    snprintf(sure, sizeof sure, mod_tr("spyagentmp.yes", "Yes, %c%.50s"), yes[0] >= 'A' && yes[0] <= 'Z' ? yes[0] + 32 : yes[0], yes[0] ? yes + 1 : "");
    add(b, GE_ROW_ACTION, sure, NULL, y);
    add(b, GE_ROW_ACTION, mod_tr("spyagentmp.cancel", "Cancel"), NULL, n);
    return pressed(y) ? 1 : pressed(n) ? -1 : 0;
}

static char g_seen[256];   // the note that was shown last
static int note_rows(Build *b, int most) {   // returns how many
    const int before = b->n;
    if (net_note(g_seen, sizeof g_seen)) add_wrapped(b, GE_ROW_WARN, g_seen, 0, most);
    return b->n - before;
}

// The table of infinity_load.h is each source file's own. Between hold() and net_release() Infinity stays open.
static Infinity *hold(void) {
    static int loaded;
    Infinity *inf = net_hold();
    if (inf && !loaded && !(loaded = infinity_load(net_library(), plat_dl_sym))) {
        net_release();
        return NULL;
    }
    return inf;
}

// ---- the account: Infinity's page (infinity-sdk/parts), in the game's rows
#define B ((Build *)user)
static void p_heading(void *user, const char *text) { add(B, GE_ROW_HEADER, text, NULL, 0); }
static void p_text(void *user, uint32_t tone, const char *text) {
    say(B, tone == INFINITY_TONE_WARN || tone == INFINITY_TONE_ERROR ? GE_ROW_WARN : GE_ROW_INFO, text);
}
static void p_busy(void *user, const char *text) { say(B, GE_ROW_INFO, text); }
static int p_button(void *user, const char *id, const char *label, uint32_t style, uint32_t enabled) {
    (void)style;
    if (enabled) return act_row(B, label, NULL, id);
    add(B, GE_ROW_INFO, label, NULL, 0);
    return 0;
}
static void p_field(void *user, const char *id, const char *label, const char *hint, char *text, uint32_t cap) {
    (void)hint;
    field_row(B, id, label, text, (int)cap, 0, SEATAPI_NAME_MAX);
}
static int p_ask(void *user, const char *id, const char *text, const char *yes, uint32_t style) {
    (void)style;
    return question(B, id, text, yes);
}
static int p_open_url(void *user, const char *url) { return (void)user, plat_open_url(url); }
#undef B

static void missing_rows(Build *b) {
    say(b, GE_ROW_WARN, mod_tr("spyagentmp.infinity.missing", "A part of the mod is missing (Infinity's library). Install the mod again to sign in."));
}

// 1: the page is the sign-in's alone now.
static int infinity_rows(Build *b, int opened) {
    Infinity *inf = hold();
    if (!inf) {
        missing_rows(b);
        return 0;
    }
    const InfinityPageUi ui = {
        .size = sizeof ui, .opened = (uint32_t)opened, .user = b,
        .heading = p_heading, .text = p_text, .busy = p_busy, .button = p_button, .field = p_field, .ask = p_ask, .open_url = p_open_url,
    };
    InfinityAccount a = {.size = sizeof a};
    infinity_account(inf, &a);
    infinity_page(inf, &ui);
    if (a.state == INFINITY_ACCOUNT_HELD) say(b, GE_ROW_INFO, mod_tr("spyagentmp.infinity.held", "Signing out and in again may help."));
    net_release();
    return a.state == INFINITY_SIGN_IN_OPEN || a.state == INFINITY_CHOOSE_NAME;
}

// A server with name-and-PIN accounts of its own.
static void own_rows(Build *b, const char *server, int opened) {
    static char name[SEATAPI_NAME_MAX + 1], pin[SEATAPI_PIN_LEN + 1];
    static int leaving;
    OwnAccount a;
    if (opened) name[0] = 0, memset(pin, 0, sizeof pin), leaving = 0;
    if (!own_read(server, &a)) {
        add(b, GE_ROW_HEADER, mod_tr("spyagentmp.own.title", "Your gamertag on this server"), NULL, 0);
        say(b, GE_ROW_INFO, mod_tr("spyagentmp.own.about", "This server has accounts of its own. Don't use your Infinity PIN here."));
        field_row(b, "own.name", mod_tr("spyagentmp.own.gamertag", "Gamertag"), name, (int)sizeof name, 0, SEATAPI_NAME_MAX);
        field_row(b, "own.pin", mod_tr("spyagentmp.own.pin", "PIN"), pin, (int)sizeof pin, GE_FIELD_DIGITS | GE_FIELD_PASSWORD, SEATAPI_PIN_LEN);
        if (own_busy()) {
            add(b, GE_ROW_INFO, mod_tr("spyagentmp.sl.busy", "One moment..."), NULL, 0);
            return;
        }
        const int in = act_row(b, mod_tr("spyagentmp.own.sign_in", "Sign in"), NULL, "own.in");
        const int make = act_row(b, mod_tr("spyagentmp.own.create", "Make a new gamertag"), NULL, "own.new");
        if (in || make) own_sign_in(server, name, pin, make), memset(pin, 0, sizeof pin);
        return;
    }
    char new_pin[8];
    add(b, GE_ROW_HEADER, a.name, NULL, 0);
    if (own_new_pin(server, new_pin)) {
        add(b, GE_ROW_INFO, mod_tr("spyagentmp.own.your_pin", "Your PIN"), new_pin, 0);
        say(b, GE_ROW_WARN, mod_tr("spyagentmp.own.keep_pin", "Write it down: another PC asks for it."));
    }
    if (!a.consent) {
        own_policy(server);
        say(b, GE_ROW_INFO, mod_tr("spyagentmp.own.consent", "The server keeps your gamertag and the matches you host while they are open."));
        if (act_row(b, mod_tr("spyagentmp.own.policy", "Read the privacy policy"), NULL, "own.policy")) {
            char url[300];
            snprintf(url, sizeof url, "%s/privacy", server);
            plat_open_url(url);
        }
        if (own_busy()) add(b, GE_ROW_INFO, mod_tr("spyagentmp.sl.busy", "One moment..."), NULL, 0);
        else if (act_row(b, mod_tr("spyagentmp.own.accept", "I am 18 or older, and I accept it"), NULL, "own.accept")) own_accept(server);
    }
    if (!leaving && act_row(b, mod_tr("spyagentmp.own.sign_out", "Sign out"), NULL, "own.out")) leaving = 1;
    if (leaving) {
        const int r = question(b, "own.out", mod_tr("spyagentmp.own.sign_out_q", "Sign out on this PC? Sign in again with the PIN."), mod_tr("spyagentmp.own.sign_out", "Sign out"));
        if (r) leaving = 0;
        if (r == 1) own_forget(server);
    }
    memset(&a, 0, sizeof a);
}

// ---- System Link matches: on a game without Multiplayer > Infinity
static int g_has_matches = 1;
void spymp_page_matches(int on) { g_has_matches = on; }

static const char *link_text(int link) {
    switch (link) {
    case SYSLINK_LINK_CONNECTING: return mod_tr("spyagentmp.sl.connecting", "connecting...");
    case SYSLINK_LINK_DIRECT: return mod_tr("spyagentmp.sl.direct", "direct");
    case SYSLINK_LINK_RELAY: return mod_tr("spyagentmp.sl.relay", "relayed");
    case SYSLINK_LINK_FAILED: return mod_tr("spyagentmp.sl.failed", "no connection");
    default: return "";
    }
}

static void matches_rows(Build *b) {
    SyslinkView v;
    syslink_view(&v);
    syslink_watch();
    add(b, GE_ROW_HEADER, mod_tr("spyagentmp.sl.title", "System Link online"), NULL, 0);
    if (v.state != SYSLINK_READY && !v.room) {
        say(b, v.state == SYSLINK_SEATING ? GE_ROW_INFO : GE_ROW_WARN, v.note);
    } else if (v.room) {
        char line[TEXT_MAX];
        snprintf(line, sizeof line, mod_tr("spyagentmp.sl.in", "%s's match"), v.host);
        add(b, GE_ROW_INFO, line, NULL, 0);
        for (int s = 1; s <= SYSLINK_SLOTS; s++) {
            const SyslinkMember *m = &v.members[s - 1];
            if (!m->name[0]) continue;
            add(b, GE_ROW_INFO, m->name, s == v.slot ? mod_tr("spyagentmp.sl.you", "you") : link_text(m->link), 0);
        }
        say(b, GE_ROW_INFO, mod_tr("spyagentmp.sl.hint", "Now choose System Link in Multiplayer: the match plays over the internet."));
        if (act_row(b, mod_tr("spyagentmp.sl.leave", "Leave match"), NULL, "sl.leave")) syslink_leave();
    } else {
        if (v.error[0]) add_wrapped(b, GE_ROW_WARN, v.error, 0, 2);
        if (act_row(b, mod_tr("spyagentmp.sl.host", "Host a match"), NULL, "sl.host")) syslink_host();
        if (!v.listed) add(b, GE_ROW_INFO, mod_tr("spyagentmp.sl.listing", "Looking for matches..."), NULL, 0);
        else if (!v.nrooms) add(b, GE_ROW_INFO, mod_tr("spyagentmp.sl.none", "No open matches."), NULL, 0);
        for (int i = 0; i < v.nrooms && b->n < ROWS_MAX - 2; i++) {
            char id[32], label[TEXT_MAX], value[16];
            snprintf(id, sizeof id, "sl.room.%u", (unsigned)v.rooms[i].id);
            snprintf(label, sizeof label, mod_tr("spyagentmp.sl.room", "Join %s"), v.rooms[i].host);
            snprintf(value, sizeof value, "%d/%d", v.rooms[i].players, SYSLINK_SLOTS);
            if (act_row(b, label, value, id)) syslink_join(v.rooms[i].id);
        }
    }
    if (v.busy) add(b, GE_ROW_INFO, mod_tr("spyagentmp.sl.busy", "One moment..."), NULL, 0);
    if (back_row(b, "sl.back")) show(VIEW_MAIN);
}

// ---- lists longer than the page: rows of them from g_from on, and a row for the rest
static int list_window(int n, int most) {   // how many rows of entries there are
    if (g_from >= n) g_from = 0;
    return n - g_from < most ? n - g_from : most;
}
static void more_row(Build *b, int n, int most) {
    if (n <= most) return;
    char at[32];
    snprintf(at, sizeof at, "%d-%d of %d", g_from + 1, g_from + most < n ? g_from + most : n, n);
    if (act_row(b, mod_tr("spyagentmp.more", "More..."), at, "list.more")) g_from = g_from + most < n ? g_from + most : 0;
}

// ---- the server
static void server_shown(char *out, size_t cap) {   // the name of the one in use, else its address without the scheme
    char base[256];
    SyslinkView v;
    syslink_view(&v);
    own_server(base, sizeof base);
    const char *host = strstr(base, "://");
    snprintf(out, cap, "%s", !base[0] ? mod_tr("spyagentmp.server.none", "None yet") : v.server[0] ? v.server : host ? host + 3 : base);
}

static void server_rows(Build *b) {
    static NetServer list[NET_SERVERS];
    static char typed[256];
    char base[256], name[64];
    int failed = 0;
    net_look();
    own_server(base, sizeof base);
    server_shown(name, sizeof name);
    add(b, GE_ROW_HEADER, mod_tr("spyagentmp.server.title", "Server"), NULL, 0);
    add(b, GE_ROW_INFO, name, base[0] ? mod_tr("spyagentmp.server.used", "in use") : NULL, 0);
    const int note = note_rows(b, 5), most = note > 3 ? 8 - note : 5;
    const int n = net_servers(list, NET_SERVERS, &failed), rows = list_window(n, most);
    if (!n) say(b, GE_ROW_INFO, failed || net_missing() ? mod_tr("spyagentmp.server.list_failed", "The server list can't be read right now.")
                                                        : mod_tr("spyagentmp.server.looking", "Looking for servers..."));
    for (int i = g_from; i < g_from + rows; i++) {
        char value[48], ms[16] = "", label[32];
        copy_text(name, list[i].name);
        snprintf(label, sizeof label, "%.*s", (int)(strlen(name) > 20 ? whole(name, 20) : strlen(name)), name);
        if (list[i].ms >= 0) snprintf(ms, sizeof ms, " %d ms", list[i].ms);
        snprintf(value, sizeof value, "%s%u/%u%s", list[i].official ? "* " : "", (unsigned)list[i].players, (unsigned)list[i].max_players, ms);
        if (!strcmp(list[i].address, base) && !own_standing_in()) add(b, GE_ROW_INFO, label, value, 0);
        else if (act_row(b, label, value, list[i].address)) net_choose(list[i].address, 0);
    }
    more_row(b, n, most);
    if (field_row(b, "server.address", mod_tr("spyagentmp.server.address", "Address"), typed, (int)sizeof typed, GE_FIELD_ADDRESS, TEXT_MAX - 1) && typed[0]) net_choose(typed, 1);
    if (back_row(b, "server.back")) show(VIEW_MAIN);
}

// ---- friends, requests and invitations
enum { FRIENDS = 200, INVITES = 8, ONE_INVITE = 100 /* else an INFINITY_FRIEND_* */ };
typedef struct Entry {
    uint32_t kind;
    int joinable;
    char name[32], id[64], text[TEXT_MAX];   // id: what infinity_join takes
} Entry;
static Entry g_one;                            // whom VIEW_ONE is about
static int g_removing;

static const char *kind_text(const Entry *e) {
    switch (e->kind) {
    case ONE_INVITE: return mod_tr("spyagentmp.fr.invites", "invites you");
    case INFINITY_FRIEND_ASKS_YOU: return mod_tr("spyagentmp.fr.asks", "wants to be friends");
    case INFINITY_FRIEND_ASKED: return mod_tr("spyagentmp.fr.asked", "asked");
    case INFINITY_FRIEND_PLAYING: return e->joinable ? mod_tr("spyagentmp.fr.here", "plays this game") : mod_tr("spyagentmp.fr.playing", "playing");
    case INFINITY_FRIEND_ONLINE: return mod_tr("spyagentmp.fr.online", "online");
    default: return mod_tr("spyagentmp.fr.offline", "offline");
    }
}

// Everybody there is to show, invitations first. -1: nobody is signed in.
static int entries(Infinity *inf, const char *own, const Entry **out) {
    static Entry all[FRIENDS + INVITES];
    int n = 0;
    if (own) {
        static ModFriend f[FRIENDS];
        OwnAccount a;
        const int in = own_read(own, &a) && a.consent;
        memset(&a, 0, sizeof a);
        if (!in) return -1;
        const int k = own_friends(own, f, FRIENDS);
        for (int i = 0; i < k; i++) {
            Entry *e = &all[n++];
            memset(e, 0, sizeof *e);
            e->kind = f[i].state;
            snprintf(e->name, sizeof e->name, "%s", f[i].name);
            snprintf(e->text, sizeof e->text, "%s", f[i].game);
        }
    } else {
        static InfinityFriend f[FRIENDS];
        InfinityInvite v[INVITES];
        if (!net_player(NULL, 0, NULL, 0)) return -1;
        memset(f, 0, sizeof f), memset(v, 0, sizeof v);
        f[0].size = sizeof f[0], v[0].size = sizeof v[0];
        const int invites = infinity_invites(inf, v, INVITES), k = infinity_friends(inf, f, FRIENDS);
        for (int i = 0; i < invites && i < INVITES; i++) {
            Entry *e = &all[n++];
            memset(e, 0, sizeof *e);
            e->kind = ONE_INVITE;
            snprintf(e->name, sizeof e->name, "%s", v[i].from);
            snprintf(e->id, sizeof e->id, "%s", v[i].id);
            copy_text(e->text, v[i].text);
        }
        for (int i = 0; i < k && i < FRIENDS; i++) {
            Entry *e = &all[n++];
            memset(e, 0, sizeof *e);
            e->kind = f[i].state, e->joinable = f[i].joinable != 0;
            snprintf(e->name, sizeof e->name, "%s", f[i].name);
            snprintf(e->id, sizeof e->id, "%s", f[i].join);
            copy_text(e->text, f[i].game);
        }
    }
    *out = all;
    return n;
}

static void friends_rows(Build *b, Infinity *inf, const char *own) {
    static char wanted[SEATAPI_NAME_MAX + 1];
    const Entry *all = NULL;
    add(b, GE_ROW_HEADER, mod_tr("spyagentmp.fr.title", "Friends"), NULL, 0);
    const int n = entries(inf, own, &all);
    if (n < 0) {
        say(b, GE_ROW_INFO, mod_tr("spyagentmp.fr.sign_in", "Sign in first."));
    } else {
        const int note = note_rows(b, 5), most = note > 2 ? 9 - note : 7;
        if (!n) add(b, GE_ROW_INFO, mod_tr("spyagentmp.fr.none", "No friends yet."), NULL, 0);
        const int rows = list_window(n, most);
        for (int i = g_from; i < g_from + rows; i++) {
            char id[128];
            snprintf(id, sizeof id, "fr.%u.%s.%s", (unsigned)(all[i].kind == ONE_INVITE), all[i].name, all[i].kind == ONE_INVITE ? all[i].id : "");
            if (act_row(b, all[i].name, kind_text(&all[i]), id)) {
                g_one = all[i], g_removing = 0;
                show(VIEW_ONE);
            }
        }
        more_row(b, n, most);
        if (field_row(b, "fr.add", mod_tr("spyagentmp.fr.add", "Add a friend"), wanted, (int)sizeof wanted, 0, SEATAPI_NAME_MAX) && wanted[0]) {
            if (own) own_friend(own, wanted, 1);
            else if (infinity_friend_add(inf, wanted) < 0) net_note_set(mod_tr("spyagentmp.own.name_rule", "3 to 16 letters, digits, _ or -."));
            wanted[0] = 0;
        }
    }
    if (back_row(b, "fr.back")) show(VIEW_MAIN);
}

static void unfriend(Infinity *inf, const char *own) {
    if (own) own_friend(own, g_one.name, 0);
    else infinity_friend_remove(inf, g_one.name);
}

static void one_rows(Build *b, Infinity *inf, const char *own) {
    const Entry *all = NULL;
    const int n = entries(inf, own, &all);
    int there = 0;
    for (int i = 0; i < n && !there; i++)
        if ((all[i].kind == ONE_INVITE) == (g_one.kind == ONE_INVITE) && !strcmp(all[i].name, g_one.name) &&
            (g_one.kind != ONE_INVITE || !strcmp(all[i].id, g_one.id))) g_one = all[i], there = 1;
    int done = !there;   // the invitation lapsed, or somebody else ended it
    add(b, GE_ROW_HEADER, g_one.name, NULL, 0);
    add(b, GE_ROW_INFO, kind_text(&g_one), g_one.text, 0);
    SyslinkView v;
    syslink_view(&v);
    if (g_one.kind == ONE_INVITE) {
        if (act_row(b, mod_tr("spyagentmp.fr.join", "Join"), NULL, "one.join")) infinity_join(inf, g_one.id), done = 1;   // INFINITY_EV_PLAY names the server
        if (act_row(b, mod_tr("spyagentmp.fr.decline", "Decline"), NULL, "one.no")) infinity_invite_dismiss(inf, g_one.id), done = 1;
    } else if (g_one.kind == INFINITY_FRIEND_ASKS_YOU) {
        if (act_row(b, mod_tr("spyagentmp.fr.accept", "Accept"), NULL, "one.yes")) {
            if (own) own_friend(own, g_one.name, 1);
            else infinity_friend_add(inf, g_one.name);
            done = 1;
        }
        if (act_row(b, mod_tr("spyagentmp.fr.decline", "Decline"), NULL, "one.no")) unfriend(inf, own), done = 1;
    } else if (g_one.kind == INFINITY_FRIEND_ASKED) {
        if (act_row(b, mod_tr("spyagentmp.fr.take_back", "Take the request back"), NULL, "one.no")) unfriend(inf, own), done = 1;
    } else {
        if (g_one.joinable && act_row(b, mod_tr("spyagentmp.fr.join", "Join"), NULL, "one.join")) infinity_join(inf, g_one.id), done = 1;
        if (!own && !g_one.joinable && g_one.kind != INFINITY_FRIEND_OFFLINE && v.state == SYSLINK_READY &&
            act_row(b, mod_tr("spyagentmp.fr.invite", "Invite to your server"), NULL, "one.invite")) infinity_invite(inf, g_one.name), done = 1;
        if (!g_removing && act_row(b, mod_tr("spyagentmp.fr.remove", "Remove"), NULL, "one.remove")) g_removing = 1;
        if (g_removing) {
            const int r = question(b, "one.remove", mod_tr("spyagentmp.fr.remove_q", "Remove from your friends?"), mod_tr("spyagentmp.fr.remove", "Remove"));
            if (r) g_removing = 0;
            if (r == 1) unfriend(inf, own), done = 1;
        }
    }
    if (back_row(b, "one.back") || done) show(VIEW_FRIENDS);
}

static void people_rows(Build *b, int one) {
    char base[256];
    const int own = own_server(base, sizeof base);
    Infinity *inf = own ? NULL : hold();
    if (!own && !inf) {
        missing_rows(b);
        if (back_row(b, "fr.back")) show(VIEW_MAIN);
        return;
    }
    if (one) one_rows(b, inf, own ? base : NULL);
    else friends_rows(b, inf, own ? base : NULL);
    if (inf) net_release();
}

// ---- updates (infinity-sdk/parts): the game can't be ended from here, so a new version is put in place at once, and the
// game's next start runs it
static void on_update_log(void *user, const char *line) { (void)user, mod_log("%s", line); }

void spymp_page_start(void) {
    char channel[16];
    const int trials = mod_setting("update_channel", channel, sizeof channel) && !strcmp(channel, "alpha");
    const InfinityUpdateConfig c = {
        .size = sizeof c, .flags = INFINITY_UPDATE_ASK | (trials ? INFINITY_UPDATE_TRIALS : 0), .version = SPYMP_VERSION,
        .mod_folder = mod_folder(), .data_folder = mod_data(), .log = on_update_log,
    };
    if (!infinity_update_open(&c)) mod_log("update: it could not start");
}

static void update_rows(Build *b) {
    static InfinityUpdate u;
    char line[TEXT_MAX * 2];
    memset(&u, 0, sizeof u);
    u.size = sizeof u;
    infinity_update_state(&u);
    add(b, GE_ROW_HEADER, mod_tr("spyagentmp.up.title", "Updates"), NULL, 0);
    add(b, GE_ROW_INFO, "SpyAgentMP", SPYMP_VERSION, 0);
    if (u.checking) {
        add(b, GE_ROW_INFO, mod_tr("spyagentmp.up.checking", "Looking for a newer version..."), NULL, 0);
    } else if (u.state == INFINITY_UPDATE_DEVELOPMENT) {
        say(b, GE_ROW_INFO, mod_tr("spyagentmp.up.dev", "A development build: there is nothing to compare."));
    } else if (u.state == INFINITY_UPDATE_CURRENT) {
        add(b, GE_ROW_INFO, mod_tr("spyagentmp.up.current", "This is the newest version."), NULL, 0);
    } else if (u.state == INFINITY_UPDATE_FAILED) {
        add_wrapped(b, GE_ROW_WARN, u.error, 0, 6);
    } else if (u.state == INFINITY_UPDATE_AVAILABLE) {
        snprintf(line, sizeof line, mod_tr("spyagentmp.up.available", "%s is there."), u.latest);
        add(b, GE_ROW_WARN, line, NULL, 0);
        add_wrapped(b, GE_ROW_INFO, u.notes, 0, 4);
        if (u.can_install) {
            if (act_row(b, mod_tr("spyagentmp.up.install", "Install it (the next start runs it)"), NULL, "up.install")) infinity_update_install();
        } else say(b, GE_ROW_INFO, mod_tr("spyagentmp.up.by_hand", "Get it from the mod's page on GitHub (About, Source)."));
    } else if (u.state == INFINITY_UPDATE_STARTED) {
        snprintf(line, sizeof line, mod_tr("spyagentmp.up.started", "Installing %s..."), u.latest);
        add(b, GE_ROW_INFO, line, NULL, 0);
    } else if (u.state == INFINITY_UPDATE_INSTALLED) {
        snprintf(line, sizeof line, mod_tr("spyagentmp.up.installed", "%s is installed: the game's next start runs it."), u.latest);
        say(b, GE_ROW_WARN, line);
    }
    if (!u.checking && u.state != INFINITY_UPDATE_STARTED && u.state != INFINITY_UPDATE_INSTALLED && u.state != INFINITY_UPDATE_DEVELOPMENT) {
        if (act_row(b, mod_tr("spyagentmp.up.check", "Look now"), NULL, "up.check")) infinity_update_check();
        if (act_row(b, mod_tr("spyagentmp.up.trials", "Release candidates too"), u.trials ? mod_tr("spyagentmp.on", "on") : mod_tr("spyagentmp.off", "off"), "up.trials")) {
            mod_setting_set("update_channel", u.trials ? "stable" : "alpha");
            infinity_update_trials(!u.trials);
        }
    }
    if (back_row(b, "up.back")) show(VIEW_MAIN);
}

// ---- a bug report (infinity-sdk/parts): a zip on the player's desktop, with the game's logs, which hold the mod's lines.
// Players put it into a public issue: only logs of this version go in (2.3.x wrote the other players' addresses), and only
// copies without addresses, as the game and other mods write there too.
enum { BUG_NONE, BUG_RUNNING, BUG_DONE };
static atomic_int g_bug_state;
static InfinityReport g_bug;

enum { BUG_LOGS = 32 };   // the game keeps 20
static int newer(const void *x, const void *y) {
    const InfpOsDirEntry *a = x, *b = y;
    return a->mtime < b->mtime ? 1 : a->mtime > b->mtime ? -1 : strcmp(b->name, a->name);
}

// The copies, in the mod's own data folder until the zip is made. Returns how many.
typedef struct BugCopy { char path[700], name[300]; } BugCopy;
static int bug_copies(const char *logs, BugCopy *c) {
    enum { DIR_MOST = 256 };
    char from[1000];
    int n = 0;
    InfpOsDirEntry *e = malloc(DIR_MOST * sizeof *e);
    const int count = e ? infp_os_list_dir(logs, e, DIR_MOST) : 0;
    if (count > 0) qsort(e, (size_t)count, sizeof *e, newer);
    for (int i = 0; i < count && n < BUG_LOGS; i++) {
        if (e[i].dir || strncmp(e[i].name, "ge_", 3)) continue;
        snprintf(from, sizeof from, "%s/%s", logs, e[i].name);
        snprintf(c[n].path, sizeof c[n].path, "%s/bug-%d.log", mod_data(), n);
        snprintf(c[n].name, sizeof c[n].name, "logs/%s", e[i].name);
        n += mod_clean_copy(from, c[n].path, "SpyAgentMP " SPYMP_VERSION " on GoldenEye");
    }
    free(e);
    snprintf(from, sizeof from, "%s/../../.spyagentmp-update/updater.log", mod_folder());
    snprintf(c[n].path, sizeof c[n].path, "%s/bug-updater.log", mod_data());
    snprintf(c[n].name, sizeof c[n].name, "updater.log");
    return n + mod_clean_copy(from, c[n].path, NULL);
}

static void bug_job(void *arg) {
    (void)arg;
    static BugCopy copies[BUG_LOGS + 1];   // the worker's only
    InfinityReportFile files[BUG_LOGS + 1];
    char base[256], logs[700], facts[600];
    OwnAccount own;
    SyslinkView v;
    own_server(base, sizeof base);
    own_read(base, &own);
    syslink_view(&v);
    snprintf(logs, sizeof logs, "%s/../../runtime/logs", mod_folder());
    const int n = bug_copies(logs, copies);
    for (int i = 0; i < n; i++) files[i] = (InfinityReportFile){copies[i].path, copies[i].name, INFINITY_REPORT_IF_ROOM};
    char note[sizeof v.note * 2];
    mod_clean(v.note, note, sizeof note);
    snprintf(facts, sizeof facts, "Game: GoldenEye 007 XBLA PC %s\nServer: %s\nOnline: %d %s\nIn a match: %s", mod_game_version(), own_kind(base), v.state, note, v.room ? "yes" : "no");
    const char *const secrets[] = {own.pin};
    const InfinityReportConfig c = {
        .size = sizeof c, .file_count = (uint32_t)n, .id = "spyagentmp", .name = "SpyAgentMP", .version = SPYMP_VERSION,
        .issues = "https://github.com/" INFINITY_PRODUCT_REPO "/issues/new?template=bug_report.yml", .facts = facts,
        .secrets = secrets, .secret_count = own.pin[0] ? 1 : 0, .files = files, .folder = logs,
    };
    memset(&g_bug, 0, sizeof g_bug);
    g_bug.size = sizeof g_bug;
    if (!infinity_report_make(&c, &g_bug)) mod_log("bug report: %s", g_bug.error);
    for (int i = 0; i < n; i++) infp_os_remove(copies[i].path);
    memset(&own, 0, sizeof own);
    atomic_store(&g_bug_state, BUG_DONE);
}
static void bug_open_job(void *arg) { (void)arg, infinity_report_open(&g_bug); }

static void bug_rows(Build *b) {
    const int state = atomic_load(&g_bug_state);
    add(b, GE_ROW_HEADER, mod_tr("spyagentmp.bug.title", "Report a bug"), NULL, 0);
    if (state == BUG_RUNNING) {
        add(b, GE_ROW_INFO, mod_tr("spyagentmp.sl.busy", "One moment..."), NULL, 0);
    } else if (state == BUG_DONE && g_bug.zip[0]) {
        const char *name = g_bug.zip;
        for (const char *c = name; *c; c++) if (*c == '/' || *c == '\\') name = c + 1;
        say(b, GE_ROW_INFO, g_bug.on_desktop ? mod_tr("spyagentmp.bug.desktop", "It is on your desktop:") : mod_tr("spyagentmp.bug.folder", "It is in the game's folder of logs:"));
        say(b, GE_ROW_INFO, name);
        say(b, GE_ROW_INFO, mod_tr("spyagentmp.bug.next", "Drag it into the form that opens in your browser. Nothing is sent by itself."));
        if (act_row(b, mod_tr("spyagentmp.bug.open", "Open the form"), NULL, "bug.open")) net_post(bug_open_job, NULL);
    } else {
        say(b, GE_ROW_INFO, mod_tr("spyagentmp.bug.about", "Puts this version's logs into one file on your desktop: no PIN, pass or IP address, but players' gamertags. Nothing is sent by itself."));
        if (state == BUG_DONE) add_wrapped(b, GE_ROW_WARN, g_bug.error, 0, 3);
        if (act_row(b, mod_tr("spyagentmp.bug.make", "Make the report"), NULL, "bug.make")) {
            atomic_store(&g_bug_state, BUG_RUNNING);
            if (!net_post(bug_job, NULL)) atomic_store(&g_bug_state, state);
        }
    }
    if (back_row(b, "bug.back")) show(VIEW_MAIN);
}

// ---- About: the attribution line and the license NobodyPlaysLonelyNow's terms ask every mod built on it to show
// (npln/ADDITIONAL-TERMS.md, sections 1 and 3): the line verbatim and untranslated, its rows open the link.
#define SPYMP_SOURCE_URL "https://github.com/" INFINITY_PRODUCT_REPO

const char *const spymp_attribution = "Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow";
static const char kNplnUrl[] = "https://github.com/InfinityMP/NobodyPlaysLonelyNow";

static void about_rows(Build *b) {
    add(b, GE_ROW_HEADER, mod_tr("spyagentmp.about.title", "About SpyAgentMP"), NULL, 0);
    add(b, GE_ROW_INFO, "SpyAgentMP", SPYMP_VERSION, 0);
    const int npln = action_of("about.npln", NULL), source = action_of("about.source", NULL);
    add_wrapped(b, GE_ROW_ACTION, spymp_attribution, npln, ROWS_MAX);
    say(b, GE_ROW_INFO, "License: GNU AGPL-3.0-or-later + ADDITIONAL-TERMS.md");
    add_wrapped(b, GE_ROW_ACTION, "Source: " SPYMP_SOURCE_URL, source, ROWS_MAX);
    if (pressed(npln)) plat_open_url(kNplnUrl);
    if (pressed(source)) plat_open_url(SPYMP_SOURCE_URL);
    if (back_row(b, "about.back")) show(VIEW_MAIN);
}
void spymp_page_about(int on) {
    show(on ? VIEW_ABOUT : VIEW_MAIN);
    g_last_build = plat_ms();
}

// ---- the first view: the account, and the way to the others
static void main_rows(Build *b, int opened) {
    char base[256], value[TEXT_MAX] = "", from[32] = "";
    const int own = own_server(base, sizeof base);
    b->max--;   // the last row is About's, whatever the account page needs
    if (g_has_matches && (own || net_player(NULL, 0, NULL, 0))) {
        SyslinkView v;
        syslink_view(&v);
        if (v.room) snprintf(value, sizeof value, mod_tr("spyagentmp.sl.entry_in", "in %s's match"), v.host);
        if (act_row(b, mod_tr("spyagentmp.sl.entry", "System Link matches"), value, "sl.open")) show(VIEW_MATCHES);
    }
    int alone = 0;
    if (own) own_rows(b, base, opened);
    else alone = infinity_rows(b, opened);
    if (!alone) {
        const int room = b->max - b->n - 4;   // beside the four rows below
        note_rows(b, room > 5 ? 5 : room < 3 ? 3 : room);
        const int waits = own ? 0 : net_waiting(from, sizeof from);
        value[0] = 0;
        if (from[0]) snprintf(value, sizeof value, mod_tr("spyagentmp.fr.from", "%s invites you"), from);
        else if (waits) snprintf(value, sizeof value, mod_tr("spyagentmp.fr.new", "%d new"), waits);
        if (act_row(b, mod_tr("spyagentmp.fr.title", "Friends"), value, "fr.open")) show(VIEW_FRIENDS);
        server_shown(value, sizeof value);
        if (strlen(value) > 28) value[whole(value, 28)] = 0;
        if (act_row(b, mod_tr("spyagentmp.server.title", "Server"), value, "server.open")) show(VIEW_SERVERS);
        InfinityUpdate u = {.size = sizeof u};
        infinity_update_state(&u);
        snprintf(value, sizeof value, "%s", u.state == INFINITY_UPDATE_AVAILABLE || u.state == INFINITY_UPDATE_INSTALLED ? u.latest : "");
        if (act_row(b, mod_tr("spyagentmp.up.title", "Updates"), value, "up.open")) show(VIEW_UPDATES);
        if (act_row(b, mod_tr("spyagentmp.bug.title", "Report a bug"), NULL, "bug.open_view")) show(VIEW_BUG);
    }
    b->max++;
    if (act_row(b, mod_tr("spyagentmp.about.entry", "About SpyAgentMP"), NULL, "about.open")) show(VIEW_ABOUT);
}

// ---- the GePluginPage
static int page_rows(void *user, GePluginRow *out, int max) {
    (void)user;
    Build b = {.out = out, .max = max < ROWS_MAX ? max : ROWS_MAX};
    const uint64_t now = plat_ms();
    const int opened = g_last_build == 0 || now - g_last_build > 1000;
    g_last_build = now;
    if (opened && g_view != VIEW_MATCHES) {
        char note[256];
        // what came since the page was closed, or as the game started, stays
        if (!net_note(note, sizeof note) || !strcmp(note, g_seen)) net_note_set(NULL);
        g_view = VIEW_MAIN, g_from = 0;
    }
    switch (g_view) {
    case VIEW_MATCHES: matches_rows(&b); break;
    case VIEW_SERVERS: server_rows(&b); break;
    case VIEW_FRIENDS: people_rows(&b, 0); break;
    case VIEW_ONE: people_rows(&b, 1); break;
    case VIEW_UPDATES: update_rows(&b); break;
    case VIEW_BUG: bug_rows(&b); break;
    case VIEW_ABOUT: about_rows(&b); break;
    default: main_rows(&b, opened); break;
    }
    // A press on a row that is no longer there (the page moved on) is forgotten.
    g_pressed = 0;
    g_field_action = 0;
    return b.n;
}

static void page_act(void *user, int action) {
    (void)user;
    g_pressed = action;
}

static void page_field_set(void *user, int action, const char *text) {
    (void)user;
    g_field_action = action;
    snprintf(g_field_text, sizeof g_field_text, "%s", text ? text : "");
}

static const GePluginPage kPage = {
    .size = sizeof(GePluginPage), .user = NULL, .entry = "Online",
    .rows = page_rows, .act = page_act, .field_set = page_field_set,
};

const GePluginPage *spymp_page(void) { return &kPage; }
