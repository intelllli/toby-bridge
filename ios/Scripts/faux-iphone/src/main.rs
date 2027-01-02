// faux-iphone PORT FICHIER_CODE [coupe|lache]
// Attend que le code à 6 chiffres soit écrit dans FICHIER_CODE, puis termine l'appairage.
// « coupe » : se connecte et raccroche aussitôt ; « lache » : raccroche après la poignée de main.
use idevice::remote_pairing::{RemotePairingClient, RpPairingFile, RpPairingSocket};
use std::time::{Duration, Instant};

#[tokio::main]
async fn main() {
    let args: Vec<String> = std::env::args().collect();
    let stream = tokio::net::TcpStream::connect(("127.0.0.1", args[1].parse::<u16>().unwrap())).await.expect("connexion");
    println!("connecté");
    if args.get(3).is_some_and(|a| a == "coupe") {
        tokio::time::sleep(Duration::from_millis(200)).await;
        return println!("raccroché");
    }
    let mut client = RemotePairingClient::new(RpPairingSocket::new(stream), "iPhone d'essai");
    client.attempt_pair_verify().await.expect("poignée de main");
    println!("poignée de main faite");
    if args.get(3).is_some_and(|a| a == "lache") { return println!("lâché"); }
    let mut file = RpPairingFile::generate("iPhone d'essai");
    let path = args[2].clone();
    let result = client.pair(&mut file, || {
        let path = path.clone();
        async move {
            println!("code demandé");
            let start = Instant::now();
            loop {
                if let Ok(code) = std::fs::read_to_string(&path) {
                    let code = code.trim().to_string();
                    if code.len() == 6 { return code; }
                }
                assert!(start.elapsed() < Duration::from_secs(90), "code jamais reçu");
                tokio::time::sleep(Duration::from_millis(200)).await;
            }
        }
    }).await;
    match result {
        Ok(()) => println!("APPAIRÉ avec {}", client.paired_peer_device().map(|p| p.name.clone()).unwrap_or_default()),
        Err(e) => { println!("ÉCHEC {e:?}"); std::process::exit(1) }
    }
}
