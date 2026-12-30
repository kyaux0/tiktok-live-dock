//! Shared update manifest model, canonical signing payload and Ed25519
//! verification. Used by the engine (update checks), the updater
//! (independent re-verification before installing) and the release tool.
//!
//! # Trust model
//!
//! A SHA-256 checksum only proves *integrity*. Authenticity comes from an
//! Ed25519 signature over a deterministic canonical serialization of the
//! manifest fields. The public key is compiled into the engine and updater;
//! the private key never lives in the repository.
//!
//! Canonical bytes = compact UTF-8 JSON of [`SignedPayload`] (struct field
//! order, sorted `components` map, no whitespace). Any change to any field
//! covered by the payload invalidates the signature.

use base64::Engine as _;
use ed25519_dalek::{Signature, Verifier, VerifyingKey};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::cmp::Ordering;

pub const MANIFEST_SCHEMA: u32 = 1;
pub const SIGNATURE_ALGORITHM: &str = "ed25519";
pub const MAX_MANIFEST_BYTES: usize = 256 * 1024;
pub const MAX_NOTES_CHARS: usize = 16_000;

/// Public key used to verify official release manifests.
///
/// Key id `tld-release-1`. The matching private key is held offline by the
/// project owner and is never committed to the repository. See
/// `docs/RELEASING.md` for rotation and release signing instructions.
pub const RELEASE_PUBLIC_KEY_B64: &str = "maoPLJDID/H9uNZyWty/e1BLrOHwQn5i1bjIVR85F7w=";

pub const RELEASE_KEY_ID: &str = "tld-release-1";

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PackageInfo {
    pub url: String,
    pub sha256: String,
    pub size_bytes: u64,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SignatureInfo {
    pub algorithm: String,
    pub key_id: String,
    pub value: String,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ReleaseManifest {
    pub schema: u32,
    pub application_version: String,
    #[serde(default)]
    pub components: std::collections::BTreeMap<String, String>,
    pub channel: String,
    #[serde(default)]
    pub min_obs_version: Option<String>,
    pub platform: String,
    pub architecture: String,
    #[serde(default)]
    pub mandatory: bool,
    #[serde(default)]
    pub published_at: String,
    #[serde(default)]
    pub notes: String,
    pub package: PackageInfo,
    pub signature: SignatureInfo,
}

/// The exact fields covered by the signature.
#[derive(Debug, Serialize)]
#[serde(rename_all = "camelCase")]
struct SignedPayload<'a> {
    schema: u32,
    application_version: &'a str,
    components: &'a std::collections::BTreeMap<String, String>,
    channel: &'a str,
    min_obs_version: Option<&'a str>,
    platform: &'a str,
    architecture: &'a str,
    mandatory: bool,
    published_at: &'a str,
    notes: &'a str,
    package_url: &'a str,
    package_sha256: &'a str,
    package_size_bytes: u64,
}

#[derive(Debug, thiserror::Error, PartialEq, Eq)]
pub enum ManifestError {
    #[error("manifest is too large")]
    TooLarge,
    #[error("manifest is not valid JSON: {0}")]
    Json(String),
    #[error("unsupported manifest schema {0}")]
    Schema(u32),
    #[error("invalid application version: {0}")]
    Version(String),
    #[error("invalid SHA-256 digest")]
    Sha256,
    #[error("invalid package URL: {0}")]
    PackageUrl(String),
    #[error("package size is out of range")]
    Size,
    #[error("unsupported signature algorithm or key id")]
    SignatureScheme,
    #[error("manifest signature is missing or malformed")]
    SignatureFormat,
    #[error("manifest signature verification failed")]
    SignatureInvalid,
    #[error("manifest could not be decoded: {0}")]
    Encode(String),
}

/// Parse a dotted numeric version, ignoring build metadata and treating a
/// pre-release suffix as lower than the corresponding release.
pub fn parse_version(input: &str) -> Option<([u64; 3], Option<String>)> {
    let trimmed = input.trim().trim_start_matches(['v', 'V']);
    if trimmed.is_empty() || trimmed.len() > 64 {
        return None;
    }
    let (core, pre) = match trimmed.split_once('-') {
        Some((c, p)) => (c, Some(p.split('+').next().unwrap_or("").to_string())),
        None => (trimmed.split('+').next().unwrap_or(trimmed), None),
    };
    let mut parts = core.split('.');
    let mut out = [0u64; 3];
    for slot in &mut out {
        let part = parts.next()?;
        if part.is_empty() || !part.bytes().all(|b| b.is_ascii_digit()) {
            return None;
        }
        *slot = part.parse().ok()?;
    }
    if parts.next().is_some() {
        return None;
    }
    Some((out, pre.filter(|p| !p.is_empty())))
}

pub fn compare_versions(a: &str, b: &str) -> Option<Ordering> {
    let (av, apre) = parse_version(a)?;
    let (bv, bpre) = parse_version(b)?;
    match av.cmp(&bv) {
        Ordering::Equal => match (apre, bpre) {
            (None, None) => Some(Ordering::Equal),
            (None, Some(_)) => Some(Ordering::Greater),
            (Some(_), None) => Some(Ordering::Less),
            (Some(x), Some(y)) => Some(x.cmp(&y)),
        },
        other => Some(other),
    }
}

fn is_valid_sha256_hex(s: &str) -> bool {
    s.len() == 64
        && s.bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

fn validate_package_url(url: &str) -> Result<(), ManifestError> {
    if url.is_empty() || url.len() > 2048 {
        return Err(ManifestError::PackageUrl("empty or too long".into()));
    }
    let lower = url.to_ascii_lowercase();
    let allowed = lower.starts_with("https://")
        || lower.starts_with("http://127.0.0.1")
        || lower.starts_with("http://localhost");
    if !allowed {
        return Err(ManifestError::PackageUrl(
            "only https:// (or loopback http:// for local testing) is allowed".into(),
        ));
    }
    if url.chars().any(|c| c.is_whitespace() || c.is_control()) {
        return Err(ManifestError::PackageUrl("contains whitespace".into()));
    }
    Ok(())
}

impl ReleaseManifest {
    /// Structural validation that does not require the signing key.
    pub fn validate(&self) -> Result<(), ManifestError> {
        if self.schema != MANIFEST_SCHEMA {
            return Err(ManifestError::Schema(self.schema));
        }
        if parse_version(&self.application_version).is_none() {
            return Err(ManifestError::Version(self.application_version.clone()));
        }
        if self.channel.is_empty() || self.channel.len() > 32 {
            return Err(ManifestError::Encode("invalid channel".into()));
        }
        if let Some(min_obs) = &self.min_obs_version {
            if parse_version(min_obs).is_none() {
                return Err(ManifestError::Version(min_obs.clone()));
            }
        }
        if self.platform.is_empty() || self.architecture.is_empty() {
            return Err(ManifestError::Encode(
                "platform/architecture missing".into(),
            ));
        }
        if !is_valid_sha256_hex(&self.package.sha256) {
            return Err(ManifestError::Sha256);
        }
        validate_package_url(&self.package.url)?;
        if self.package.size_bytes == 0 || self.package.size_bytes > 512 * 1024 * 1024 {
            return Err(ManifestError::Size);
        }
        if self.notes.chars().count() > MAX_NOTES_CHARS {
            return Err(ManifestError::TooLarge);
        }
        if self.signature.algorithm != SIGNATURE_ALGORITHM || self.signature.key_id.is_empty() {
            return Err(ManifestError::SignatureScheme);
        }
        Ok(())
    }

    /// Deterministic bytes that are signed and verified.
    pub fn canonical_payload_bytes(&self) -> Result<Vec<u8>, ManifestError> {
        let payload = SignedPayload {
            schema: self.schema,
            application_version: &self.application_version,
            components: &self.components,
            channel: &self.channel,
            min_obs_version: self.min_obs_version.as_deref(),
            platform: &self.platform,
            architecture: &self.architecture,
            mandatory: self.mandatory,
            published_at: &self.published_at,
            notes: &self.notes,
            package_url: &self.package.url,
            package_sha256: &self.package.sha256,
            package_size_bytes: self.package.size_bytes,
        };
        serde_json::to_vec(&payload).map_err(|e| ManifestError::Encode(e.to_string()))
    }

    pub fn verify_signature_with_key(&self, public_key_b64: &str) -> Result<(), ManifestError> {
        self.validate()?;
        let key_bytes = base64::engine::general_purpose::STANDARD
            .decode(public_key_b64.trim())
            .map_err(|_| ManifestError::SignatureScheme)?;
        let key_arr: [u8; 32] = key_bytes
            .try_into()
            .map_err(|_| ManifestError::SignatureScheme)?;
        let verifying_key =
            VerifyingKey::from_bytes(&key_arr).map_err(|_| ManifestError::SignatureScheme)?;
        let sig_bytes = base64::engine::general_purpose::STANDARD
            .decode(self.signature.value.trim())
            .map_err(|_| ManifestError::SignatureFormat)?;
        let sig_arr: [u8; 64] = sig_bytes
            .try_into()
            .map_err(|_| ManifestError::SignatureFormat)?;
        let signature = Signature::from_bytes(&sig_arr);
        let payload = self.canonical_payload_bytes()?;
        verifying_key
            .verify(&payload, &signature)
            .map_err(|_| ManifestError::SignatureInvalid)
    }

    /// Verify with the embedded release key and enforce the expected key id.
    pub fn verify_official(&self) -> Result<(), ManifestError> {
        if self.signature.key_id != RELEASE_KEY_ID {
            return Err(ManifestError::SignatureScheme);
        }
        if RELEASE_PUBLIC_KEY_B64.starts_with("REPLACE_") {
            return Err(ManifestError::SignatureScheme);
        }
        self.verify_signature_with_key(RELEASE_PUBLIC_KEY_B64)
    }
}

pub fn parse_manifest(bytes: &[u8]) -> Result<ReleaseManifest, ManifestError> {
    if bytes.len() > MAX_MANIFEST_BYTES {
        return Err(ManifestError::TooLarge);
    }
    let manifest: ReleaseManifest =
        serde_json::from_slice(bytes).map_err(|e| ManifestError::Json(e.to_string()))?;
    manifest.validate()?;
    Ok(manifest)
}

/// SHA-256 digest as lowercase hex.
pub fn sha256_hex(data: &[u8]) -> String {
    let mut hasher = Sha256::new();
    hasher.update(data);
    hex::encode(hasher.finalize())
}

#[cfg(test)]
mod tests {
    use super::*;
    use ed25519_dalek::{Signer, SigningKey};

    fn test_manifest(version: &str) -> ReleaseManifest {
        let mut components = std::collections::BTreeMap::new();
        components.insert("engine".into(), version.into());
        components.insert("obsPlugin".into(), version.into());
        ReleaseManifest {
            schema: MANIFEST_SCHEMA,
            application_version: version.into(),
            components,
            channel: "stable".into(),
            min_obs_version: Some("31.0.0".into()),
            platform: "windows".into(),
            architecture: "x64".into(),
            mandatory: false,
            published_at: "2026-12-20T10:00:00Z".into(),
            notes: "Bug fixes.\n- Item one".into(),
            package: PackageInfo {
                url: "https://example.invalid/tld-4.1.0-win64.zip".into(),
                sha256: "a".repeat(64),
                size_bytes: 123_456,
            },
            signature: SignatureInfo {
                algorithm: SIGNATURE_ALGORITHM.into(),
                key_id: RELEASE_KEY_ID.into(),
                value: String::new(),
            },
        }
    }

    fn sign(m: &mut ReleaseManifest, key: &SigningKey) {
        let payload = m.canonical_payload_bytes().unwrap();
        let sig = key.sign(&payload);
        m.signature.value = base64::engine::general_purpose::STANDARD.encode(sig.to_bytes());
    }

    #[test]
    fn valid_signature_verifies() {
        let key = SigningKey::from_bytes(&[7u8; 32]);
        let public =
            base64::engine::general_purpose::STANDARD.encode(key.verifying_key().to_bytes());
        let mut m = test_manifest("4.1.0");
        sign(&mut m, &key);
        m.verify_signature_with_key(&public).unwrap();
    }

    #[test]
    fn tampering_any_signed_field_fails() {
        let key = SigningKey::from_bytes(&[9u8; 32]);
        let public =
            base64::engine::general_purpose::STANDARD.encode(key.verifying_key().to_bytes());
        let mut m = test_manifest("4.1.0");
        sign(&mut m, &key);

        let mut a = m.clone();
        a.application_version = "9.9.9".into();
        assert_eq!(
            a.verify_signature_with_key(&public),
            Err(ManifestError::SignatureInvalid)
        );

        let mut b = m.clone();
        b.package.sha256 = "b".repeat(64);
        assert_eq!(
            b.verify_signature_with_key(&public),
            Err(ManifestError::SignatureInvalid)
        );

        let mut c = m.clone();
        c.mandatory = true;
        assert_eq!(
            c.verify_signature_with_key(&public),
            Err(ManifestError::SignatureInvalid)
        );

        let mut d = m.clone();
        d.notes.push_str("evil");
        assert_eq!(
            d.verify_signature_with_key(&public),
            Err(ManifestError::SignatureInvalid)
        );

        let mut e = m.clone();
        e.components.insert("engine".into(), "9.9.9".into());
        assert_eq!(
            e.verify_signature_with_key(&public),
            Err(ManifestError::SignatureInvalid)
        );
    }

    #[test]
    fn wrong_key_fails() {
        let key = SigningKey::from_bytes(&[1u8; 32]);
        let other = SigningKey::from_bytes(&[2u8; 32]);
        let other_public =
            base64::engine::general_purpose::STANDARD.encode(other.verifying_key().to_bytes());
        let mut m = test_manifest("4.1.0");
        sign(&mut m, &key);
        assert_eq!(
            m.verify_signature_with_key(&other_public),
            Err(ManifestError::SignatureInvalid)
        );
    }

    #[test]
    fn validation_rejects_bad_fields() {
        let mut m = test_manifest("4.1.0");
        m.package.url = "http://evil.example/x.zip".into();
        assert!(matches!(m.validate(), Err(ManifestError::PackageUrl(_))));
        m.package.url = "https://example.invalid/x.zip".into();
        m.package.sha256 = "XYZ".into();
        assert_eq!(m.validate(), Err(ManifestError::Sha256));
        m.package.sha256 = "A".repeat(64);
        assert_eq!(m.validate(), Err(ManifestError::Sha256));
        m.package.sha256 = "a".repeat(64);
        m.schema = 2;
        assert_eq!(m.validate(), Err(ManifestError::Schema(2)));
    }

    #[test]
    fn loopback_http_package_url_allowed_for_local_testing() {
        let mut m = test_manifest("4.1.0");
        m.package.url = "http://127.0.0.1:8080/pkg.zip".into();
        m.validate().unwrap();
    }

    #[test]
    fn version_ordering() {
        assert_eq!(compare_versions("4.1.0", "4.0.0"), Some(Ordering::Greater));
        assert_eq!(compare_versions("v4.0.0", "4.0.0"), Some(Ordering::Equal));
        assert_eq!(
            compare_versions("4.0.0-beta.1", "4.0.0"),
            Some(Ordering::Less)
        );
        assert_eq!(compare_versions("4.0.10", "4.0.9"), Some(Ordering::Greater));
        assert_eq!(compare_versions("4.0", "4.0.0"), None);
        assert_eq!(compare_versions("abc", "4.0.0"), None);
    }

    #[test]
    fn parse_manifest_enforces_size_limit() {
        let huge = vec![b' '; MAX_MANIFEST_BYTES + 1];
        assert_eq!(parse_manifest(&huge), Err(ManifestError::TooLarge));
    }
}
