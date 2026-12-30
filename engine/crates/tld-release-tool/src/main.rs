//! Offline release tooling for TikTok LIVE Dock.
//!
//! This tool never runs as part of the installed product. It is used by
//! maintainers and CI to:
//!   * generate the Ed25519 release signing key (`keygen`)
//!   * hash a release package (`sha256`)
//!   * create and sign a release manifest (`sign-manifest`)
//!   * verify a manifest against the embedded public key (`verify-manifest`)

use base64::Engine as _;
use ed25519_dalek::{Signer, SigningKey};
use rand_core::OsRng;
use std::collections::BTreeMap;
use std::process::ExitCode;
use std::time::{SystemTime, UNIX_EPOCH};
use tld_update_core::{
    parse_manifest, sha256_hex, ManifestError, PackageInfo, ReleaseManifest, SignatureInfo,
    MANIFEST_SCHEMA, RELEASE_KEY_ID, SIGNATURE_ALGORITHM,
};

const PRIVATE_KEY_PREFIX: &str = "TLD-ED25519-PRIVATE-v1:";

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    match run(&args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(msg) => {
            eprintln!("error: {msg}");
            ExitCode::FAILURE
        }
    }
}

fn flag(args: &[String], name: &str) -> Option<String> {
    args.iter()
        .position(|a| a == name)
        .and_then(|i| args.get(i + 1))
        .cloned()
}

fn has_flag(args: &[String], name: &str) -> bool {
    args.iter().any(|a| a == name)
}

fn run(args: &[String]) -> Result<(), String> {
    let Some(cmd) = args.first() else {
        print_usage();
        return Err("missing command".into());
    };
    match cmd.as_str() {
        "keygen" => cmd_keygen(&args[1..]),
        "sha256" => cmd_sha256(&args[1..]),
        "sign-manifest" => cmd_sign_manifest(&args[1..]),
        "verify-manifest" => cmd_verify_manifest(&args[1..]),
        "help" | "--help" | "-h" => {
            print_usage();
            Ok(())
        }
        other => Err(format!("unknown command '{other}'")),
    }
}

fn print_usage() {
    println!(
        "tld-release-tool <command>\n\n\
         Commands:\n\
         \x20 keygen --out <private-key-file>\n\
         \x20 sha256 --file <path>\n\
         \x20 sign-manifest --key <private-key-file> --version <ver> --channel <stable|beta>\n\
         \x20               --package-url <url> --package-size <bytes> (--package-file <path> | --package-sha256 <hex>)\n\
         \x20               [--notes-file <path>] [--min-obs <version>] [--components k=v,k=v]\n\
         \x20               [--published-at <RFC3339>] [--mandatory] [--out <path>]\n\
         \x20 verify-manifest --manifest <path>\n"
    );
}

fn cmd_keygen(args: &[String]) -> Result<(), String> {
    let out = flag(args, "--out").ok_or("--out is required")?;
    let path = std::path::Path::new(&out);
    if path.exists() {
        return Err(format!("refusing to overwrite existing key file: {out}"));
    }
    let signing_key = SigningKey::generate(&mut OsRng);
    let private_b64 = base64::engine::general_purpose::STANDARD.encode(signing_key.to_bytes());
    let public_b64 =
        base64::engine::general_purpose::STANDARD.encode(signing_key.verifying_key().to_bytes());
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            std::fs::create_dir_all(parent).map_err(|e| format!("create directory: {e}"))?;
        }
    }
    std::fs::write(path, format!("{PRIVATE_KEY_PREFIX}{private_b64}\n"))
        .map_err(|e| format!("write key file: {e}"))?;
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        let _ = std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o600));
    }
    println!("Private key written to: {out}");
    println!("Keep it offline and never commit it to the repository.");
    println!("Embed this public key in engine/crates/tld-update-core/src/lib.rs:");
    println!("RELEASE_PUBLIC_KEY_B64 = \"{public_b64}\"");
    Ok(())
}

fn load_signing_key(path: &str) -> Result<SigningKey, String> {
    let raw = std::fs::read_to_string(path).map_err(|e| format!("read key: {e}"))?;
    let trimmed = raw.trim();
    let b64 = trimmed.strip_prefix(PRIVATE_KEY_PREFIX).unwrap_or(trimmed);
    let bytes = base64::engine::general_purpose::STANDARD
        .decode(b64.trim())
        .map_err(|_| "private key is not valid base64")?;
    let arr: [u8; 32] = bytes
        .try_into()
        .map_err(|_| "private key must decode to exactly 32 bytes")?;
    Ok(SigningKey::from_bytes(&arr))
}

fn cmd_sha256(args: &[String]) -> Result<(), String> {
    let file = flag(args, "--file").ok_or("--file is required")?;
    let data = std::fs::read(&file).map_err(|e| format!("read {file}: {e}"))?;
    println!("{}", sha256_hex(&data));
    Ok(())
}

fn cmd_sign_manifest(args: &[String]) -> Result<(), String> {
    let key_path = flag(args, "--key").ok_or("--key is required")?;
    let signing_key = load_signing_key(&key_path)?;

    let version = flag(args, "--version").ok_or("--version is required")?;
    let channel = flag(args, "--channel").ok_or("--channel is required")?;
    let package_url = flag(args, "--package-url").ok_or("--package-url is required")?;
    let package_size: u64 = flag(args, "--package-size")
        .ok_or("--package-size is required")?
        .parse()
        .map_err(|_| "--package-size must be an unsigned integer")?;
    let sha = match (flag(args, "--package-file"), flag(args, "--package-sha256")) {
        (Some(path), None) => {
            let data = std::fs::read(&path).map_err(|e| format!("read package: {e}"))?;
            if data.len() as u64 != package_size {
                return Err(format!(
                    "package file is {} bytes but --package-size is {package_size}",
                    data.len()
                ));
            }
            sha256_hex(&data)
        }
        (None, Some(sha)) => sha.to_ascii_lowercase(),
        (Some(_), Some(_)) => {
            return Err("pass either --package-file or --package-sha256, not both".into())
        }
        (None, None) => return Err("--package-file or --package-sha256 is required".into()),
    };

    let notes = match flag(args, "--notes-file") {
        Some(path) => std::fs::read_to_string(&path).map_err(|e| format!("read notes: {e}"))?,
        None => String::new(),
    };

    let mut components = BTreeMap::new();
    if let Some(list) = flag(args, "--components") {
        for pair in list.split(',').filter(|p| !p.trim().is_empty()) {
            let (k, v) = pair
                .split_once('=')
                .ok_or("--components entries must look like key=value")?;
            components.insert(k.trim().to_string(), v.trim().to_string());
        }
    }

    let published_at = flag(args, "--published-at").unwrap_or_else(current_utc_rfc3339);

    let mut manifest = ReleaseManifest {
        schema: MANIFEST_SCHEMA,
        application_version: version,
        components,
        channel,
        min_obs_version: flag(args, "--min-obs"),
        platform: "windows".into(),
        architecture: "x64".into(),
        mandatory: has_flag(args, "--mandatory"),
        published_at,
        notes,
        package: PackageInfo {
            url: package_url,
            sha256: sha,
            size_bytes: package_size,
        },
        signature: SignatureInfo {
            algorithm: SIGNATURE_ALGORITHM.into(),
            key_id: RELEASE_KEY_ID.into(),
            value: String::new(),
        },
    };
    manifest
        .validate()
        .map_err(|e| format!("manifest is invalid: {e}"))?;
    let payload = manifest
        .canonical_payload_bytes()
        .map_err(|e| format!("canonical payload: {e}"))?;
    let signature = signing_key.sign(&payload);
    manifest.signature.value =
        base64::engine::general_purpose::STANDARD.encode(signature.to_bytes());
    let json = serde_json::to_string_pretty(&manifest).map_err(|e| e.to_string())?;
    match flag(args, "--out") {
        Some(path) => {
            std::fs::write(&path, format!("{json}\n"))
                .map_err(|e| format!("write manifest: {e}"))?;
            println!("Signed manifest written to {path}");
        }
        None => println!("{json}"),
    }
    Ok(())
}

fn cmd_verify_manifest(args: &[String]) -> Result<(), String> {
    let path = flag(args, "--manifest").ok_or("--manifest is required")?;
    let data = std::fs::read(&path).map_err(|e| format!("read manifest: {e}"))?;
    match parse_manifest(&data).and_then(|m| m.verify_official().map(|_| m)) {
        Ok(m) => {
            println!(
                "OK: {} v{} ({} / {}) signed by {}",
                m.channel, m.application_version, m.platform, m.architecture, m.signature.key_id
            );
            Ok(())
        }
        Err(e) => Err(format!("verification failed: {e}")),
    }
}

fn current_utc_rfc3339() -> String {
    let secs = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    format_utc(secs)
}

/// Civil date from Unix days (Howard Hinnant's algorithm).
fn format_utc(unix_secs: u64) -> String {
    let days = (unix_secs / 86_400) as i64;
    let sod = unix_secs % 86_400;
    let z = days + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1_460 + doe / 36_524 - doe / 146_096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let y = if m <= 2 { y + 1 } else { y };
    format!(
        "{y:04}-{m:02}-{d:02}T{:02}:{:02}:{:02}Z",
        sod / 3600,
        (sod % 3600) / 60,
        sod % 60
    )
}

#[allow(dead_code)]
fn _assert_error_is_send(_: ManifestError) {}
