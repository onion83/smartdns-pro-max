//! File updates shared by config and Geosite APIs. No live file is truncated.
use std::error::Error;
use std::fs;
use std::io::Write;
use std::os::fd::AsRawFd;
use std::os::unix::fs::MetadataExt;
use std::path::{Component, Path, PathBuf};
use std::process::Command;
use std::sync::Mutex;
use std::time::{Duration, Instant};
use tempfile::NamedTempFile;

static UPDATE_LOCK: Mutex<()> = Mutex::new(());

pub fn resolve_config_path(path: &Path, root: &Path) -> Result<PathBuf, Box<dyn Error>> {
    if path.components().any(|part| part == Component::ParentDir) {
        return Err("Parent path components are not allowed".into());
    }
    let root = root.canonicalize()?;
    let resolved = if path.is_absolute() {
        path.to_path_buf()
    } else {
        root.join(path)
    }
    .canonicalize()?;
    if !resolved.starts_with(&root) || !resolved.is_file() {
        return Err("Configuration path must be a regular file inside the config directory".into());
    }
    Ok(resolved)
}

fn replace_file(path: &Path, content: &[u8]) -> Result<(), Box<dyn Error>> {
    let parent = path.parent().ok_or("File has no parent directory")?;
    let metadata = match fs::metadata(path) {
        Ok(value) => Some(value),
        Err(error) if error.kind() == std::io::ErrorKind::NotFound => None,
        Err(error) => return Err(error.into()),
    };
    let mut pending = NamedTempFile::new_in(parent)?;
    pending.write_all(content)?;
    if let Some(metadata) = metadata {
        let staged = pending.as_file().metadata()?;
        if staged.uid() != metadata.uid() || staged.gid() != metadata.gid() {
            // Keep the old ownership or fail before publishing the candidate.
            if unsafe { nix::libc::fchown(pending.as_raw_fd(), metadata.uid(), metadata.gid()) }
                != 0
            {
                return Err(std::io::Error::last_os_error().into());
            }
        }
        pending.as_file().set_permissions(metadata.permissions())?;
    }
    pending.as_file().sync_all()?;
    // In particular, a file bind mount returns an error here. Never fall back
    // to truncating the live file in order to make that deployment work.
    pending.persist(path).map_err(|e| {
        format!(
            "Atomic replacement failed; original retained (file bind mounts are unsupported): {}",
            e.error
        )
    })?;
    fs::File::open(parent)?
        .sync_all()
        .map_err(|e| format!("File saved, but directory synchronization failed: {e}"))?;
    Ok(())
}

pub fn atomic_write(path: &Path, content: &[u8]) -> Result<(), Box<dyn Error>> {
    let _guard = UPDATE_LOCK
        .lock()
        .map_err(|_| "File update lock poisoned")?;
    let resolved = if path.exists() {
        path.canonicalize()?
    } else {
        path.to_path_buf()
    };
    replace_file(&resolved, content)
}

/// The check subprocess gets a content overlay, preserving all logical paths.
/// Output goes to temporary files, so verbose validators cannot deadlock pipes.
pub fn validate(
    binary: &Path,
    main: &Path,
    overlay: Option<(&Path, &Path)>,
) -> Result<(), Box<dyn Error>> {
    let stdout = NamedTempFile::new()?;
    let stderr = NamedTempFile::new()?;
    let mut command = Command::new(binary);
    command.args(["-f", "-t", "-c"]).arg(main);
    if let Some((target, candidate)) = overlay {
        command
            .env("SMARTDNS_INTERNAL_CONFIG_CHECK", "1")
            .arg("--internal-check-config-file")
            .arg(target)
            .arg("--internal-check-config-content")
            .arg(candidate);
    }
    let mut child = command
        .stdout(stdout.reopen()?)
        .stderr(stderr.reopen()?)
        .spawn()?;
    let started = Instant::now();
    let status = loop {
        match child.try_wait() {
            Ok(Some(status)) => break status,
            Ok(None) if started.elapsed() < Duration::from_secs(30) => {
                std::thread::sleep(Duration::from_millis(20))
            }
            result => {
                let _ = child.kill();
                let _ = child.wait();
                return Err(match result {
                    Err(e) => e.to_string(),
                    _ => "Configuration validation timed out".into(),
                }
                .into());
            }
        }
    };
    let output = format!(
        "{}\n{}",
        fs::read_to_string(stdout.path())?,
        fs::read_to_string(stderr.path())?
    );
    if !status.success()
        || output.contains("unsupported config")
        || output.contains("process config failed")
        || output.contains("process config file")
    {
        return Err(format!("Configuration validation failed: {}", output.trim()).into());
    }
    Ok(())
}

pub fn save_config(
    binary: &Path,
    main: &Path,
    target: &Path,
    content: &str,
) -> Result<(), Box<dyn Error>> {
    let _guard = UPDATE_LOCK
        .lock()
        .map_err(|_| "File update lock poisoned")?;
    let before = fs::read(target)?;
    // Stage outside the config directory: conf-file globs must not pick it up.
    let mut candidate = NamedTempFile::new()?;
    candidate.write_all(content.as_bytes())?;
    candidate.as_file().sync_all()?;
    validate(binary, main, Some((target, candidate.path())))?;
    if fs::read(target)? != before {
        return Err("Configuration changed during validation; reload before saving".into());
    }
    replace_file(target, content.as_bytes())
}
