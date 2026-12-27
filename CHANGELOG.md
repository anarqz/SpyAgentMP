# Changelog

## 2.4.2

- The mod has no server's address in it any more: which server is the official one, and where it is, comes from Infinity's
  server list. So the official server can move without a new version of the mod.
- If you never chose a server, you play on the nearest official one that answers. The mod remembers it for a start without
  the list. When there is no list and nothing to remember, the page says so, and the mod tries again by itself.
- The server you have stays yours. When it doesn't answer as you start the game, and isn't in the list any more, you play on
  the official one for that time, the mod says so, and the next start asks your server first again. Only you change it, on
  the page or by joining a friend. When the official server itself has a new address, the mod saves that.
- A server that you typed yourself, that a launcher set, or that is on your own network is waited for instead: no other one
  stands in for it. (Earlier versions didn't note who chose a server. One that you typed, or a launcher set, before this
  version counts as one from the list until it is typed or set again.)
- While servers are down, the mod asks for them less and less often, and asks community servers only when you look at the list.
- Joining a friend works also right after the start, while the server list is still on its way. A friend with an
  earlier version, for whom the official server still has its old address, is joined on the official server.
- A gamertag and PIN that you have on the official server are found again when the server moves, and also when you go back
  to an earlier version. When you sign out, they are forgotten under every address the server had. (Not
  while the list has the old address too, as a server of its own. But nobody is signed in with them by the mod itself.)
- Server: unchanged.

## 2.4.1

- Joining a friend, or taking an invitation, changes your server only to the official one or one that is in Infinity's
  server list, and the page then names it. When the friend plays on another one, nothing changes and the page shows its
  address: if you trust that server, type it under Server yourself. The same goes for a server that the game is started
  with.
- The page says that signing out and in again may help when Infinity doesn't let an account play.
- Server: unchanged.

## 2.4.0

- Sign in with your Infinity account: through the Infinity Launcher you are signed in already, and without it once with
  Discord on the Online page. It is the same gamertag as before, with its friends. If you don't use the Launcher, you may
  have to sign in once more after this update.
- Friends on the Online page: invite them to the server you play on, and join them on theirs.
- The Online page has the list of servers, a report of a bug (a file with this version's logs on your desktop; nothing is
  sent by itself), and updates that are in place at the game's next start.
- The mod's lines in the game's log no longer have the IP addresses of the players you meet, nor a community server's
  address, and the bug report leaves out every address, also the game's and other mods'. The logs of 2.3.0 and older
  have them (`resources\runtime\logs`): don't post those.
- When you sign out or change the server during a match, or the server bars you, the game says so and leaves the match.
- Servers that keep gamertags and PINs of their own work as before. A PIN is only ever sent to the server it is for:
  one that you wrote into the settings by hand, and never signed in with, is asked for once more.
- 2.3.0 can still be used, and both play together. After going back to it, its account is where it was. The Infinity
  Launcher updates to the newest version by itself, so to stay on 2.3.0, start the game without it.
- The mod's folder has a new file, infinity.dll (Linux: libinfinity.so): Infinity's library.
- Server: on NobodyPlaysLonelyNow 031e88e and npln-protocol. It checks the players' passes and stays in the server list
  with the Infinity SDK. Settings, keys, bans and accounts are used as they are, and SpyAgentMP 2.3.0 plays on it as
  before. Beside the `[announce]` key it writes files of its own (`.sdk`, `.sdk.network`): the server has to be able to
  write in that folder. Building it takes Rust 1.89 or newer.

## 2.3.1

- Server: on NobodyPlaysLonelyNow 13b7890. It can take identity tokens signed under the Identity Provider's other
  public URLs too (`[identity] also_issuer`), for its move from https://id.anarqz.dev to https://id.infinitymp.dev.
  The mod is unchanged: it uses the Identity Provider its server names, and keeps your account across that move.

## 2.3.0

- The official server has a new address on infinitymp.dev. Its old ones, saved or still listed, are read as the new
  one, and the saved settings move to it once.
  Your account and gamertag stay as they are.
- SpyAgentMP is now under the GNU AGPL, version 3 or later, with NobodyPlaysLonelyNow's additional terms
  (`npln/ADDITIONAL-TERMS.md`). Versions up to 2.2.0 keep GPL-3.0-or-later.
- Online > About SpyAgentMP: "Built on NobodyPlaysLonelyNow by anarqz", the license and the source, with links.
- Server: on NobodyPlaysLonelyNow c58c153. It takes identity tokens for its other addresses too (`[identity]
  also_accept`), and says what it is built on at start and with `server --version`.
- Needs a server with `also_accept` for its new address (the official one has it before this release).

## 2.2.0

- Infinity is moving to infinitymp.dev: the server list comes from https://beholder.infinitymp.dev by default (the
  same Beholder as beholder.anarqz.dev). Servers and accounts saved on anarqz.dev keep working.

## 2.1.0

- Multiplayer > Infinity: create or join an online match on the game's own pages. "LAN or Virtual LAN" stays on the LAN.
  Needs GoldenEye 007 XBLA PC 1.1.0 (InfinityMP); on 1.0.0 the matches stay on the Online page.
- Matches work on a server with an https address without a port.
- Server: behind a proxy on the same machine, the matches' rate limit counts each player's own address
  (`CF-Connecting-IP`, as the seat API does) instead of everyone as one.
- Server: a player is named only by their seat ticket, so nobody can play as someone else (npln 56fed1e).

## 2.0.0

- SpyAgentMP is now online multiplayer for GoldenEye 007 XBLA PC. (Versions 1.x were the N64 mod, retired; it is on
  the `n64` branch.)
- System Link over the internet: host a match or join one from the Online page, then play System Link as on a LAN.
  Players connect directly, through the server's relay only when their routers allow nothing direct.
- Join with Discord: your Infinity gamertag becomes your player name while you are signed in.
- Needs InfinityMP's build of GoldenEye 007 XBLA PC (plugin support).