//! The SpyAgentMP server, `server` (`server.exe` on Windows): the shared NPLN server program (`npln/rust/server`, which
//! says what its commands are) as SpyAgentMP, with the game's rules, and System Link's rooms and signalling
//! (`spyagentmp-syslink`) beside the seat API:
//!
//!   server seat [server.toml]      the seat API, and the rooms on the next port (SPYAGENTMP_SYSLINK_BIND)
//!   server syslink [server.toml]   the rooms alone

use npln_server::Game;
use seat::roster::Words;

/// What the seat server calls a match that is being played: the words of SpyAgentMP's servers since 2.0.0, which the status
/// pages that show it read.
const WORDS: Words = Words { playing: "racing", started_at: "raceStartedAt", ended_at: "raceEndedAt", map: "course" };

#[tokio::main]
async fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let cmd = args.first().map(String::as_str);
    let cfg = args.get(1).cloned().unwrap_or_else(|| "config/server.toml".into());
    // The rooms alone never reach npln_server::run, which prints the attribution for every other serving command.
    if cmd == Some("syslink") {
        eprintln!("{}\n{}", npln_server::ATTRIBUTION, npln_server::LICENSE_NOTICE);
    }
    if matches!(cmd, Some("seat") | Some("server") | Some("syslink")) {
        product::install(spyagentmp_rules::PRODUCT);
        let opts = match spyagentmp_syslink::Options::from_config(&cfg) {
            Ok(o) => o,
            Err(e) => {
                eprintln!("server: syslink: {cfg}: {e}");
                std::process::exit(1);
            }
        };
        if cmd == Some("syslink") {
            if let Err(e) = spyagentmp_syslink::serve(opts).await {
                eprintln!("server: syslink: {e}");
                std::process::exit(1);
            }
            return;
        }
        tokio::spawn(async move {
            if let Err(e) = spyagentmp_syslink::serve(opts).await {
                eprintln!("server: syslink: {e}");
                std::process::exit(1);
            }
        });
    }
    let seats = seat::Options { words: WORDS, ..Default::default() };
    npln_server::run_game(spyagentmp_rules::PRODUCT, Game::Npln(std::sync::Arc::new(spyagentmp_rules::Rules)), seats).await
}

#[cfg(test)]
mod tests {
    use super::*;
    use seat::roster::{LobbyList, LobbyReport, Roster, Rules};

    /// A status page that was made for an earlier version reads the same words.
    #[test]
    fn a_match_is_told_in_the_words_of_earlier_versions() {
        product::install(spyagentmp_rules::PRODUCT);
        let issuer = ticket::Issuer::new("t", ticket::Issuer::generate());
        let mut roster = Roster::new(Rules { words: WORDS, ..Rules::default() }, issuer);
        let bond = roster.join("Bond", 1_000).unwrap().view.session_id;
        let playing = LobbyReport {
            kind: "room-public".into(),
            state: "in_event".into(),
            capacity: 4,
            members: vec![(bond, 1)],
            names: vec![Some("Bond".into())],
            started_at: Some(1_500),
            ended_at: Some(1_200),
            ..Default::default()
        };
        roster.report_list(LobbyList { lobbies: vec![playing], ..Default::default() }, 2_000);
        let told = serde_json::to_value(roster.lobbies(2_000)).unwrap();
        let room = &told["lobbies"][0];
        assert_eq!(room["state"], "racing", "{told}");
        assert_eq!((&room["raceStartedAt"], &room["raceEndedAt"]), (&1_500.into(), &1_200.into()));
        let names: Vec<&str> = room.as_object().unwrap().keys().map(String::as_str).collect();
        assert!(names.contains(&"course") && !names.contains(&"map") && !names.contains(&"startedAt"), "{names:?}");
    }
}
