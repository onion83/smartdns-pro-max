# SmartDNS Pro Max

**English** | [中文](ReadMe.md)

**An enhanced fork of [smartdns/smartdns](https://github.com/smartdns/smartdns) (formerly pymumu/smartdns)** — building on the upstream's fast DNS-based traffic splitting, it completes the full geosite domain-list management loop, adds a brand-new rule-chain diagnostic tool, and brings a draggable WebUI dashboard plus database maintenance.

<p align="center"><img src="doc/smartdns-pro-max-logo-transparent.png" alt="SmartDNS Pro Max" width="480"></p>

SmartDNS is a local DNS server that accepts DNS query requests from local clients, fetches results from multiple upstream DNS servers, and returns the IP with the fastest access speed to the client. It also supports mapping specific domains to fixed IPs for ad filtering, and supports secure DNS protocols such as DoT / DoH / DoQ / DoH3 for better privacy.

On top of the upstream, this fork adds:

| Feature | Description |
| --- | --- |
| **New dashboard** | Draggable grid layout with new charts: query latency by server group (bubble), reply-code distribution (stacked bars), record-type distribution, and more |
| **Database maintenance** | Separate settings and query-log databases, with online backup, retention cleanup, statistics recalculation and VACUUM compaction |
| **Geosite domain routing** | `geosite-dat` domain lists plus `geosite-db` binary category databases powered by [libgeosite](https://github.com/onion83/geosite-inspector): automatic download, change detection, selective category loading, hot reload, WebUI management |
| **Rule-chain diagnostics** | Original `--check-domain-rule` CLI and WebUI rule inspector — see at a glance which rule a domain hits and which servers it queries |
| **Online config editing** | Edit main and sub configuration files directly in the WebUI, with multi-file switching, effective on save |
| **Stability fixes** | Continuously merges upstream fixes and resolves TCP ping use-after-free, fast_ping race, geosite reload crash, etc. |
| **New directives and rules** | `-soa-ttl` custom SOA TTL \| domain matching rules: `/regexp:^test1/` \| `/keyword:test2/` |
| **Multi-arch Docker** | Out-of-the-box dual-architecture release image (sample configs and WebUI baked in), see the [Build Guide](doc/build_en.md) |

---

## Quick Start (Docker)

The image is a multi-arch manifest: `docker pull` automatically matches amd64 / arm64, no architecture pinning needed:

```shell
docker run -d --name smartdns-pro-max --restart always \
  -p 53:53/udp -p 53:53 -p 6080:6080 \
  -v smartdns-conf:/smartdns/conf \
  -v smartdns-db:/smartdns/db \
  -v smartdns-cache:/smartdns/cache \
  -v smartdns-geosite:/smartdns/geosite \
  ghcr.io/onion83/smartdns-pro-max:latest
```

1. Point your devices (PC / phone / router) at the Docker host IP as their DNS server to start resolving;
2. Open `http://<host-ip>:6080` for the WebUI. Default account is `admin` / `password` —
   **change it immediately under "Settings → Change Password"** after the first login
   (or customize via the `smartdns-ui.user` / `smartdns-ui.password` config options);
3. The image ships the geosite routing sample configs (`examples/conf`); subscription
   data is downloaded into the `/smartdns/geosite` volume on first start. The WebUI static
   files (`/smartdns/www`) and plugin (`/smartdns/smartdns_ui.so`) are baked into
   the image and update with each release — do not mount over them, or the WebUI
   will be frozen at the first mounted version;
4. **Config persistence**: `/smartdns/conf` is a volume too — it is seeded with the
   example configs on first run, and everything you edit in the WebUI afterwards
   lives in the `smartdns-conf` volume, surviving image upgrades and container
   recreation. Note that sample configs shipped by a newer image never overwrite
   an existing volume's config — diff manually if you want the new examples;
5. Other tags: `latest-amd64` / `latest-arm64` (architecture-pinned, rolling latest),
   `<YYMMDD>` (version locked by date). If host ports are taken, remap freely, e.g.
   `-p 1053:53/udp -p 16080:6080`.

![Geosite configuration](doc/smartdns-pro-max_geosite-command.png)

---

## Highlights

- **Draggable dashboard and new charts**: the overview page now uses a responsive grid (`react-grid-layout`). Drag any card header to rearrange cards; desktop / tablet use two columns and small screens collapse to one. The layout is stored in browser `localStorage`, with a reset-layout button at the bottom. Alongside the metric cards, hourly query count (now with compare-yesterday), daily query count and Top clients / domains, new charts include:
  - **Query latency by server group (bubble chart)**: Y axis is average latency, bubble size represents query volume, filterable by server group;
  - **Reply code distribution (stacked bar chart)**: hourly stacked NOERROR / SERVFAIL / NXDOMAIN / Blocked, with dynamically generated distinct colors;
  - **Domain group pie** and **record type distribution bar**: record-type counts use compact K/M ticks and horizontal labels no longer tilt or overlap;
  - Axis padding, legend styling and legend sizing were also tuned for clearer rendering in dark mode.

![New dashboard](doc/smartdns-pro-max_new-dashboard.png)

- **Database maintenance**: the settings/statistics database `smartdns.db` and the query-log database `smartdns-log.db` are split; legacy single-file databases are automatically split and migrated on startup. On OpenWrt, settings can live on flash while query logs can be kept in RAM. The sidebar "Database Maintenance" page shows the database path, record count and size, and supports:
  - **Online backup**: creates paired `*-log.db` and `*-settings.db` exports (compatible with legacy naming, atomic rename from a temporary file in the same directory), lists backups, deletes old ones, and supports integrity check (`quick_check`); the page also shows manual restore steps (automatic restore is not implemented yet);
  - **Old-record cleanup**: purge expired logs with a 7 / 14 / 21-day retention period;
  - **Recalculate statistics**: scan current query records to rebuild hourly / daily statistics and Top lists, syncing cumulative counters;
  - **Compact database**: run `VACUUM` to reclaim disk space from deleted records, showing before / after sizes and reclaimed space;
  - Every maintenance action has a confirmation dialog and result feedback; the backend validates the database directory, backup file-name whitelist and symlinks.

![Database maintenance](doc/smartdns-pro-max_database-maintenance.png)

- **Geosite domain routing**: introduce local lists or remote URLs via `geosite-dat`, combine multiple sources with `geosite-set`, and apply different rules via `domain-rules`. For V2Ray-style binary `geosite.dat`, `geosite-db` delegates decoding and category matching to the standalone [libgeosite](https://github.com/onion83/geosite-inspector) library; `domain-rules /geosite-db:TAG[@ATTR]/` decodes only categories referenced by active selectors instead of loading the whole database. `geosite-updater` downloads automatically on a schedule and detects changes via ETag / mtime / crc32 / md5, hot-reloading only when content changes; the WebUI `geosite.dat*` entry triggers manual checks and displays original/loaded statistics. Each `geosite-dat` can have its own pull interval to fit the update frequency of different lists. Complete syntax in the [Geosite Configuration Guide](doc/geosite-config_en.md), [GeoSite DB and Core Domain Selectors](doc/geosite-db_en.md), and the [geosite-db Design Memo](doc/geosite-db-design-memo.md) (Chinese)

![Geosite data viewer](doc/smartdns-pro-max_geosite-data-viewer.png)

![Geosite native database](doc/smartdns-pro-max_geosite-data-rawdb.png)

- **Online config editing**: switch between and edit multiple config files in the WebUI, effective on save. **Limited to geosite data-content changes** — other directives and config modifications still require a restart.

![Online config editing](doc/smartdns-pro-max_geosite-online-editor.png)

- **Rule-chain diagnostics**: the `--check-domain-rule` CLI and the WebUI rule inspector show matched rules and actions, cache status, server groups, real per-server query results (status code / CNAME chain / IP list), and the action chain as a terminal graph or DOT. The CLI and WebUI share one real query pipeline, covering UDP / TCP / TLS / HTTPS / QUIC / HTTP3 upstreams, and results follow configuration and check flags such as `response-mode`, `--clear-cache` and `--query-all-servers`

![Rule inspector](doc/smartdns-pro-max_rule-inspect.png)

At execution time the rule chain is rendered as a **directed graph (DAG)**: the main path (match → `nameserver` routing → upstream `server` → `answer`) advances in execution order; post actions such as `ttl` / `ipset` / `nftset` are side branches after `answer` (dashed `side effect` edges); concurrent multi-upstream replies fan out and then merge into a single `answer`, while a `cname` sub-request starts its own subgraph. The WebUI rule inspector and the CLI share the same graph model and render identically.

WebUI rule inspector — graphical DAG, with the legend-style trace events of the same query shown below:

![WebUI rule-chain DAG](doc/smartdns-pro-max_rule-inspect-dag.png)

CLI `--check-domain-rule` — the terminal ASCII version of the same graph, followed by a DOT output ready to feed into Graphviz:

![CLI rule-chain DAG](doc/smartdns-pro-max_rule-inspect-dag-cli.png)

- **Stability and upstream sync**: continuously merges upstream fixes (HTTP/2 / HTTP/3, TLS handshake limits, fast-ping, cache and concurrency lifecycle, rule parsing, EDNS keepalive, etc.) and fixes several crashes and race conditions (TCP ping UAF, fast_ping race, geosite reload argv reordering, etc.); also syncs the OpenWrt / LuCI single-page integration, with WebUI settings on flash, query logs in RAM, and system backup carrying and restoring WebUI settings. See the [Design Intent and Development History](doc/design-and-history_en.md) and [ChangeLog](doc/ChangeLog.md) for details

---

## Binary Release (Linux)

Download the latest `Release-YYMMDD` tarball from [GitHub Releases](https://github.com/onion83/smartdns-pro-max/releases):

- `smartdns-ui-linux-<arch>-<libc>-<YYYYMMDD>.tar.gz` — includes `smartdns`, `smartdns_ui.so`, `www/`, `conf/` (sample configs)
- `smartdns-linux-<arch>-<libc>-<YYYYMMDD>.tar.gz` — `smartdns` only

`arch` is `amd64` / `arm64`; `libc` is `glibc` (Debian / Ubuntu / CentOS, etc.) or `musl` (Alpine / OpenWrt, etc.). **Pick the one matching the target system's libc; they are not interchangeable** — OpenSSL / libcurl / zlib are linked statically, leaving only the system libc and `libgcc_s`.

```shell
sudo tar -xzf smartdns-ui-linux-amd64-glibc-YYYYMMDD.tar.gz -C /
/smartdns/smartdns -f -R -c /smartdns/conf/smartdns.conf
```

`conf/smartdns.conf` (from `examples/conf/smartdns.conf`) uses absolute `/smartdns` paths by default; **adjust before starting** if you extract elsewhere:

- `conf-file`, `data-dir`, `cache-file`: absolute paths point under `/smartdns/`; relative paths resolve against `conf/`;
- `smartdns-ui.www-root`: point to the extracted `www` directory (e.g. `/smartdns/www`);
- `plugin /smartdns/smartdns_ui.so`: point to the real plugin path;
- `geosite-updater -data-dir` in `conf/geosite-db.conf` / `conf/geosite-list.conf`: change to a writable absolute directory (e.g. `/smartdns/geosite`).

The WebUI listens on `http://<host-ip>:6080`, default `admin` / `password`.

---

## Upgrading & Installation Options

This fork is compatible with upstream [smartdns/smartdns](https://github.com/smartdns/smartdns) configs and directory layout.

### Upgrading from Upstream (Overwrite the Binary)

If you already installed the upstream version, just **overwrite the original binary with `smartdns` from the release tarball** (usually `/usr/sbin/smartdns`) — your config, data and startup setup are all reused as-is, with no migration. To use the WebUI, also place `smartdns_ui.so` and `www/` on the host, set `plugin`, `smartdns-ui.www-root` and the other paths as described above, then restart.

### Docker Upgrade

Configs and subscription data live in volumes, so upgrading the image never loses them. Pull the latest image and recreate the container with the same options as the first launch:

```shell
docker pull ghcr.io/onion83/smartdns-pro-max:latest
docker stop smartdns-pro-max && docker rm smartdns-pro-max
# Recreate the container with the same docker run command as in "Quick Start" above
```

To pin a version, replace `latest` with the corresponding `<YYMMDD>` tag. New sample configs in the image never overwrite existing ones in the volume — diff manually if you want them.

### Package Install (deb / apk)

Native `deb` / `apk` packages are not out yet — their CI/CD pipeline is still in progress and will be released soon. In the meantime, install via the **official upstream package** first, then overwrite with this fork's binaries (add the plugin files as well if you want the WebUI).

## Upstream Core Features

The following capabilities are inherited from upstream [smartdns/smartdns](https://github.com/smartdns/smartdns):

- **Multiple virtual DNS servers**: independent ports, rules, and clients
- **Concurrent multi-upstream queries**: no single point of failure
- **Fastest IP return**: speed-tests resolved IPs and returns the fastest one
- **Multiple protocols**: UDP / TCP / DoT / DoH / DoQ / DoH3, non-53 ports, socks5 / HTTP proxy
- **High-performance domain suffix matching**: filtering 200k records in < 1ms
- **Domain routing**: different domains query different upstreams, with ipset / nftset support (this fork extends to multiple targets per domain)
- **Per-client control**: parental controls based on MAC / IP
- **IPv4 / IPv6 dual stack** and **DNS64**
- **Multi-platform**: Raspberry Pi, OpenWrt, ASUS routers, WSL

## Original Architecture

<p align="center"><img src="doc/architecture.png" alt="Architecture" width="600"></p>

1. SmartDNS receives DNS query requests from local network devices (PCs, phones);
2. Queries are sent to multiple upstream DNS servers (with geosite-based routing);
3. Once upstreams return the IP lists, SmartDNS detects the server IP with the fastest local access speed;
4. The fastest IP is returned to the local client.

## Build

**Local build**: `make` (add `make WITH_UI=1` for the UI plugin; FFI needs the Linux toolchain — on macOS use Docker)

**Docker build** (recommended, multi-arch):

```shell
# Pull the CI-prebuilt toolchain image (no compiler toolchain to install locally):
docker pull ghcr.io/onion83/smartdns-pro-max-builder-base:amd64
docker tag  ghcr.io/onion83/smartdns-pro-max-builder-base:amd64 smartdns-builder-amd64-base

# Release image (fully static, with sample configs and WebUI baked in):
docker buildx build --load -f Dockerfile.release --platform linux/amd64 -t smartdns-release-amd64 .
```

For the full three-step build flow, Dockerfile overview, and GitHub Actions automated
builds, see the [Build Guide](doc/build_en.md).

SmartDNS also provides packaging scripts (`package/build-pkg.sh`) for LuCI, Debian, OpenWrt, and Optware packages.

## Documentation

- [Quick Start](#quick-start-docker) — one command to run
- [Build Guide](doc/build_en.md) ([中文](doc/build.md)) — Docker image set, build steps, CI automated builds
- [Design Intent and Development History](doc/design-and-history_en.md) ([中文](doc/design-and-history.md)) — design goals, architecture layers, major development history, and pitfalls solved in this fork
- [Geosite Configuration Guide](doc/geosite-config_en.md) ([中文](doc/geosite-config.md)) — full syntax and parameters of `geosite-updater` / `geosite-dat` / `geosite-set` / `geosite-db` / `domain-rules`
- [GeoSite DB and Core Domain Selectors](doc/geosite-db_en.md) ([中文](doc/geosite-db.md)) — binary database integration, selective loading, priority and hot update
- [geosite-db and Domain Matching Design Memo](doc/geosite-db-design-memo.md) — original design decisions and semantics (Chinese)
- [Safe Config Updates](doc/safe-config-updates_en.md) ([中文](doc/safe-config-updates.md)) — pre-commit validation, atomic writes, and config API regression tests
- [Config Path Resolution](doc/config-paths_en.md) ([中文](doc/config-paths.md)) — path-resolution bases and defaults for config directives and CLI arguments; prefer absolute paths in deployments
- [From Slot Model to Action Abstraction](doc/inspect-pro-max-design_en.md) ([中文](doc/inspect-pro-max-design.md)) — where the 18 rule slots come from and where they fall short, why an action abstraction is needed, plus phase-1 trace implementation notes
- [Rule Inspect DAG Model](doc/smartdns-rule-inspect-dag_en.md) ([中文](doc/smartdns-rule-inspect-dag.md)) — semantics, execution order, dependency matrix, event contract, and acceptance matrices for the 16 actions
- [NexT Phase 2 Plan](doc/smartdns-next-design_en.md) ([中文](doc/smartdns-next-design.md)) — parse / match / action engines: rules compiled into execution plans, full regex matching, and compile-time geosite expansion
- [ChangeLog](doc/ChangeLog.md) — dated development changes, fixes and pitfall notes

## Upstream Documentation

For full configuration documentation, see the upstream site: [https://smartdns.github.io/smartdns](https://smartdns.github.io/smartdns)

## Acknowledgements and Donations

This project is based on upstream [smartdns/smartdns](https://github.com/smartdns/smartdns) (formerly pymumu/smartdns). Thanks to the original author [@nickpeng](https://github.com/pymumu) and all upstream contributors.

## License

SmartDNS is open source under the GPL V3 license, and this fork follows the same terms.
