//! deploy/server.toml.example is a config the server takes, and puts the matches service where the firewall opens it.

#[test]
fn the_template_loads() {
    product::install(spyagentmp_rules::PRODUCT);
    std::env::remove_var("SPYAGENTMP_SYSLINK_BIND");
    let path = concat!(env!("CARGO_MANIFEST_DIR"), "/../../deploy/server.toml.example");
    let o = spyagentmp_syslink::Options::from_config(path).expect("the template loads");
    assert_eq!(o.bind.to_string(), "0.0.0.0:7003");
    let turn = o.turn.expect("TURN is on");
    assert_eq!((turn.host.as_str(), turn.port, turn.username.as_str()), ("203.0.113.10", 3480, "spyagentmp"));

    // It is listed at one address, and takes tokens addressed to the ones it had before.
    let cfg = config::ServerConfig::load(path).expect("the template loads");
    assert_eq!(cfg.announce.endpoint, "https://play.example.net");
    assert_eq!(cfg.identity.url, "https://id.example.net");
    assert_eq!(cfg.identity.also_accept, ["https://old.example.net", "http://203.0.113.10:7002"]);
}
