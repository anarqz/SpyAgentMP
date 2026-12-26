// SpyAgentMP: what the mod's files share.
#ifndef SPYMP_MOD_H
#define SPYMP_MOD_H

#include <stddef.h>

// The text of key in the mod's catalogs for the player's language, else en (i18n.c).
const char *mod_tr(const char *key, const char *en);

// ---- plugin.c, over the game's plugin API. Any thread.
// One line into the game's log, tagged with the mod's name.
void mod_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
const char *mod_folder(void);           // <game>/mods/spyagentmp
const char *mod_data(void);             // a folder of the mod's own for this player's data
const char *mod_game_version(void);
int mod_instance(void);                 // the game's --instance N; 0 when it has none
// The mod's settings, this player's. 1 when key has a value. value NULL: none any more.
int mod_setting(const char *key, char *out, size_t cap);
void mod_setting_set(const char *key, const char *value);
// The game plays under the gamertag of whoever is signed in on the server in use, and under the player's own name
// else: called after every change to either.
void mod_follow_name(void);

#endif
