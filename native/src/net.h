// The players' side of online play: Infinity (net.c, over infinity-sdk/include/infinity.h), and the servers that keep
// name-and-PIN accounts of their own (own.c, over the seat server's API). The seat itself and the matches are syslink.c's.
#ifndef SPYMP_NET_H
#define SPYMP_NET_H

#include "infinity.h"

#include <stddef.h>
#include <stdint.h>

// ---- net.c: Infinity
void net_start(void);
void net_stop(void);                    // the game ends
// Infinity's library is loaded while the game runs, and is not there when the player deleted it. Between the two calls it
// stays open. NULL: there is no Infinity; then don't release.
Infinity *net_hold(void);
void net_release(void);
void *net_library(void);                // for infinity_load, in each source file that calls it
int net_missing(void);                  // 1: the library is not there
// The player's gamertag, when they are signed in and may play. 0: they are not, and why (may be NULL) says so when Infinity
// itself keeps them from it ("" when nobody is signed in).
int net_player(char *name, size_t cap, char *why, size_t why_cap);
// A pass for this server: INFINITY_OK; INFINITY_WAIT, and syslink_wake when there is news; or an INFINITY_E_*, with why for
// the player ("" while it isn't known yet). It never waits: ask again.
int net_pass(const char *server, char *out, size_t cap, char *why, size_t why_cap);
void net_playing_on(const char *server);   // friends see it and can follow; NULL: nowhere
int net_waiting(char *from, size_t cap);   // invitations and friend requests that wait; from: who invites, or ""

// One worker for what waits on the network. arg is freed after the job (malloc's, or NULL). 0: not taken.
int net_post(void (*job)(void *arg), void *arg);
int net_post_text(void (*job)(void *arg), const char *text);

// The servers of this game that Infinity lists.
typedef struct NetServer {
    char name[64], address[256];
    uint32_t players, max_players, official;
    int ms;                             // how far: -1 not known
} NetServer;
enum { NET_SERVERS = 60 };
void net_browse(void);                  // the list, for the mod itself: of its servers only the official ones are asked
uint32_t net_later(uint32_t ms);        // when to try again: that, and up to a quarter more, so that not all do it at once
void net_look(void);                    // the page shows the list: read it again now and then
int net_servers(NetServer *out, int cap, int *failed);   // official ones first, then the nearest
void net_choose(const char *address, int typed);   // the player wants to play there: looks at the server, then takes it
int net_listed(const char *base);       // -1: not in the list; 1: its official server, as the list says; else 0
enum { NET_LIST_NONE /* yet */, NET_LIST_FAILED, NET_LIST_READ };
int net_list(int *officials);           // how the list is, and how many official servers it has
// The server in use didn't answer, more than once. When it is no longer in the list, and the player didn't type it, the
// official one of the list stands in for it.
void net_silent(const char *base);
void net_answered(const char *base);    // it does

// What the last question to the network or a server came to, for the page. 0: nothing to say.
int net_note(char *text, size_t cap);
int net_note_kept(void);                // 1: it has an address to type under Server, and stays until then
void net_note_set(const char *text);    // NULL: gone

// ---- own.c: the server in use, and a server's own accounts. Both stay in the settings where 2.3.x kept them (server,
// identity; acct.<key>.*, and pin_name, pin and consent18 for the account in use), so that version finds them again.
// The base URL of the server in use into base: the player's, else the official one that the list had last, else "": none
// yet. 1: it keeps accounts of its own, as far as is known (own_follow has what the server says). 0 for no server.
int own_server(char *base, size_t cap);
const char *own_kind(const char *base); // how the log names a server: never by its address
int own_official(const char *base);     // 1: the list calls it official, or did when it was last in it
int own_remember(const char *official);   // the list's official server, for a start without the list
// How the server in use came to be that: nobody chose one; the mod took it, for want of one; it is one from the list, or a
// version before 2.4.2 left it; or it is to stay, as the player typed it or a launcher wrote it.
enum { OWN_NOT_CHOSEN, OWN_FIRST, OWN_BY_LIST, OWN_KEPT };
int own_chosen(void);
// server is the one in use from now on; identity: whose accounts it takes ("" its own).
// how: whose choice it was.
enum { OWN_SAID_LIST, OWN_SAID_TYPED, OWN_SAID_NOBODY /* the mod's own */ };
void own_select(const char *server, const char *identity, int how);
// The same for this session alone, "" ends it: the settings keep the player's server, which is asked first at the next start.
void own_stand_in(const char *server, const char *identity);
int own_standing_in(void);
int own_older_official(const char *base);   // 1: an address that the official server had in an earlier version
void own_follow(const char *server, const char *identity);   // the same, if server still is the one in use

typedef struct OwnAccount {
    char name[17], pin[48];
    int consent;                        // to the server's privacy policy, 18 or older
} OwnAccount;
// The player's account on this server, never another server's or Infinity's. 1 with a name and a PIN.
int own_read(const char *server, OwnAccount *out);
void own_forget(const char *server);
void own_policy_changed(const char *server);   // what the player accepted is out of date: they are asked again

// For the page: each starts a job, and net_note says how it went.
int own_busy(void);
void own_sign_in(const char *server, const char *name, const char *pin, int create);
void own_policy(const char *server);    // the page asks for the consent: reads which policy it is about, now and then
void own_accept(const char *server);
int own_new_pin(const char *server, char pin[8]);   // 1: of a gamertag that was made now, to be written down

typedef struct ModFriend {
    char name[32], game[48], join[64];
    uint32_t state, joinable;           // INFINITY_FRIEND_*
} ModFriend;
int own_friends(const char *server, ModFriend *out, int cap);
void own_friend(const char *server, const char *name, int add);   // add also accepts; 0 also declines and takes back

#endif
