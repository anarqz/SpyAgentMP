// The Online page in GoldenEye's menu (Help & Options > Online Settings > Online), drawn as the game's own rows
// (ge_plugin.h GePluginPage): the account (the Infinity SDK's page, or a server's own accounts), friends, servers,
// updates, a bug report, and About.
#ifndef SPYMP_PAGE_H
#define SPYMP_PAGE_H

#include "ge_plugin.h"

// The page the mod hands to page_set.
const GePluginPage *spymp_page(void);
void spymp_page_start(void);            // the look for a newer version begins (infinity_update.h)
// Whether the page has the matches too: on a game without Multiplayer > Infinity (online_set).
void spymp_page_matches(int on);
// The page shows About (opened from its last row): the attribution line, the license and the source.
void spymp_page_about(int on);
// NobodyPlaysLonelyNow's attribution line (npln/ADDITIONAL-TERMS.md section 1), as About shows it.
extern const char *const spymp_attribution;

#endif
