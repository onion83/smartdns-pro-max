#[path = "../src/config_storage.rs"]
mod config_storage;

use config_storage::*;
use std::fs;
use std::os::unix::fs::{symlink, PermissionsExt};
use std::path::PathBuf;
use tempfile::tempdir;

fn binary() -> PathBuf {
    std::env::var_os("SMARTDNS_TEST_BINARY")
        .expect("Set SMARTDNS_TEST_BINARY to the newly built smartdns")
        .into()
}

#[test]
fn path_boundary_rejects_absolute_traversal_and_symlink_escape() {
    let workspace = tempdir().unwrap();
    let root = workspace.path().join("conf");
    fs::create_dir(&root).unwrap();
    fs::write(root.join("main.conf"), "").unwrap();
    let outside = workspace.path().join("secret");
    fs::write(&outside, "secret").unwrap();
    symlink(&outside, root.join("escape.conf")).unwrap();
    assert!(resolve_config_path(&outside, &root).is_err());
    assert!(resolve_config_path(std::path::Path::new("../secret"), &root).is_err());
    assert!(resolve_config_path(&root.join("escape.conf"), &root).is_err());
    assert_eq!(
        resolve_config_path(std::path::Path::new("main.conf"), &root).unwrap(),
        root.join("main.conf")
    );
    assert!(resolve_config_path(&root, &root).is_err());
}

#[test]
fn atomic_save_preserves_permissions_and_follows_existing_symlink() {
    let dir = tempdir().unwrap();
    let path = dir.path().join("config");
    fs::write(&path, "old").unwrap();
    fs::set_permissions(&path, fs::Permissions::from_mode(0o640)).unwrap();
    let link = dir.path().join("link");
    symlink(&path, &link).unwrap();
    atomic_write(&link, b"new").unwrap();
    assert!(link.is_symlink());
    assert_eq!(fs::read_to_string(path).unwrap(), "new");
    assert_eq!(
        fs::metadata(link).unwrap().permissions().mode() & 0o777,
        0o640
    );
}

#[test]
fn write_failure_keeps_live_file_and_removes_temporary_files() {
    let dir = tempdir().unwrap();
    let path = dir.path().join("config");
    fs::write(&path, "old").unwrap();
    fs::set_permissions(dir.path(), fs::Permissions::from_mode(0o500)).unwrap();
    let result = atomic_write(&path, b"new");
    fs::set_permissions(dir.path(), fs::Permissions::from_mode(0o700)).unwrap();
    assert!(result.is_err());
    assert_eq!(fs::read_to_string(path).unwrap(), "old");
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 1);
}

#[test]
fn readers_never_observe_partial_content() {
    let dir = tempdir().unwrap();
    let path = dir.path().join("rules");
    let a = vec![b'a'; 256 * 1024];
    let b = vec![b'b'; 256 * 1024];
    fs::write(&path, &a).unwrap();
    std::thread::scope(|scope| {
        scope.spawn(|| {
            for _ in 0..200 {
                let content = fs::read(&path).unwrap();
                assert!(content == a || content == b);
            }
        });
        for _ in 0..20 {
            atomic_write(&path, &b).unwrap();
            atomic_write(&path, &a).unwrap();
        }
    });
}

#[test]
fn invalid_main_candidate_never_changes_live_configuration() {
    let dir = tempdir().unwrap();
    let main = dir.path().join("smartdns.conf");
    fs::write(&main, "server 127.0.0.1\n").unwrap();
    assert!(save_config(&binary(), &main, &main, "not-a-smartdns-option yes\n").is_err());
    assert_eq!(fs::read_to_string(&main).unwrap(), "server 127.0.0.1\n");
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 1);
}

#[test]
fn validates_nested_grouped_glob_include_without_changing_paths() {
    let dir = tempdir().unwrap();
    let main = dir.path().join("smartdns.conf");
    let sub = dir.path().join("child.conf");
    let target = dir.path().join("rules.conf");
    fs::write(&main, "conf-file child.conf -group test\n").unwrap();
    fs::write(&sub, "conf-file rules*.conf\n").unwrap();
    fs::write(&target, "server 127.0.0.1\n").unwrap();
    assert!(save_config(&binary(), &main, &target, "not-a-smartdns-option yes\n").is_err());
    assert_eq!(fs::read_to_string(&target).unwrap(), "server 127.0.0.1\n");
    save_config(&binary(), &main, &target, "server 127.0.0.2\n").unwrap();
    assert_eq!(fs::read_to_string(&target).unwrap(), "server 127.0.0.2\n");
    save_config(&binary(), &main, &target, "").unwrap();
    assert_eq!(fs::read_to_string(&target).unwrap(), "");
}

#[test]
fn rejects_candidate_that_is_not_reachable_from_main() {
    let dir = tempdir().unwrap();
    let main = dir.path().join("smartdns.conf");
    let target = dir.path().join("unused.conf");
    fs::write(&main, "server 127.0.0.1\n").unwrap();
    fs::write(&target, "# original").unwrap();
    assert!(save_config(&binary(), &main, &target, "# new").is_err());
    assert_eq!(fs::read_to_string(target).unwrap(), "# original");
}

#[test]
fn overlay_is_rejected_outside_check_mode() {
    let dir = tempdir().unwrap();
    let main = dir.path().join("main.conf");
    let candidate = dir.path().join("candidate");
    fs::write(&main, "").unwrap();
    fs::write(&candidate, "").unwrap();
    let output = std::process::Command::new(binary())
        .env("SMARTDNS_INTERNAL_CONFIG_CHECK", "1")
        .args(["-f", "--internal-check-config-file"])
        .arg(&main)
        .arg("--internal-check-config-content")
        .arg(candidate)
        .output()
        .unwrap();
    assert!(!output.status.success());
}

#[test]
fn rename_failure_does_not_truncate_or_leave_a_staged_file() {
    let dir = tempdir().unwrap();
    let target = dir.path().join("directory");
    fs::create_dir(&target).unwrap();
    fs::write(target.join("keep"), "original").unwrap();
    assert!(atomic_write(&target, b"replacement").is_err());
    assert_eq!(fs::read_to_string(target.join("keep")).unwrap(), "original");
    assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 1);
}

#[test]
fn validator_launch_failure_preserves_the_live_configuration() {
    let dir = tempdir().unwrap();
    let main = dir.path().join("main.conf");
    fs::write(&main, "# original").unwrap();
    assert!(save_config(
        &dir.path().join("missing-binary"),
        &main,
        &main,
        "# candidate"
    )
    .is_err());
    assert_eq!(fs::read_to_string(main).unwrap(), "# original");
}

#[test]
fn overlay_requires_both_arguments_and_regular_content() {
    let dir = tempdir().unwrap();
    let main = dir.path().join("main.conf");
    fs::write(&main, "").unwrap();
    for content in [None, Some(dir.path())] {
        let mut command = std::process::Command::new(binary());
        command
            .env("SMARTDNS_INTERNAL_CONFIG_CHECK", "1")
            .args(["-f", "-t", "-c"])
            .arg(&main)
            .arg("--internal-check-config-file")
            .arg(&main);
        if let Some(path) = content {
            command.arg("--internal-check-config-content").arg(path);
        }
        assert!(!command.output().unwrap().status.success());
    }
}
