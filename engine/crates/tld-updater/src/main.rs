//! TikTok LIVE Dock updater.
//!
//! Runs as a separate process so the engine/OBS can be replaced safely:
//!
//! 1. Recover any interrupted previous install from its journal.
//! 2. Fetch the release manifest, verify its Ed25519 signature with the
//!    embedded public key, and check that the offered version is newer.
//! 3. Download the package, enforce the declared size and SHA-256.
//! 4. Extract it into staging with a strict allow-list and zip-slip defenses.
//! 5. Wait for OBS to close (optionally requesting a graceful close first).
//! 6. Install as a journaled transaction with backups, post-copy hash checks
//!    and automatic rollback. If OBS is installed in a protected directory the
//!    install step is delegated to an elevated helper; relaunching OBS happens
//!    from this non-elevated process so OBS itself stays un-elevated.
//! 7. Optionally relaunch OBS (only when the user chose "Update now" while
//!    not streaming; the plugin enforces the live-stream guard).
//!
//! Status is published as JSON to `--status-file`; the engine only polls this
//! file while an update process is active.

use futures_util::StreamExt;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use std::collections::HashSet;
use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::time::{Duration, Instant};
use tld_update_core::{
    compare_versions, parse_manifest, ManifestError, ReleaseManifest, MAX_MANIFEST_BYTES,
};

const MAX_PACKAGE_BYTES: u64 = 512 * 1024 * 1024;
const MAX_ENTRIES: usize = 5000;
const MAX_SINGLE_FILE_BYTES: u64 = 250 * 1024 * 1024;
const MAX_TOTAL_UNCOMPRESSED: u64 = 700 * 1024 * 1024;
const CLOSE_WAIT_TIMEOUT: Duration = Duration::from_secs(45);
const EXIT_WAIT_TIMEOUT: Duration = Duration::from_secs(7 * 24 * 3600);
const STATUS_WRITE_INTERVAL: Duration = Duration::from_millis(200);

// ---------------------------------------------------------------------------
// CLI + status
// ---------------------------------------------------------------------------

#[derive(Debug, Clone)]
struct Options {
    manifest_url: String,
    current_version: String,
    obs_root: PathBuf,
    plugin_data_dir: PathBuf,
    status_file: PathBuf,
    obs_pid: u32,
    mode: String,
    close_obs: bool,
    relaunch_obs: Option<PathBuf>,
    // elevated helper / recovery
    apply_elevated: bool,
    staging_dir: Option<PathBuf>,
    backup_root: Option<PathBuf>,
    journal: Option<PathBuf>,
    result_file: Option<PathBuf>,
    recover_only: bool,
    recover_journal: Option<PathBuf>,
    version: Option<String>,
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

impl Options {
    fn parse(args: &[String]) -> Result<Self, String> {
        let obs_root = flag(args, "--obs-root").ok_or("--obs-root is required")?;
        let plugin_data_dir =
            flag(args, "--plugin-data-dir").ok_or("--plugin-data-dir is required")?;
        let status_file = flag(args, "--status-file").ok_or("--status-file is required")?;
        let apply_elevated = has_flag(args, "--apply-elevated");
        let recover_only = has_flag(args, "--recover-only");

        let opts = Options {
            manifest_url: flag(args, "--manifest-url").unwrap_or_default(),
            current_version: flag(args, "--current-version").unwrap_or_default(),
            obs_root: PathBuf::from(obs_root),
            plugin_data_dir: PathBuf::from(plugin_data_dir),
            status_file: PathBuf::from(status_file),
            obs_pid: flag(args, "--obs-pid")
                .and_then(|v| v.parse::<u32>().ok())
                .unwrap_or(0),
            mode: flag(args, "--mode").unwrap_or_else(|| "install_on_exit".into()),
            close_obs: has_flag(args, "--close-obs"),
            relaunch_obs: flag(args, "--relaunch-obs").map(PathBuf::from),
            apply_elevated,
            staging_dir: flag(args, "--staging-dir").map(PathBuf::from),
            backup_root: flag(args, "--backup-root").map(PathBuf::from),
            journal: flag(args, "--journal").map(PathBuf::from),
            result_file: flag(args, "--result-file").map(PathBuf::from),
            recover_only,
            recover_journal: flag(args, "--recover-journal").map(PathBuf::from),
            version: flag(args, "--version"),
        };
        if !apply_elevated && !recover_only {
            if opts.manifest_url.is_empty() {
                return Err("--manifest-url is required".into());
            }
            if opts.current_version.is_empty() {
                return Err("--current-version is required".into());
            }
            if opts.obs_pid == 0 {
                return Err("--obs-pid is required".into());
            }
            if opts.mode != "update_now" && opts.mode != "install_on_exit" {
                return Err("--mode must be update_now or install_on_exit".into());
            }
            if opts.close_obs && opts.relaunch_obs.is_none() {
                return Err("--close-obs requires --relaunch-obs so OBS can be reopened".into());
            }
        }
        if apply_elevated {
            for (present, name) in [
                (opts.staging_dir.is_some(), "--staging-dir"),
                (opts.backup_root.is_some(), "--backup-root"),
                (opts.journal.is_some(), "--journal"),
                (opts.result_file.is_some(), "--result-file"),
            ] {
                if !present {
                    return Err(format!("{name} is required with --apply-elevated"));
                }
            }
        }
        if recover_only && opts.recover_journal.is_none() {
            return Err("--recover-journal is required with --recover-only".into());
        }
        Ok(opts)
    }
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
struct StatusPayload {
    state: String,
    current_version: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    available_version: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    notes: Option<String>,
    mandatory: bool,
    #[serde(skip_serializing_if = "Option::is_none")]
    published_at: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    size_bytes: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    progress: Option<f64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    error: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    mode: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    checked_at_ms: Option<u64>,
    #[serde(skip_serializing_if = "Option::is_none")]
    manifest_url: Option<String>,
}

impl StatusPayload {
    fn new(opts: &Options, state: &str) -> Self {
        Self {
            state: state.into(),
            current_version: opts.current_version.clone(),
            available_version: None,
            notes: None,
            mandatory: false,
            published_at: None,
            size_bytes: None,
            progress: None,
            error: None,
            mode: Some(opts.mode.clone()),
            checked_at_ms: None,
            manifest_url: None,
        }
    }
}

fn write_status(opts: &Options, status: &StatusPayload) -> Result<(), String> {
    let bytes = serde_json::to_vec_pretty(status).map_err(|e| e.to_string())?;
    atomic_write(&opts.status_file, &bytes)
        .map_err(|e| format!("could not write update status: {e}"))
}

// ---------------------------------------------------------------------------
// Small file helpers
// ---------------------------------------------------------------------------

fn now_ms() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

fn atomic_write(path: &Path, data: &[u8]) -> std::io::Result<()> {
    if let Some(parent) = path.parent() {
        if !parent.as_os_str().is_empty() {
            fs::create_dir_all(parent)?;
        }
    }
    let tmp = path.with_file_name(format!(
        ".{}.tmp-{}",
        path.file_name().and_then(|n| n.to_str()).unwrap_or("file"),
        std::process::id()
    ));
    fs::write(&tmp, data)?;
    match fs::rename(&tmp, path) {
        Ok(()) => Ok(()),
        Err(first) => {
            let _ = fs::remove_file(path);
            fs::rename(&tmp, path).map_err(|_| {
                let _ = fs::remove_file(&tmp);
                first
            })
        }
    }
}

fn sanitize_version_dir(version: &str) -> String {
    version
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | '_') {
                c
            } else {
                '_'
            }
        })
        .take(48)
        .collect()
}

fn hash_file(path: &Path) -> Result<String, String> {
    let mut file = File::open(path).map_err(|e| format!("open {}: {e}", path.display()))?;
    let mut hasher = Sha256::new();
    let mut buf = [0u8; 64 * 1024];
    loop {
        let n = file
            .read(&mut buf)
            .map_err(|e| format!("read {}: {e}", path.display()))?;
        if n == 0 {
            break;
        }
        hasher.update(&buf[..n]);
    }
    Ok(hex::encode(hasher.finalize()))
}

// ---------------------------------------------------------------------------
// Manifest + download
// ---------------------------------------------------------------------------

async fn fetch_manifest_bytes(client: &reqwest::Client, url: &str) -> Result<Vec<u8>, String> {
    let fut = async {
        let response = client
            .get(url)
            .header("Accept", "application/json")
            .send()
            .await
            .map_err(|e| format!("could not reach update server: {e}"))?;
        let status = response.status();
        if !status.is_success() {
            return Err(format!("update server returned HTTP {status}"));
        }
        if let Some(len) = response.content_length() {
            if len as usize > MAX_MANIFEST_BYTES {
                return Err("update manifest is unexpectedly large".into());
            }
        }
        let mut out = Vec::new();
        let mut stream = response.bytes_stream();
        while let Some(chunk) = stream.next().await {
            let chunk = chunk.map_err(|e| format!("manifest download failed: {e}"))?;
            if out.len() + chunk.len() > MAX_MANIFEST_BYTES {
                return Err("update manifest exceeds the size limit".into());
            }
            out.extend_from_slice(&chunk);
        }
        Ok(out)
    };
    tokio::time::timeout(Duration::from_secs(25), fut)
        .await
        .map_err(|_| "timed out fetching the update manifest".to_string())?
}

async fn fetch_and_verify_manifest(
    client: &reqwest::Client,
    opts: &Options,
) -> Result<ReleaseManifest, String> {
    let bytes = fetch_manifest_bytes(client, &opts.manifest_url).await?;
    let manifest = parse_manifest(&bytes)
        .map_err(|e: ManifestError| format!("invalid update manifest: {e}"))?;
    manifest
        .verify_official()
        .map_err(|e| format!("update manifest failed signature verification: {e}"))?;
    if manifest.platform != "windows" || manifest.architecture != "x64" {
        return Err(format!(
            "update is for {}/{} but this build is windows/x64",
            manifest.platform, manifest.architecture
        ));
    }
    let newer = compare_versions(&manifest.application_version, &opts.current_version)
        .map(|o| o == std::cmp::Ordering::Greater)
        .unwrap_or(false);
    if !newer {
        return Err(format!(
            "offered version {} is not newer than installed version {}",
            manifest.application_version, opts.current_version
        ));
    }
    Ok(manifest)
}

fn manifest_base_status(opts: &Options, manifest: &ReleaseManifest) -> StatusPayload {
    let mut status = StatusPayload::new(opts, "downloading");
    status.available_version = Some(manifest.application_version.clone());
    status.notes = if manifest.notes.is_empty() {
        None
    } else {
        Some(manifest.notes.clone())
    };
    status.mandatory = manifest.mandatory;
    status.published_at = if manifest.published_at.is_empty() {
        None
    } else {
        Some(manifest.published_at.clone())
    };
    status.size_bytes = Some(manifest.package.size_bytes);
    status.checked_at_ms = Some(now_ms());
    status.manifest_url = Some(opts.manifest_url.clone());
    status
}

async fn download_package(
    client: &reqwest::Client,
    manifest: &ReleaseManifest,
    package_path: &Path,
    mut on_progress: impl FnMut(u64, u64),
) -> Result<(), String> {
    let part_path = package_path.with_extension("zip.part");
    let _ = fs::remove_file(&part_path);
    let response = client
        .get(&manifest.package.url)
        .send()
        .await
        .map_err(|e| format!("could not start package download: {e}"))?;
    let status = response.status();
    if !status.is_success() {
        return Err(format!("package download failed with HTTP {status}"));
    }
    if let Some(len) = response.content_length() {
        if len != manifest.package.size_bytes {
            return Err(format!(
                "package size mismatch: server advertises {len} bytes, manifest says {}",
                manifest.package.size_bytes
            ));
        }
    }
    let mut file =
        File::create(&part_path).map_err(|e| format!("could not create download file: {e}"))?;
    let mut hasher = Sha256::new();
    let mut downloaded: u64 = 0;
    let mut stream = response.bytes_stream();
    while let Some(chunk) = stream.next().await {
        let chunk = chunk.map_err(|e| format!("package download interrupted: {e}"))?;
        downloaded = downloaded.saturating_add(chunk.len() as u64);
        if downloaded > manifest.package.size_bytes || downloaded > MAX_PACKAGE_BYTES {
            let _ = fs::remove_file(&part_path);
            return Err("downloaded package is larger than the manifest declares".into());
        }
        hasher.update(&chunk);
        file.write_all(&chunk)
            .map_err(|e| format!("could not write package download: {e}"))?;
        on_progress(downloaded, manifest.package.size_bytes);
    }
    file.sync_all()
        .map_err(|e| format!("could not flush package download: {e}"))?;
    drop(file);
    if downloaded != manifest.package.size_bytes {
        let _ = fs::remove_file(&part_path);
        return Err(format!(
            "package download incomplete: got {downloaded} of {} bytes",
            manifest.package.size_bytes
        ));
    }
    let digest = hex::encode(hasher.finalize());
    if digest != manifest.package.sha256 {
        let _ = fs::remove_file(&part_path);
        return Err(
            "package checksum does not match the signed manifest (download rejected)".into(),
        );
    }
    fs::rename(&part_path, package_path)
        .map_err(|e| format!("could not finalize package download: {e}"))?;
    Ok(())
}

// ---------------------------------------------------------------------------
// Package path validation + extraction
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, PartialEq, Eq)]
enum PackageFile {
    PluginDll,
    EngineExe,
    Other(String),
}

fn is_reserved_windows_name(component: &str) -> bool {
    let base = component
        .split('.')
        .next()
        .unwrap_or(component)
        .trim()
        .to_ascii_uppercase();
    matches!(base.as_str(), "CON" | "PRN" | "AUX" | "NUL")
        || (base.len() == 4
            && (base.starts_with("COM") || base.starts_with("LPT"))
            && base.as_bytes()[3].is_ascii_digit())
}

/// Normalize and security-check a zip entry path. Returns forward-slash
/// relative path. Rejects absolute paths, drive letters, `..`, NUL, Windows
/// reserved names and trailing dots/spaces (which Windows would silently
/// rewrite, enabling collisions).
fn normalize_zip_path(raw: &str) -> Option<String> {
    if raw.is_empty() || raw.len() > 400 || raw.contains('\0') {
        return None;
    }
    let replaced = raw.replace('\\', "/");
    if replaced.starts_with('/') || replaced.ends_with('/') {
        return None;
    }
    let mut parts: Vec<&str> = Vec::new();
    for part in replaced.split('/') {
        if part.is_empty() || part == "." {
            continue;
        }
        if part == ".." {
            return None;
        }
        if part.contains(':')
            || part.ends_with('.')
            || part.ends_with(' ')
            || is_reserved_windows_name(part)
        {
            return None;
        }
        parts.push(part);
    }
    if parts.is_empty() {
        return None;
    }
    Some(parts.join("/"))
}

fn classify_package_file(rel: &str) -> Result<PackageFile, String> {
    if rel == "obs-plugins/64bit/tiktok-live-dock.dll" {
        return Ok(PackageFile::PluginDll);
    }
    let rest = rel
        .strip_prefix("plugin-data/")
        .ok_or_else(|| format!("file '{rel}' is outside the allowed package layout"))?;
    let lower = rest.to_ascii_lowercase();
    if lower == "engine/tld-engine.exe" {
        return Ok(PackageFile::EngineExe);
    }
    if lower == "version" || lower.starts_with("licenses/") {
        return Ok(PackageFile::Other(rest.to_string()));
    }
    if lower.starts_with("sounds/") {
        if !lower.ends_with(".wav") {
            return Err(format!("sound file '{rel}' must be a .wav"));
        }
        return Ok(PackageFile::Other(rest.to_string()));
    }
    if lower.starts_with("engine/connector-bridge/") {
        if lower.contains("/node_modules/") || lower.ends_with("/node_modules") {
            return Err(format!(
                "connector dependencies may not be replaced by an app update: '{rel}'"
            ));
        }
        return Ok(PackageFile::Other(rest.to_string()));
    }
    Err(format!(
        "file '{rel}' is not permitted in an update package"
    ))
}

fn extract_package(zip_path: &Path, staging_dir: &Path) -> Result<(), String> {
    if staging_dir.exists() {
        fs::remove_dir_all(staging_dir)
            .map_err(|e| format!("could not clear staging directory: {e}"))?;
    }
    fs::create_dir_all(staging_dir)
        .map_err(|e| format!("could not create staging directory: {e}"))?;
    let file = File::open(zip_path).map_err(|e| format!("could not open package: {e}"))?;
    let mut archive = zip::ZipArchive::new(file)
        .map_err(|e| format!("package is not a valid zip archive: {e}"))?;
    if archive.len() > MAX_ENTRIES {
        return Err("package contains too many entries".into());
    }
    let mut seen: HashSet<String> = HashSet::new();
    let mut total_uncompressed: u64 = 0;
    let mut has_dll = false;
    let mut has_engine = false;

    for i in 0..archive.len() {
        let mut entry = archive
            .by_index(i)
            .map_err(|e| format!("could not read package entry {i}: {e}"))?;
        if entry.is_dir() || entry.name().ends_with('/') || entry.name().ends_with('\\') {
            continue;
        }
        if let Some(mode) = entry.unix_mode() {
            if mode & 0o170000 == 0o120000 {
                return Err(format!(
                    "package entry '{}' is a symbolic link",
                    entry.name()
                ));
            }
        }
        let rel = normalize_zip_path(entry.name())
            .ok_or_else(|| format!("package entry '{}' has an unsafe path", entry.name()))?;
        let class = classify_package_file(&rel)?;
        if !seen.insert(rel.clone()) {
            return Err(format!("package contains duplicate entry '{rel}'"));
        }
        let declared = entry.size();
        if declared > MAX_SINGLE_FILE_BYTES {
            return Err(format!("package entry '{rel}' is too large"));
        }
        total_uncompressed = total_uncompressed.saturating_add(declared);
        if total_uncompressed > MAX_TOTAL_UNCOMPRESSED {
            return Err("package expands beyond the allowed size".into());
        }
        let dest = staging_dir.join(rel.replace('/', std::path::MAIN_SEPARATOR_STR));
        if let Some(parent) = dest.parent() {
            fs::create_dir_all(parent)
                .map_err(|e| format!("could not create staging folder: {e}"))?;
        }
        let mut out =
            File::create(&dest).map_err(|e| format!("could not write staged file: {e}"))?;
        // Bound actual bytes too, in case a malformed archive misstates sizes.
        let limit = declared.min(MAX_SINGLE_FILE_BYTES);
        let mut limited = (&mut entry).take(limit + 1);
        let copied = std::io::copy(&mut limited, &mut out)
            .map_err(|e| format!("could not extract '{rel}': {e}"))?;
        if copied > limit {
            return Err(format!(
                "package entry '{rel}' expanded beyond its declared size"
            ));
        }
        if copied != declared {
            return Err(format!("package entry '{rel}' is truncated"));
        }
        out.sync_all().ok();
        drop(out);
        // Reading to EOF also makes the zip crate verify the CRC-32.
        let mut tail = [0u8; 1];
        if entry
            .read(&mut tail)
            .map_err(|e| format!("corrupt package entry '{rel}': {e}"))?
            != 0
        {
            return Err(format!(
                "package entry '{rel}' contains more data than declared"
            ));
        }
        match class {
            PackageFile::PluginDll => has_dll = true,
            PackageFile::EngineExe => has_engine = true,
            PackageFile::Other(_) => {}
        }
    }

    if !has_dll || !has_engine {
        return Err(
            "update package is incomplete (missing plugin DLL or engine executable)".into(),
        );
    }
    Ok(())
}

// ---------------------------------------------------------------------------
// Journaled install transaction
// ---------------------------------------------------------------------------

#[derive(Debug, Clone, Serialize, Deserialize)]
struct JournalEntry {
    dest: String,
    backup: String,
    existed: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct InstallJournal {
    version: String,
    entries: Vec<JournalEntry>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
struct ApplyResult {
    ok: bool,
    #[serde(default)]
    error: Option<String>,
}

fn write_result(path: &Path, ok: bool, error: Option<String>) {
    let payload = ApplyResult { ok, error };
    if let Ok(bytes) = serde_json::to_vec(&payload) {
        let _ = atomic_write(path, &bytes);
    }
}

struct PlannedFile {
    staged: PathBuf,
    dest: PathBuf,
    backup: PathBuf,
    rel: String,
}

fn collect_files_recursive(
    root: &Path,
    current: &Path,
    out: &mut Vec<(String, PathBuf)>,
) -> Result<(), String> {
    let entries = fs::read_dir(current).map_err(|e| format!("read staging directory: {e}"))?;
    for entry in entries {
        let entry = entry.map_err(|e| format!("read staging directory: {e}"))?;
        let path = entry.path();
        let meta = fs::symlink_metadata(&path).map_err(|e| format!("inspect staged file: {e}"))?;
        if meta.file_type().is_symlink() {
            return Err("staging contains a symbolic link".into());
        }
        if meta.is_dir() {
            collect_files_recursive(root, &path, out)?;
        } else if meta.is_file() {
            let rel = path
                .strip_prefix(root)
                .map_err(|_| "staged path escaped staging directory".to_string())?;
            let rel_str = rel
                .components()
                .map(|c| c.as_os_str().to_string_lossy().to_string())
                .collect::<Vec<_>>()
                .join("/");
            out.push((rel_str, path));
        }
    }
    Ok(())
}

fn plan_install(
    obs_root: &Path,
    plugin_data_dir: &Path,
    staging_dir: &Path,
    backup_root: &Path,
) -> Result<Vec<PlannedFile>, String> {
    let mut files = Vec::new();
    collect_files_recursive(staging_dir, staging_dir, &mut files)?;
    files.sort_by(|a, b| a.0.cmp(&b.0));
    if files.is_empty() {
        return Err("staging directory is empty".into());
    }
    let mut planned = Vec::new();
    let mut seen_dests: HashSet<PathBuf> = HashSet::new();
    let mut has_dll = false;
    let mut has_engine = false;
    for (rel, staged) in files {
        // Validate using the same rules as extraction (defense in depth even
        // for the elevated helper, which receives paths from its parent).
        if normalize_zip_path(&rel).as_deref() != Some(rel.as_str()) {
            return Err(format!("staged path '{rel}' is not normalized"));
        }
        let dest = match classify_package_file(&rel)? {
            PackageFile::PluginDll => {
                has_dll = true;
                obs_root
                    .join("obs-plugins")
                    .join("64bit")
                    .join("tiktok-live-dock.dll")
            }
            PackageFile::EngineExe => {
                has_engine = true;
                plugin_data_dir.join("engine").join("tld-engine.exe")
            }
            PackageFile::Other(rest) => {
                plugin_data_dir.join(rest.replace('/', std::path::MAIN_SEPARATOR_STR))
            }
        };
        if !seen_dests.insert(dest.clone()) {
            return Err(format!(
                "two package files map to the same destination ({rel})"
            ));
        }
        let backup = backup_root.join(rel.replace('/', std::path::MAIN_SEPARATOR_STR));
        planned.push(PlannedFile {
            staged,
            dest,
            backup,
            rel,
        });
    }
    if !has_dll || !has_engine {
        return Err("staged package is incomplete".into());
    }
    Ok(planned)
}

fn rollback_from_journal(journal_path: &Path) -> Result<(), String> {
    if !journal_path.exists() {
        return Ok(());
    }
    let raw = fs::read(journal_path).map_err(|e| format!("read install journal: {e}"))?;
    let journal: InstallJournal =
        serde_json::from_slice(&raw).map_err(|e| format!("install journal is unreadable: {e}"))?;
    for entry in journal.entries.iter().rev() {
        let dest = PathBuf::from(&entry.dest);
        let backup = PathBuf::from(&entry.backup);
        if entry.existed {
            if !backup.is_file() {
                return Err(format!(
                    "cannot roll back {}: backup file is missing",
                    dest.display()
                ));
            }
            replace_file_from(&backup, &dest)
                .map_err(|e| format!("rollback of {} failed: {e}", dest.display()))?;
        } else if dest.exists() {
            fs::remove_file(&dest)
                .map_err(|e| format!("rollback could not remove {}: {e}", dest.display()))?;
        }
    }
    fs::remove_file(journal_path).map_err(|e| format!("could not remove install journal: {e}"))?;
    Ok(())
}

fn replace_file_from(source: &Path, dest: &Path) -> std::io::Result<()> {
    if let Some(parent) = dest.parent() {
        fs::create_dir_all(parent)?;
    }
    let tmp = dest.with_file_name(format!(
        ".{}.tld-tmp-{}",
        dest.file_name().and_then(|n| n.to_str()).unwrap_or("file"),
        std::process::id()
    ));
    fs::copy(source, &tmp)?;
    let mut last_err = None;
    for attempt in 0..6 {
        match fs::rename(&tmp, dest) {
            Ok(()) => return Ok(()),
            Err(e) => {
                last_err = Some(e);
                std::thread::sleep(Duration::from_millis(60 + attempt * 80));
            }
        }
    }
    let _ = fs::remove_file(&tmp);
    Err(last_err.unwrap_or_else(|| std::io::Error::other("rename failed")))
}

fn apply_transaction(
    obs_root: &Path,
    plugin_data_dir: &Path,
    staging_dir: &Path,
    backup_root: &Path,
    journal_path: &Path,
    version: &str,
) -> Result<(), String> {
    if backup_root.exists() {
        fs::remove_dir_all(backup_root)
            .map_err(|e| format!("could not clear backup directory: {e}"))?;
    }
    fs::create_dir_all(backup_root)
        .map_err(|e| format!("could not create backup directory: {e}"))?;
    let planned = plan_install(obs_root, plugin_data_dir, staging_dir, backup_root)?;

    // 1. Back up every existing destination before touching any target.
    let mut entries = Vec::with_capacity(planned.len());
    for item in &planned {
        let existed = item.dest.is_file();
        if existed {
            if let Some(parent) = item.backup.parent() {
                fs::create_dir_all(parent)
                    .map_err(|e| format!("could not create backup folder: {e}"))?;
            }
            fs::copy(&item.dest, &item.backup)
                .map_err(|e| format!("could not back up {}: {e}", item.dest.display()))?;
        }
        entries.push(JournalEntry {
            dest: item.dest.to_string_lossy().to_string(),
            backup: item.backup.to_string_lossy().to_string(),
            existed,
        });
    }

    // 2. Persist the journal BEFORE modifying any destination.
    let journal = InstallJournal {
        version: version.to_string(),
        entries,
    };
    let journal_bytes = serde_json::to_vec_pretty(&journal).map_err(|e| e.to_string())?;
    atomic_write(journal_path, &journal_bytes)
        .map_err(|e| format!("could not write install journal: {e}"))?;

    // 3. Copy staged files into place and verify each copy.
    let apply_result: Result<(), String> = (|| {
        for item in &planned {
            replace_file_from(&item.staged, &item.dest)
                .map_err(|e| format!("could not install {}: {e}", item.dest.display()))?;
            let dest_hash = hash_file(&item.dest)?;
            let staged_hash = hash_file(&item.staged)?;
            if dest_hash != staged_hash {
                return Err(format!(
                    "verification failed after copying {} (hash mismatch)",
                    item.rel
                ));
            }
        }
        Ok(())
    })();

    match apply_result {
        Ok(()) => {
            fs::remove_file(journal_path).map_err(|e| format!("could not finish install journal: {e}"))?;
            Ok(())
        }
        Err(apply_err) => match rollback_from_journal(journal_path) {
            Ok(()) => Err(format!("{apply_err}; previous files were restored")),
            Err(rollback_err) => Err(format!(
                "{apply_err}; rollback also failed ({rollback_err}). Restore will be retried on next start"
            )),
        },
    }
}

// ---------------------------------------------------------------------------
// Waiting for OBS, elevation, relaunch
// ---------------------------------------------------------------------------

enum WaitOutcome {
    Exited,
    TimedOut,
}

#[cfg(windows)]
fn wait_for_pid_exit(pid: u32, timeout: Duration) -> Result<WaitOutcome, String> {
    use windows_sys::Win32::Foundation::{CloseHandle, GetLastError, WAIT_OBJECT_0, WAIT_TIMEOUT};
    use windows_sys::Win32::System::Threading::{
        OpenProcess, WaitForSingleObject, PROCESS_SYNCHRONIZE,
    };
    if pid == 0 {
        return Ok(WaitOutcome::Exited);
    }
    let handle = unsafe { OpenProcess(PROCESS_SYNCHRONIZE, 0, pid) };
    if handle.is_null() {
        let err = unsafe { GetLastError() };
        // Invalid parameter means there is no process with that pid. Access
        // denied (unlikely for same-user OBS) is reported instead of guessing.
        const ERROR_INVALID_PARAMETER: u32 = 87;
        if err == ERROR_INVALID_PARAMETER {
            return Ok(WaitOutcome::Exited);
        }
        return Err(format!(
            "could not monitor OBS process {pid} (Windows error {err})"
        ));
    }
    let timeout_ms = timeout.as_millis().min(u32::MAX as u128) as u32;
    let result = unsafe { WaitForSingleObject(handle, timeout_ms) };
    unsafe { CloseHandle(handle) };
    if result == WAIT_OBJECT_0 {
        Ok(WaitOutcome::Exited)
    } else if result == WAIT_TIMEOUT {
        Ok(WaitOutcome::TimedOut)
    } else {
        Err(format!(
            "waiting for OBS process {pid} failed (code {result})"
        ))
    }
}

#[cfg(not(windows))]
fn wait_for_pid_exit(pid: u32, timeout: Duration) -> Result<WaitOutcome, String> {
    let start = Instant::now();
    loop {
        if !Path::new(&format!("/proc/{pid}")).exists() {
            return Ok(WaitOutcome::Exited);
        }
        if start.elapsed() >= timeout {
            return Ok(WaitOutcome::TimedOut);
        }
        std::thread::sleep(Duration::from_millis(250));
    }
}

#[cfg(windows)]
fn request_graceful_obs_close(pid: u32) {
    use std::os::windows::process::CommandExt;
    const CREATE_NO_WINDOW: u32 = 0x0800_0000;
    // taskkill without /F posts WM_CLOSE to the process's top-level windows.
    let _ = std::process::Command::new("taskkill.exe")
        .args(["/PID", &pid.to_string()])
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null())
        .creation_flags(CREATE_NO_WINDOW)
        .status();
}

#[cfg(not(windows))]
fn request_graceful_obs_close(_pid: u32) {}

#[cfg(windows)]
fn run_elevated_wait(exe: &Path, params: &str, timeout_ms: u32) -> Result<i32, String> {
    use windows_sys::Win32::Foundation::{CloseHandle, GetLastError};
    use windows_sys::Win32::System::Threading::{GetExitCodeProcess, WaitForSingleObject};
    use windows_sys::Win32::UI::Shell::{
        ShellExecuteExW, SEE_MASK_NOCLOSEPROCESS, SHELLEXECUTEINFOW,
    };
    use windows_sys::Win32::UI::WindowsAndMessaging::SW_SHOWNORMAL;

    let to_wide = |s: &str| -> Vec<u16> { s.encode_utf16().chain(std::iter::once(0)).collect() };
    let verb = to_wide("runas");
    let file = to_wide(&exe.to_string_lossy());
    let parameters = to_wide(params);
    let mut info: SHELLEXECUTEINFOW = unsafe { std::mem::zeroed() };
    info.cbSize = std::mem::size_of::<SHELLEXECUTEINFOW>() as u32;
    info.fMask = SEE_MASK_NOCLOSEPROCESS;
    info.lpVerb = verb.as_ptr();
    info.lpFile = file.as_ptr();
    info.lpParameters = parameters.as_ptr();
    info.nShow = SW_SHOWNORMAL;
    let ok = unsafe { ShellExecuteExW(&mut info) };
    if ok == 0 {
        let err = unsafe { GetLastError() };
        const ERROR_CANCELLED: u32 = 1223;
        if err == ERROR_CANCELLED {
            return Err(
                "administrator permission was declined; the update was not installed".into(),
            );
        }
        return Err(format!(
            "could not start the elevated installer (Windows error {err})"
        ));
    }
    if info.hProcess.is_null() {
        return Err("elevated installer did not start".into());
    }
    let wait = unsafe { WaitForSingleObject(info.hProcess, timeout_ms) };
    let result = if wait == 0 {
        let mut code: u32 = 1;
        unsafe { GetExitCodeProcess(info.hProcess, &mut code) };
        Ok(code as i32)
    } else {
        Err("timed out waiting for the elevated installer".to_string())
    };
    unsafe { CloseHandle(info.hProcess) };
    result
}

#[cfg(not(windows))]
fn run_elevated_wait(_exe: &Path, _params: &str, _timeout_ms: u32) -> Result<i32, String> {
    Err("elevation is only supported on Windows".into())
}

fn read_apply_result(path: &Path) -> Result<ApplyResult, String> {
    let raw =
        fs::read(path).map_err(|e| format!("installer helper did not produce a result: {e}"))?;
    serde_json::from_slice(&raw).map_err(|e| format!("installer helper result is unreadable: {e}"))
}

fn env_flag(name: &str) -> bool {
    std::env::var(name)
        .map(|v| v == "1" || v.eq_ignore_ascii_case("true"))
        .unwrap_or(false)
}

/// Test/development hook: force the elevated-helper code path even when the
/// target directory is writable, or skip it. Never enabled in normal use.
fn should_use_elevated_helper(obs_root: &Path) -> Result<bool, String> {
    if std::env::var("TLD_FORCE_ELEVATED")
        .map(|v| v == "1")
        .unwrap_or(false)
    {
        return Ok(true);
    }
    if env_flag("TLD_DISABLE_ELEVATION") {
        return Ok(false);
    }
    let dll_dir = obs_root.join("obs-plugins").join("64bit");
    if !dll_dir.is_dir() {
        return Err(format!(
            "OBS plugins folder not found at {}; is OBS installed there?",
            dll_dir.display()
        ));
    }
    // Try creating a temporary file next to the plugin DLL. This is exactly
    // what the install transaction needs, so success means no elevation is
    // required.
    let probe = dll_dir.join(format!(".tld-write-probe-{}", std::process::id()));
    match fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&probe)
    {
        Ok(_) => {
            let _ = fs::remove_file(&probe);
            Ok(false)
        }
        Err(e) if e.kind() == std::io::ErrorKind::PermissionDenied => Ok(true),
        Err(e) => Err(format!("could not check write access to OBS folder: {e}")),
    }
}

fn relaunch_obs(obs_exe: &Path) -> Result<(), String> {
    if !obs_exe.is_file() {
        return Err(format!("OBS executable not found at {}", obs_exe.display()));
    }
    let cwd = obs_exe
        .parent()
        .ok_or_else(|| "OBS executable path has no parent directory".to_string())?;
    let mut command = std::process::Command::new(obs_exe);
    command
        .current_dir(cwd)
        .stdin(std::process::Stdio::null())
        .stdout(std::process::Stdio::null())
        .stderr(std::process::Stdio::null());
    #[cfg(windows)]
    {
        use std::os::windows::process::CommandExt;
        // Detach from the updater's console/job where possible.
        command.creation_flags(0x0000_0008 | 0x0000_0200); // DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP
    }
    command
        .spawn()
        .map_err(|e| format!("OBS was updated but could not be restarted automatically: {e}"))?;
    Ok(())
}

// ---------------------------------------------------------------------------
// Elevated helper / recovery entry points
// ---------------------------------------------------------------------------

fn run_apply_elevated(opts: &Options) -> Result<(), String> {
    let staging = opts.staging_dir.as_ref().unwrap();
    let backup = opts.backup_root.as_ref().unwrap();
    let journal = opts.journal.as_ref().unwrap();
    let result_file = opts.result_file.as_ref().unwrap();
    let version = opts.version.clone().unwrap_or_else(|| "unknown".into());
    match apply_transaction(
        &opts.obs_root,
        &opts.plugin_data_dir,
        staging,
        backup,
        journal,
        &version,
    ) {
        Ok(()) => {
            write_result(result_file, true, None);
            Ok(())
        }
        Err(e) => {
            write_result(result_file, false, Some(e.clone()));
            Err(e)
        }
    }
}

fn run_recover_only(opts: &Options) -> Result<(), String> {
    let journal = opts.recover_journal.as_ref().unwrap();
    let result_file = opts.result_file.as_ref().unwrap();
    match rollback_from_journal(journal) {
        Ok(()) => {
            write_result(result_file, true, None);
            Ok(())
        }
        Err(e) => {
            write_result(result_file, false, Some(e.clone()));
            Err(e)
        }
    }
}

fn recover_interrupted_install(opts: &Options, exe: &Path) -> Result<(), String> {
    let journal = opts
        .plugin_data_dir
        .join("updates")
        .join("install-journal.json");
    if !journal.exists() {
        return Ok(());
    }
    match rollback_from_journal(&journal) {
        Ok(()) => Ok(()),
        Err(direct_err) => {
            // The previous run may have stopped mid-install into Program Files;
            // rollback may need the same elevation the install needed.
            let result_file = journal.with_file_name("recover-result.json");
            let _ = fs::remove_file(&result_file);
            let params = format!(
                "--recover-only --recover-journal \"{}\" --result-file \"{}\" --obs-root \"{}\" --plugin-data-dir \"{}\" --status-file \"{}\"",
                journal.display(),
                result_file.display(),
                opts.obs_root.display(),
                opts.plugin_data_dir.display(),
                opts.status_file.display()
            );
            let _ = run_elevated_wait(exe, &params, 300_000);
            match read_apply_result(&result_file) {
                Ok(result) if result.ok => {
                    let _ = fs::remove_file(&result_file);
                    Ok(())
                }
                Ok(result) => Err(format!(
                    "a previous interrupted update could not be rolled back: {}",
                    result.error.unwrap_or(direct_err)
                )),
                Err(_) => Err(format!(
                    "a previous interrupted update could not be rolled back: {direct_err}"
                )),
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Main update flow
// ---------------------------------------------------------------------------

async fn run_update(opts: &Options, exe: &Path) -> Result<(), String> {
    // 1. Recover interrupted install first, before touching anything.
    recover_interrupted_install(opts, exe)?;

    let mut status = StatusPayload::new(opts, "downloading");
    status.checked_at_ms = Some(now_ms());
    status.manifest_url = Some(opts.manifest_url.clone());
    status.progress = Some(0.0);
    write_status(opts, &status)?;

    let client = reqwest::Client::builder()
        .user_agent(format!(
            "TikTokLIVEDock-Updater/{}",
            env!("CARGO_PKG_VERSION")
        ))
        .connect_timeout(Duration::from_secs(15))
        .build()
        .map_err(|e| format!("could not initialize HTTP client: {e}"))?;

    let manifest = match fetch_and_verify_manifest(&client, opts).await {
        Ok(m) => m,
        Err(e) => {
            let mut failed = StatusPayload::new(opts, "failed");
            failed.error = Some(e.clone());
            failed.checked_at_ms = Some(now_ms());
            let _ = write_status(opts, &failed);
            return Err(e);
        }
    };

    let updates_root = opts.plugin_data_dir.join("updates");
    let safe_version = sanitize_version_dir(&manifest.application_version);
    let work_dir = updates_root.join(&safe_version);
    let package_path = work_dir.join("package.zip");
    let staging_dir = work_dir.join("staging");
    let backup_root = work_dir.join("backup");
    let journal_path = updates_root.join("install-journal.json");
    let result_file = work_dir.join("apply-result.json");

    let cleanup_work = |keep: bool| {
        if !keep {
            let _ = fs::remove_dir_all(&work_dir);
        }
    };

    if let Err(e) = fs::create_dir_all(&work_dir) {
        return Err(format!("could not create update folder: {e}"));
    }

    let mut base = manifest_base_status(opts, &manifest);
    base.progress = Some(0.0);
    write_status(opts, &base)?;

    // 2. Download + checksum.
    let mut last_write = Instant::now();
    let mut last_pct = -1.0f64;
    let mut last_error: Option<String> = None;
    {
        let mut on_progress = |downloaded: u64, total: u64| {
            let progress = if total > 0 {
                downloaded as f64 / total as f64
            } else {
                0.0
            };
            let pct = (progress * 100.0).floor();
            if last_write.elapsed() >= STATUS_WRITE_INTERVAL || (pct - last_pct).abs() >= 1.0 {
                last_write = Instant::now();
                last_pct = pct;
                let mut s = base.clone();
                s.state = "downloading".into();
                s.progress = Some(progress.clamp(0.0, 1.0));
                let _ = write_status(opts, &s);
            }
        };
        if let Err(e) = download_package(&client, &manifest, &package_path, &mut on_progress).await
        {
            last_error = Some(e);
        }
    }
    if let Some(e) = last_error {
        let mut failed = base.clone();
        failed.state = "failed".into();
        failed.error = Some(e.clone());
        let _ = write_status(opts, &failed);
        cleanup_work(false);
        return Err(e);
    }

    // 3. Extract into staging with strict validation.
    if let Err(e) = extract_package(&package_path, &staging_dir) {
        let mut failed = base.clone();
        failed.state = "failed".into();
        failed.error = Some(e.clone());
        let _ = write_status(opts, &failed);
        cleanup_work(false);
        return Err(e);
    }
    let _ = fs::remove_file(&package_path);

    // 4. Wait for OBS to close. Never install while OBS is running.
    let mut waiting = base.clone();
    waiting.state = "waiting_for_exit".into();
    waiting.progress = None;
    write_status(opts, &waiting)?;

    if opts.close_obs {
        request_graceful_obs_close(opts.obs_pid);
        match wait_for_pid_exit(opts.obs_pid, CLOSE_WAIT_TIMEOUT) {
            Ok(WaitOutcome::Exited) => {}
            Ok(WaitOutcome::TimedOut) => {
                let msg = "OBS is still running, so the update was not installed. Close OBS to finish installing the downloaded update.".to_string();
                let mut failed = base.clone();
                failed.state = "failed".into();
                failed.error = Some(msg.clone());
                let _ = write_status(opts, &failed);
                return Err(msg);
            }
            Err(e) => {
                let mut failed = base.clone();
                failed.state = "failed".into();
                failed.error = Some(e.clone());
                let _ = write_status(opts, &failed);
                return Err(e);
            }
        }
    } else {
        // Download-only mode / install on next OBS exit. Keeps waiting in the
        // background; the engine is gone by the time this finishes, and the
        // next OBS start sees the updated files.
        match wait_for_pid_exit(opts.obs_pid, EXIT_WAIT_TIMEOUT) {
            Ok(WaitOutcome::Exited) => {}
            Ok(WaitOutcome::TimedOut) => {
                let msg =
                    "Timed out waiting for OBS to close; the downloaded update was not installed."
                        .to_string();
                let mut failed = base.clone();
                failed.state = "failed".into();
                failed.error = Some(msg.clone());
                let _ = write_status(opts, &failed);
                return Err(msg);
            }
            Err(e) => {
                let mut failed = base.clone();
                failed.state = "failed".into();
                failed.error = Some(e.clone());
                let _ = write_status(opts, &failed);
                return Err(e);
            }
        }
    }
    // Brief settle delay: file handles inside the exiting process are closing.
    tokio::time::sleep(Duration::from_millis(400)).await;

    // 5. Install.
    let mut installing = base.clone();
    installing.state = "installing".into();
    installing.progress = None;
    write_status(opts, &installing)?;

    let force_direct = env_flag("TLD_FORCE_DIRECT_INSTALL");
    let need_elevation = if force_direct {
        false
    } else {
        should_use_elevated_helper(&opts.obs_root)?
    };
    let install_result: Result<(), String> = if need_elevation {
        let _ = fs::remove_file(&result_file);
        let params = format!(
            "--apply-elevated --obs-root \"{}\" --plugin-data-dir \"{}\" --status-file \"{}\" --staging-dir \"{}\" --backup-root \"{}\" --journal \"{}\" --result-file \"{}\" --version {}",
            opts.obs_root.display(),
            opts.plugin_data_dir.display(),
            opts.status_file.display(),
            staging_dir.display(),
            backup_root.display(),
            journal_path.display(),
            result_file.display(),
            safe_version
        );
        match run_elevated_wait(exe, &params, 300_000) {
            Ok(_code) => match read_apply_result(&result_file) {
                Ok(result) if result.ok => Ok(()),
                Ok(result) => Err(result
                    .error
                    .unwrap_or_else(|| "elevated installer failed".into())),
                Err(e) => Err(e),
            },
            Err(e) => Err(e),
        }
    } else {
        apply_transaction(
            &opts.obs_root,
            &opts.plugin_data_dir,
            &staging_dir,
            &backup_root,
            &journal_path,
            &safe_version,
        )
    };
    let _ = fs::remove_file(&result_file);

    if let Err(e) = install_result {
        let mut failed = base.clone();
        failed.state = "failed".into();
        failed.error = Some(e.clone());
        let _ = write_status(opts, &failed);
        // Keep work dir if a journal remains so recovery can retry.
        let journal_left = journal_path.exists();
        cleanup_work(journal_left);
        return Err(e);
    }

    // 6. Success. Clean up staging/backups before relaunching OBS.
    let relaunch = if opts.close_obs {
        opts.relaunch_obs.clone()
    } else {
        None
    };
    cleanup_work(false);

    let mut done = base.clone();
    done.state = "done".into();
    done.progress = None;
    write_status(opts, &done)?;

    if let Some(obs_exe) = relaunch {
        if let Err(e) = relaunch_obs(&obs_exe) {
            // Installation itself succeeded; report the relaunch problem.
            let mut warn = done;
            warn.error = Some(e.clone());
            let _ = write_status(opts, &warn);
            return Err(e);
        }
    }
    Ok(())
}

fn usage() {
    print!(
        "tld-updater — separate updater for TikTok LIVE Dock\n\n\
         Normal use (launched by the engine):\n\
         \x20 --manifest-url <url> --current-version <ver> --obs-root <dir>\n\
         \x20 --plugin-data-dir <dir> --status-file <file> --obs-pid <pid>\n\
         \x20 --mode <update_now|install_on_exit> [--close-obs --relaunch-obs <exe>]\n\n\
         Internal modes:\n\
         \x20 --apply-elevated ...   apply staging as a transaction (elevated helper)\n\
         \x20 --recover-only ...     roll back an interrupted install\n"
    );
}

fn main() -> ExitCode {
    let args: Vec<String> = std::env::args().skip(1).collect();
    if args.len() == 1 && (args[0] == "--version" || args[0] == "-V") {
        println!("tld-updater {}", env!("CARGO_PKG_VERSION"));
        return ExitCode::SUCCESS;
    }
    if args.iter().any(|a| a == "--help" || a == "-h") {
        usage();
        return ExitCode::SUCCESS;
    }
    let opts = match Options::parse(&args) {
        Ok(o) => o,
        Err(e) => {
            eprintln!("tld-updater: {e}");
            usage();
            return ExitCode::from(2);
        }
    };
    let exe = std::env::current_exe().unwrap_or_else(|_| PathBuf::from("tld-updater.exe"));

    if opts.apply_elevated {
        return match run_apply_elevated(&opts) {
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                eprintln!("tld-updater: {e}");
                ExitCode::FAILURE
            }
        };
    }
    if opts.recover_only {
        return match run_recover_only(&opts) {
            Ok(()) => ExitCode::SUCCESS,
            Err(e) => {
                eprintln!("tld-updater: {e}");
                ExitCode::FAILURE
            }
        };
    }

    let runtime = match tokio::runtime::Builder::new_multi_thread()
        .worker_threads(2)
        .enable_all()
        .build()
    {
        Ok(rt) => rt,
        Err(e) => {
            eprintln!("tld-updater: could not start async runtime: {e}");
            return ExitCode::FAILURE;
        }
    };
    match runtime.block_on(run_update(&opts, &exe)) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("tld-updater: {e}");
            // If run_update failed before writing a final status, make sure
            // the status file does not stay in a transient state.
            if let Ok(raw) = fs::read(&opts.status_file) {
                if let Ok(mut value) = serde_json::from_slice::<serde_json::Value>(&raw) {
                    let state = value.get("state").and_then(|v| v.as_str()).unwrap_or("");
                    if matches!(state, "downloading" | "waiting_for_exit" | "installing") {
                        value["state"] = serde_json::Value::String("failed".into());
                        value["error"] = serde_json::Value::String(e.clone());
                        if let Ok(bytes) = serde_json::to_vec_pretty(&value) {
                            let _ = atomic_write(&opts.status_file, &bytes);
                        }
                    }
                }
            }
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn zip_path_normalization_rejects_traversal_and_windows_tricks() {
        assert_eq!(
            normalize_zip_path("plugin-data/sounds/chime.wav").as_deref(),
            Some("plugin-data/sounds/chime.wav")
        );
        assert_eq!(
            normalize_zip_path("plugin-data\\sounds\\a.wav").as_deref(),
            Some("plugin-data/sounds/a.wav")
        );
        assert!(normalize_zip_path("../evil.txt").is_none());
        assert!(normalize_zip_path("plugin-data/../../evil.txt").is_none());
        assert!(normalize_zip_path("/etc/passwd").is_none());
        assert!(normalize_zip_path("C:/Windows/System32/evil.dll").is_none());
        assert!(normalize_zip_path("plugin-data/CON.txt").is_none());
        assert!(normalize_zip_path("plugin-data/com1").is_none());
        assert!(normalize_zip_path("plugin-data/trailing./x").is_none());
        assert!(normalize_zip_path("plugin-data/trailing /x").is_none());
        assert!(normalize_zip_path("plugin-data/a\0b").is_none());
        assert!(normalize_zip_path("").is_none());
        assert!(normalize_zip_path("plugin-data/").is_none());
    }

    #[test]
    fn package_allowlist_blocks_arbitrary_files() {
        assert_eq!(
            classify_package_file("obs-plugins/64bit/tiktok-live-dock.dll").unwrap(),
            PackageFile::PluginDll
        );
        assert_eq!(
            classify_package_file("plugin-data/engine/tld-engine.exe").unwrap(),
            PackageFile::EngineExe
        );
        assert!(classify_package_file("plugin-data/engine/tld-updater.exe").is_err());
        assert!(classify_package_file("plugin-data/engine/node/node.exe").is_err());
        assert!(
            classify_package_file("plugin-data/engine/connector-bridge/node_modules/x.js").is_err()
        );
        assert!(classify_package_file("plugin-data/engine/connector-bridge/bridge.mjs").is_ok());
        assert!(classify_package_file("plugin-data/sounds/custom.wav").is_ok());
        assert!(classify_package_file("plugin-data/sounds/custom.exe").is_err());
        assert!(classify_package_file("plugin-data/config.json").is_err());
        assert!(classify_package_file("obs-plugins/64bit/evil.dll").is_err());
        assert!(classify_package_file("autostart.bat").is_err());
    }

    fn temp_root(tag: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("tld-updater-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("obs/obs-plugins/64bit")).unwrap();
        fs::create_dir_all(dir.join("data/engine/connector-bridge")).unwrap();
        fs::create_dir_all(dir.join("data/sounds")).unwrap();
        fs::create_dir_all(dir.join("data/updates")).unwrap();
        dir
    }

    fn write(path: &Path, text: &str) {
        if let Some(p) = path.parent() {
            fs::create_dir_all(p).unwrap();
        }
        fs::write(path, text).unwrap();
    }

    #[test]
    fn transaction_installs_verifies_and_cleans_journal() {
        let root = temp_root("install");
        let obs = root.join("obs");
        let data = root.join("data");
        let staging = root.join("staging");
        let backup = root.join("backup");
        let journal = data.join("updates/install-journal.json");
        write(
            &obs.join("obs-plugins/64bit/tiktok-live-dock.dll"),
            "old-dll",
        );
        write(&data.join("sounds/keep.wav"), "keep");
        write(&data.join("VERSION"), "4.0.0");
        write(
            &staging.join("obs-plugins/64bit/tiktok-live-dock.dll"),
            "new-dll",
        );
        write(
            &staging.join("plugin-data/engine/tld-engine.exe"),
            "new-engine",
        );
        write(
            &staging.join("plugin-data/engine/connector-bridge/bridge.mjs"),
            "new-bridge",
        );
        write(&staging.join("plugin-data/VERSION"), "4.1.0");

        apply_transaction(&obs, &data, &staging, &backup, &journal, "4.1.0").unwrap();
        assert_eq!(
            fs::read_to_string(obs.join("obs-plugins/64bit/tiktok-live-dock.dll")).unwrap(),
            "new-dll"
        );
        assert_eq!(
            fs::read_to_string(data.join("engine/tld-engine.exe")).unwrap(),
            "new-engine"
        );
        assert_eq!(
            fs::read_to_string(data.join("engine/connector-bridge/bridge.mjs")).unwrap(),
            "new-bridge"
        );
        assert_eq!(fs::read_to_string(data.join("VERSION")).unwrap(), "4.1.0");
        assert_eq!(
            fs::read_to_string(data.join("sounds/keep.wav")).unwrap(),
            "keep"
        );
        assert!(!journal.exists());
        assert_eq!(
            fs::read_to_string(backup.join("obs-plugins/64bit/tiktok-live-dock.dll")).unwrap(),
            "old-dll"
        );
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn rollback_restores_previous_files_and_removes_new_ones() {
        let root = temp_root("rollback");
        let obs = root.join("obs");
        let data = root.join("data");
        let staging = root.join("staging");
        let backup = root.join("backup");
        let journal = data.join("updates/install-journal.json");
        write(
            &obs.join("obs-plugins/64bit/tiktok-live-dock.dll"),
            "old-dll",
        );
        write(
            &staging.join("obs-plugins/64bit/tiktok-live-dock.dll"),
            "new-dll",
        );
        write(
            &staging.join("plugin-data/engine/tld-engine.exe"),
            "new-engine",
        );
        write(&staging.join("plugin-data/sounds/new.wav"), "wav");

        // Simulate a crash after journaling + partial application.
        let planned = plan_install(&obs, &data, &staging, &backup).unwrap();
        let mut entries = Vec::new();
        for item in &planned {
            let existed = item.dest.is_file();
            if existed {
                fs::create_dir_all(item.backup.parent().unwrap()).unwrap();
                fs::copy(&item.dest, &item.backup).unwrap();
            }
            entries.push(JournalEntry {
                dest: item.dest.to_string_lossy().to_string(),
                backup: item.backup.to_string_lossy().to_string(),
                existed,
            });
        }
        atomic_write(
            &journal,
            &serde_json::to_vec(&InstallJournal {
                version: "4.1.0".into(),
                entries,
            })
            .unwrap(),
        )
        .unwrap();
        // Half of the install: DLL replaced and engine added, new.wav not yet.
        fs::copy(&planned[0].staged, &planned[0].dest).unwrap();
        fs::copy(&planned[1].staged, &planned[1].dest).unwrap();
        assert!(!data.join("sounds/new.wav").exists());

        rollback_from_journal(&journal).unwrap();
        assert_eq!(
            fs::read_to_string(obs.join("obs-plugins/64bit/tiktok-live-dock.dll")).unwrap(),
            "old-dll"
        );
        assert!(!data.join("engine/tld-engine.exe").exists());
        assert!(!journal.exists());
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn failed_apply_rolls_back_within_transaction() {
        let root = temp_root("tx-fail");
        let obs = root.join("obs");
        let data = root.join("data");
        let staging = root.join("staging");
        let backup = root.join("backup");
        let journal = data.join("updates/install-journal.json");
        write(
            &obs.join("obs-plugins/64bit/tiktok-live-dock.dll"),
            "old-dll",
        );
        write(
            &staging.join("obs-plugins/64bit/tiktok-live-dock.dll"),
            "new-dll",
        );
        write(
            &staging.join("plugin-data/engine/tld-engine.exe"),
            "new-engine",
        );
        // Block the engine destination: the parent path is a regular file, so
        // installing the engine fails after the DLL has already been replaced.
        fs::remove_dir_all(data.join("engine")).unwrap();
        write(&data.join("engine"), "blocker");
        let err = apply_transaction(&obs, &data, &staging, &backup, &journal, "4.1.0").unwrap_err();
        assert!(err.contains("restored"), "unexpected error: {err}");
        assert_eq!(
            fs::read_to_string(obs.join("obs-plugins/64bit/tiktok-live-dock.dll")).unwrap(),
            "old-dll"
        );
        assert!(!journal.exists());
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn extraction_enforces_allowlist_and_layout() {
        let root = temp_root("extract");
        let zip_path = root.join("pkg.zip");
        let staging = root.join("staging");
        {
            let file = File::create(&zip_path).unwrap();
            let mut zip = zip::ZipWriter::new(file);
            let opts: zip::write::SimpleFileOptions = zip::write::SimpleFileOptions::default();
            zip.start_file("obs-plugins/64bit/tiktok-live-dock.dll", opts)
                .unwrap();
            zip.write_all(b"dll").unwrap();
            zip.start_file("plugin-data/engine/tld-engine.exe", opts)
                .unwrap();
            zip.write_all(b"exe").unwrap();
            zip.start_file("plugin-data/sounds/chime.wav", opts)
                .unwrap();
            zip.write_all(b"wav").unwrap();
            zip.finish().unwrap();
        }
        extract_package(&zip_path, &staging).unwrap();
        assert!(staging
            .join("obs-plugins/64bit/tiktok-live-dock.dll")
            .is_file());
        assert!(staging.join("plugin-data/engine/tld-engine.exe").is_file());

        // Disallowed extra file rejects the entire package.
        let bad_zip = root.join("bad.zip");
        {
            let file = File::create(&bad_zip).unwrap();
            let mut zip = zip::ZipWriter::new(file);
            let opts: zip::write::SimpleFileOptions = zip::write::SimpleFileOptions::default();
            zip.start_file("obs-plugins/64bit/tiktok-live-dock.dll", opts)
                .unwrap();
            zip.write_all(b"dll").unwrap();
            zip.start_file("plugin-data/engine/tld-engine.exe", opts)
                .unwrap();
            zip.write_all(b"exe").unwrap();
            zip.start_file("evil/../../outside.txt", opts).unwrap();
            zip.write_all(b"bad").unwrap();
            zip.finish().unwrap();
        }
        let err = extract_package(&bad_zip, &staging).unwrap_err();
        assert!(
            err.contains("unsafe path") || err.contains("not permitted"),
            "unexpected: {err}"
        );
        assert!(!root.join("outside.txt").exists());
        let _ = fs::remove_dir_all(&root);
    }

    #[test]
    fn extraction_rejects_missing_components() {
        let root = temp_root("incomplete");
        let zip_path = root.join("pkg.zip");
        let staging = root.join("staging");
        {
            let file = File::create(&zip_path).unwrap();
            let mut zip = zip::ZipWriter::new(file);
            let opts: zip::write::SimpleFileOptions = zip::write::SimpleFileOptions::default();
            zip.start_file("obs-plugins/64bit/tiktok-live-dock.dll", opts)
                .unwrap();
            zip.write_all(b"dll").unwrap();
            zip.finish().unwrap();
        }
        let err = extract_package(&zip_path, &staging).unwrap_err();
        assert!(err.contains("incomplete"));
        let _ = fs::remove_dir_all(&root);
    }
}
