# SpyAgentMP

Online multiplayer for GoldenEye 007 XBLA PC: the game's own System Link, played over the internet with Infinity
accounts. Players connect to each other directly, and through the server's relay only when their routers allow
nothing direct. Part of [InfinityMP](https://github.com/InfinityMP) · Discord: https://discord.gg/RSKcUhEQvj

The N64 SpyAgentMP (formerly GoldeneyeMP) is retired; its code and history are on the `n64` branch.

## Play

1. Get GoldenEye 007 XBLA PC from [InfinityMP's build](https://github.com/InfinityMP/GoldenEye-007-XBLA-PC-Recomp/releases)
   (it has the plugin support the mod needs) and set it up with your own copy of the game.
2. Download `spyagentmp-mod-<version>.zip` from [Releases](https://github.com/InfinityMP/SpyAgentMP/releases) and extract
   it into `GoldenEye 007\resources\mods` (create the `mods` folder). The game loads it at its next start.
3. Started from the Infinity Launcher, you are signed in already. Without it: Help & Options > Online Settings > Online,
   sign in once with Discord. Your Infinity gamertag becomes your player name.
4. Multiplayer > Infinity: Create Match, or Join Match and pick one from the list.

The Online page has your friends and their invitations, the list of servers, updates and bug reports too. Playing needs an
Infinity account and a seat on the server; a server can also have gamertags of its own, with a PIN.

## Host a server

    cp .env.example .env      # set SPYAGENTMP_PUBLIC_IP
    docker compose up -d --build

Or build `rust/` and run `server host --public-ip <your IP>`. `server host --help` lists every option.

## Build

    git submodule update --init
    rustup target add x86_64-unknown-linux-gnu && cargo install cargo-zigbuild
    python native/build_plugin.py --test
    python native/build_plugin.py --target all --package
    cargo build --release --manifest-path rust/Cargo.toml

Zig 0.15 builds the mod for Windows and Linux from one machine, and Rust (1.89 or newer) Infinity's library beside it, from
[infinity-sdk](https://github.com/InfinityMP/infinity-sdk). The tests start players without the game against a server and a
whole Infinity on this computer. The server is Rust on the shared
[NobodyPlaysLonelyNow](https://github.com/InfinityMP/NobodyPlaysLonelyNow) engine.

## Rules

- No game data in this repository: code only.
- Nothing here contacts the official servers of a platform or a game studio.
- Not affiliated with, endorsed by or connected to the game's platform holder, publisher or developer.

License: GNU AGPL, version 3 or later, with NobodyPlaysLonelyNow's additional terms (`npln/ADDITIONAL-TERMS.md`).
Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow. `NOTICE.md` says where
the code comes from.
