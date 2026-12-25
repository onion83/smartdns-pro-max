# SmartDNS Config Path Resolution

> 中文版见 [config-paths.md](config-paths.md)

This document records the path-resolution base and default values for every SmartDNS configuration item and command-line argument.

> TL;DR: **the bases are not uniform**. Command-line arguments resolve relative to the startup cwd; most directives inside the config file resolve relative to the directory of the main config file; another group of directives (`CONF_STRING` items and some plugin/geosite arguments) are stored verbatim and resolve against the runtime cwd; `plugin` additionally searches a fixed list of system directories first. For deployments, **prefer absolute paths everywhere**.

## 1. Base Types

| Base | Where it appears | Implementation |
|---|---|---|
| Startup cwd (`getcwd()`) | CLI `-c`, `-p` | `full_path()` (`src/utils/misc.c`) |
| Directory of the main config file | Most config directives | `conf_get_conf_fullpath()` (`src/lib/conf.c`) |
| Stored verbatim / runtime cwd | `CONF_STRING` items, plugin arguments, `geosite-updater -d` | direct `strncpy` / `safe_strncpy` |
| Default `{cwd}/data` | `geosite-updater` with no data-dir configured | `_config_geosite_dat()` (`src/dns_conf/geosite.c`) |
| Fixed system directory list → main config directory | `plugin` bare filename | `_config_plugin()` (`src/dns_conf/plugin.c`) |

## 2. Config Items and Path Bases

### Command-line arguments

| Argument | Value type | Relative-path base | Default | Notes |
|---|---|---|---|---|
| `-c` / `--conf` | file | startup cwd | `/etc/smartdns/smartdns.conf` | absolute paths kept as-is; `SMARTDNS_WORKDIR` changes the base via `chdir` before argument parsing |
| `-p` / `--pid-file` | file | startup cwd | `/run/smartdns.pid` (`/var/run/smartdns.pid` if `/run` does not exist) | values starting with `-` are kept verbatim |

### Config-file directives

| Directive | Value type | Relative-path base | Default | Notes |
|---|---|---|---|---|
| `data-dir` | directory | main config directory | `/var/lib/smartdns` | default directory for plugin database |
| `cache-file` | file | main config directory | `/var/cache/smartdns/smartdns.cache` | if creating the directory fails to chown and the option was not set explicitly, falls back to `/tmp/smartdns.cache` |
| `log-file` | file | main config directory | `/var/log/smartdns/smartdns.log` | parent directory created automatically |
| `audit-file` | file | main config directory | `/var/log/smartdns/smartdns-audit.log` | parent directory created automatically |
| `bind-cert-file` | file | main config directory | `<config-dir>/smartdns-cert.pem` | auto-generated when unset and a certificate is required |
| `bind-cert-key-file` | file | main config directory | `<config-dir>/smartdns-key.pem` | same as above |
| `bind-cert-root-key-file` | file | main config directory | `<config-dir>/smartdns-root-key.pem` | same as above |
| `ca-file` | file | verbatim (`CONF_STRING`) | empty | passed to OpenSSL `CAfile` |
| `ca-path` | directory | verbatim (`CONF_STRING`) | empty | passed to OpenSSL `capath` |
| `resolv-file` | file | verbatim (`CONF_STRING`) | `/etc/resolv.conf` | |
| `debug-save-fail-packet-dir` | directory | verbatim (`CONF_STRING`) | `/tmp/smartdns` | created on demand via `mkdir` when saving failed packets |
| `conf-file` | file / glob | main config directory | none | supports wildcards, only regular files, deduplicated, recursive; supports `-g/--group` |
| `hosts-file` | file / glob | main config directory (falls back to cwd if not absolute) | none | |
| `ip-set ... -f` | file | main config directory | none | |
| `domain-set ... -f` | file | main config directory | none | |
| `dnsmasq-lease-file` | file | main config directory | none | |
| `odhcpd-lease-file` | file | main config directory | none | |
| `plugin` | plugin library file | bare filename: fixed system directory list → main config directory; containing `/`: main config directory | none | see search order below |
| `smartdns-ui.www-root` | directory | main config directory | `/usr/share/smartdns/wwwroot` | WebUI static-file root |
| `geosite-updater -d/--data-dir` | directory | verbatim (runtime cwd) | `{cwd}/data` (falls back to main `data-dir` if `getcwd()` fails) | base for `geosite-dat` cache/relative paths and `geosite-db` |
| `geosite-db` | file / URL | relative to `geosite-updater -data-dir` | none (single declaration only) | URL sources are always cached at `<data-dir>/geosite-db.dat` |

### Plugin command-line arguments (`plugin smartdns_ui.so [args]`)

| Argument | Value type | Relative-path base | Default | Notes |
|---|---|---|---|---|
| `-r` / `--www-root` | directory | verbatim (runtime cwd) | overrides `smartdns-ui.www-root` / built-in default | takes precedence over the config file |
| `--data-dir` | directory | verbatim (runtime cwd) | main `data-dir` (`dns_conf_get_data_dir()`) | split DBs: `<data_path>/smartdns.db` (settings/stats) and `<data_path>/smartdns-log.db` (query logs) |

### `plugin` bare-filename search order (64-bit)

1. `/lib64/smartdns`, `/usr/lib64/smartdns`, `/usr/local/lib64/smartdns`
2. `/lib64`, `/usr/lib64`, `/usr/local/lib64`
3. `/lib/smartdns`, `/usr/lib/smartdns`, `/usr/local/lib/smartdns`
4. `/lib`, `/usr/lib`, `/usr/local/lib`
5. if none exist, fall back to the main config directory: `<config-dir>/<filename>`

32-bit systems skip the first two groups (`lib64`).

### `geosite-dat` file paths

Resolved against the `geosite-updater` data-dir (see the table above):

- `/...` absolute path: kept as-is;
- `./...`: `<data-dir>/...`;
- `../...`: `<data-dir>/../...` (concatenated directly, no normalization);
- bare filename: `<data-dir>/<filename>`;
- URL: cached to `<data-dir>/<domain>-<filename>` or `<data-dir>/geosite-<name>.list`; the directory is `mkdir`'d if missing.

### `geosite-db` file paths

Resolved against the same `geosite-updater` `data-dir`:

- `/...` absolute path: kept as-is;
- `./...` / `../...` / bare filename: resolved relative to `<data-dir>`;
- URL: atomically published to `<data-dir>/geosite-db.dat` (the directory is `mkdir`'d if missing).

## 3. Hidden Behaviors to Watch For

### Daemon mode does `chdir("/")`

`src/utils/daemon.c` executes `chdir("/")` when daemonizing. Timing:

- config parsing (`dns_server_load_conf()`) happens **before** daemonizing, so fullpath resolution and `geosite-dat`'s `{cwd}/data` are fixed against the startup cwd;
- plugin loading (`_smartdns_plugin_init()`) happens inside `_smartdns_init()`, **after** daemonizing, when cwd is already `/`.

Therefore, if the plugin uses relative paths or `current_dir()` at runtime, the base becomes `/`. A typical example is the plugin's `geosite_cache_path()`: when `geosite-updater` has no data-dir configured it uses `current_dir()/data`, which yields `/data` in daemon mode—inconsistent with the `<startup-cwd>/data/...` computed by the C side at config-load time. Running with `-f` (foreground) avoids this.

### `cache-file` permission fallback

- `_smartdns_create_cache_dir()`: when creating the cache directory, if chown fails (typically non-root) and `cache-file` was **not set explicitly**, it falls back to `/tmp/smartdns.cache`; if it was set explicitly, it simply fails.
- `_smartdns_create_datadir()` has another branch: if chowning the data directory fails and `cache-file` is empty, it sets `cache-file` to `/var/lib/smartdns` (the data directory).

## 4. Recommendations

- Write **absolute paths** for every path option in deployed configs, to avoid depending on cwd or the config directory;
- For directives inside the config file, rely on the main config directory base where possible;
- Explicitly configure `geosite-updater -data-dir` to avoid the default `{cwd}/data` being affected by the startup method and daemon `chdir("/")`.
