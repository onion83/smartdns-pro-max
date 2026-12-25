# WebUI Safe Config Updates and Testing

> 中文版见 [safe-config-updates.md](safe-config-updates.md)

The config file API only allows access to regular files inside the main configuration directory: paths are canonicalized and checked against directory boundaries, rejecting `..` segments and symlinks escaping outside the directory. Includes located outside the directory can still be loaded by SmartDNS, but cannot be edited through this API.

Saves run serially on the backend:

1. Write candidate content to a private temporary file outside the config directory so `conf-file` wildcards never match it.
2. Validate the complete main configuration using the currently running SmartDNS binary. The plugin invokes `-t --internal-check-config-file <original> --internal-check-config-content <candidate>` with `SMARTDNS_INTERNAL_CONFIG_CHECK=1`; only the file contents are substituted while preserving the original filename, relative paths, includes, wildcards, and group semantics. The candidate file must actually be referenced by the main config.
3. If validation fails (including unrecognized configuration warnings), spawning fails, or the check exceeds 30 seconds, the live configuration is preserved. Saves are also rejected if the target file was modified externally during validation.
4. Once validation succeeds, create a temporary file in the target directory, write the full content, preserve existing owner/group/permissions, fsync the file, atomically rename it into place, and fsync the directory. Geosite saves use the same atomic write pattern.

The internal config check options are hidden from `-h` and are only permitted together with `-t` and `SMARTDNS_INTERNAL_CONFIG_CHECK=1`; content substitution is never active while serving DNS. The frontend no longer relies on "overwrite first, validate afterwards".

## Deployment Requirements

Upgrade the SmartDNS main binary and the UI plugin together. Mount the configuration directory as a directory volume; single-file bind mounts cannot perform atomic renames and will explicitly fail while preserving the old file. The backend never falls back to truncating the file in place.

Atomic writes protect readers from observing half-written files, but do not coordinate concurrent edits to other config files by external processes. Directory fsync failures can occur after rename has already completed, in which case the error explicitly notes that the file was saved.

## Regression Tests

```sh
make -j4 USE_SYSTEM_LIBS=1
cd plugin/smartdns-ui
cargo build --features build-release
SMARTDNS_TEST_BINARY="$(realpath ../../src/smartdns)" cargo test --features build-release --test config_storage
python3 tests/config_api.py ../../src/smartdns target/debug/libsmartdns_ui.so
```

The config API integration test requires Python 3, binds only to a temporary local port, uses isolated directories and test accounts, and stops the service on exit. Temp files default to the current directory and can be overridden with `SMARTDNS_TEST_TMPDIR`. Run the full C test suite separately with `make -C test test EXTRA_LDFLAGS=-lcurl`.
