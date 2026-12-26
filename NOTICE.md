# Notice

SpyAgentMP, Copyright (C) 2026 its contributors. GNU AGPL, version 3 or later (`LICENSE`), with NobodyPlaysLonelyNow's
additional terms (`npln/ADDITIONAL-TERMS.md`). Versions up to 2.2.0 were released under GPL-3.0-or-later and keep it.

> Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow

This mod shows that line on its About page (Online > About SpyAgentMP), as NobodyPlaysLonelyNow's license requires;
keep it there. The server prints it at start and with `server --version`.

- `npln/` is NobodyPlaysLonelyNow (https://github.com/InfinityMP/NobodyPlaysLonelyNow), a git submodule, under its own
  notice.
- `infinity-sdk/` is the Infinity SDK (https://github.com/InfinityMP/infinity-sdk), a git submodule, under its own
  licenses. The mod and its updater have its `parts` in them (MIT), with the QR Code generator library (MIT,
  https://www.nayuki.io/page/qr-code-generator-library), and its library lies beside the mod (`infinity.dll`,
  `libinfinity.so`); `infinity-licenses.txt` in the mod's folder has the licenses of everything in it.
- `native/src/net.c` and `own.c` are adapted from MTFRecompMP (https://github.com/InfinityMP/MTFRecompMP), and
  `nx_json.c` is NobodyPlaysLonelyNow's, both under the GNU AGPL, version 3 or later.
- The server is built with npln-protocol (https://github.com/anarqz/npln-protocol), Infinity's Identity
  (https://github.com/InfinityMP/identity) and the Infinity SDK (https://github.com/InfinityMP/infinity-sdk), each under
  its own license, at the commits in `rust/Cargo.lock`.
- `rust/`, `deploy/docker/`, `compose.yaml`, `.env.example`, `.github/workflows/release.yml`, `tools/release/` and
  `native/build_plugin.py` come from the NobodyPlaysLonelyNow `recomp-online-mod` skill's template.
- `native/third_party/libjuice/` is libjuice (https://github.com/paullouisageneau/libjuice), under the Mozilla Public
  License 2.0 (its `LICENSE`).
- Third-party Rust crates are under their own licenses (MIT or Apache-2.0); see `rust/Cargo.lock`.
