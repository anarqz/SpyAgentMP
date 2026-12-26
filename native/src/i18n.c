// The mod's catalogs: native/package/i18n/<lang>.json, shipped as mods/spyagentmp/i18n/<lang>.json.
// For now every key answers its English text: the game's plugin API does not say the player's language.
#include "mod.h"

const char *mod_tr(const char *key, const char *en) {
    (void)key;
    return en;
}
