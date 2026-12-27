// What goes into the log, or from the game's logs into a bug report, names no computer: neither another player's nor a
// community server's (mod.h). Everybody can read a report that is attached to an issue.
#include "mod.h"

#include "parts/src/os.h"   // infinity-sdk: files

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const char kInstead[] = "<address>";

static int hex(char c) { return isxdigit((unsigned char)c) != 0; }
static int word(char c) { return isalnum((unsigned char)c) != 0; }

// The length of the IPv4 address that s starts with, else 0.
static size_t ipv4(const char *s) {
    const char *p = s;
    for (int i = 0; i < 4; i++) {
        if (i && *p++ != '.') return 0;
        int n = 0, digits = 0;
        for (; isdigit((unsigned char)*p) && digits < 4; p++, digits++) n = n * 10 + (*p - '0');
        if (!digits || digits > 3 || n > 255) return 0;
    }
    if (isdigit((unsigned char)*p) || (*p == '.' && isdigit((unsigned char)p[1]))) return 0;   // a longer number, a version
    return (size_t)(p - s);
}

// The same for IPv6 (or a network card's address). Times of day have fewer colons, and none side by side.
static size_t ipv6(const char *s) {
    size_t n = 0;
    int colons = 0, together = 0, digits = 0;
    for (; hex(s[n]) || s[n] == ':' || (s[n] == '.' && colons && isdigit((unsigned char)s[n + 1])); n++) {
        if (hex(s[n])) digits = 1;
        if (s[n] == ':') colons++, together |= s[n + 1] == ':';
    }
    if (word(s[n]) || !digits || (!together && colons < 5)) return 0;
    if (n > 2 && s[n - 1] == ':' && s[n - 2] != ':') n--;   // "<address>: refused"
    return n;
}

// The host that a URL has after "://": how long it is, with its port. 0: it is one that everybody knows.
static size_t url_host(const char *s) {
    static const char *const known[] = {"infinitymp.dev", "anarqz.dev", "github.com", "githubusercontent.com", "discord.gg"};
    const size_t n = strcspn(s, "/?#\\ \t\r\n\"'<>(),;|"), name = s[0] == '[' ? n : strcspn(s, ":/?#\\ \t\r\n\"'<>(),;|");
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        const size_t k = strlen(known[i]);
        if (name >= k && !strncmp(s + name - k, known[i], k) && (name == k || s[name - k - 1] == '.')) return 0;
    }
    return n;
}

void mod_clean(const char *in, char *out, size_t cap) {
    size_t n = 0;
    char before = 0, before_that = 0;
    if (!cap) return;
    while (*in && n + 1 < cap) {
        size_t skip = 0;
        if (before == '/' && before_that == '/' && n >= 3 && out[n - 3] == ':') skip = url_host(in);
        if (!skip && !isdigit((unsigned char)before) && !(before == '.' && isdigit((unsigned char)before_that))) skip = ipv4(in);
        if (!skip && !word(before)) skip = ipv6(in);
        if (skip) {
            for (const char *c = kInstead; *c && n + 1 < cap; c++) out[n++] = *c;
            in += skip;
            before = '>', before_that = 's';
            continue;
        }
        before_that = before, before = *in;
        out[n++] = *in++;
    }
    out[n] = 0;
}

int mod_clean_copy(const char *from, const char *to, const char *has) {
    enum { LINE = 16 * 1024, CLEAN = 5 * LINE };   // an address gets longer, "::1" the most
    char *line = malloc(LINE + CLEAN), *clean = line ? line + LINE : NULL;
    FILE *in = line ? infp_os_fopen(from, "rb") : NULL, *out = in ? infp_os_fopen(to, "wb") : NULL;
    int found = !has, ok = out != NULL, rest = 0;
    while (out && fgets(line, LINE, in)) {
        const size_t n = strlen(line);
        const int whole = n && line[n - 1] == '\n';
        if (!rest) {
            if (has && strstr(line, has)) found = 1;
            mod_clean(line, clean, CLEAN);
            if (fputs(clean, out) < 0 || (!whole && fputs(" (cut)\n", out) < 0)) ok = 0;
        }
        rest = !whole;   // of a line that is too long: an address could lie across the cut
    }
    if (in) fclose(in);
    if (out && fclose(out)) ok = 0;
    free(line);
    if (out && !(ok && found)) infp_os_remove(to);
    return ok && found;
}