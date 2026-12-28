# SmartDNS Pro Max — Design Intent and Development History

> This document records the design intent, major development history, and key
> architectural decisions for the `main` branch (formerly `feature/geosite`, SmartDNS Pro Max).
> For usage-level documentation, see [geosite-config_en.md](geosite-config_en.md),
> [geosite-db_en.md](geosite-db_en.md), [safe-config-updates_en.md](safe-config-updates_en.md),
> and the root [ReadMe_en.md](../ReadMe_en.md).
> 中文版见 [design-and-history.md](design-and-history.md)。

---

## 1. Design Intent

### 1.1 Background

Upstream [smartdns/smartdns](https://github.com/smartdns/smartdns) (formerly pymumu/smartdns) is a fast local DNS
server whose core strength is concurrent multi-upstream resolution with IP speed
testing. However, it has clear gaps in the real-world "domain-based traffic splitting"
scenario:

- No group-based routing mechanism over **geosite domain lists** (comparable to the
  geosite.dat capability in the v2ray/clash ecosystem);
- No **automatic download, change detection, or hot reload** of remote lists;
- No way to visually manage geosite data sources, and no way to answer the most
  common troubleshooting question — "why did this domain hit this rule and which
  upstream did it use?"

### 1.2 Design Goals

As SmartDNS Pro Max evolved from a feature branch into an independent product line (`main`),
its design goals expanded from the initial geosite routing loop to six core pillars:

1. **Dual-engine Geosite core**: keep compatibility with `geosite-dat` / `geosite-set` text
   lists while integrating standalone [libgeosite](https://github.com/onion83/geosite-inspector) (`geosite-db`) for selective binary
   `geosite.dat` category loading and PCRE2 regexes, complemented by core `/keyword:` and
   `/regexp:` selectors and layered rule merging;
2. **Unified real-query diagnostics**: `--check-domain-rule` CLI and the WebUI rule inspector
   share `dns_server_trace_domain()` to emit a full DAG (rule ID, action, cache status, server
   group, per-server real results, and terminal graph / DOT);
3. **Safe updates and atomic publishing**: config files and geosite sources follow
   "pre-validate candidate → private temp file → atomic replace" semantics to avoid partial
   updates; generation guards keep caches consistent across hot reloads;
4. **Observability and split SQLite maintenance**: split settings/stats (`smartdns.db`) from
   query logs (`smartdns-log.db`) for flash vs RAM lifecycle management, with online backup,
   cleanup, integrity check, VACUUM, recalculate, and Prometheus metrics APIs;
5. **WebUI management and API boundaries**: extend the `smartdns-ui` Rust plugin over FFI for
   config, dual-engine geosite status, cache domain management, rule inspection, database
   maintenance, and monitoring charts, with uniform auth and request-body limits;
6. **Reproducible builds and controlled releases**: three dual-arch Dockerfiles (amd64/arm64,
   `TARGETARCH`) cover `builder-base`, `builder` (dynamic), and `release` (static, with WebUI
   and pre-seeded `geosite-db.dat` baked in); GitHub Actions and Dependabot are manual-only.

### 1.3 Architecture Layers

```
┌─────────────────────────────────────┐
│  WebUI (Next.js 16, static export)  │  dashboard / rule inspector / geosite / DB / config
├─────────────────────────────────────┤
│  smartdns-ui plugin (Rust cdylib)   │  Hyper HTTP API (6080) + Prometheus + WS terminal
│   ├─ FFI wrappers (smartdns.rs)     │  JSON/stats export, sync update, check, trace
│   ├─ config_storage.rs              │  atomic config & candidate saving
│   └─ db.rs                          │  split DBs: smartdns.db + smartdns-log.db
├─────────────────────────────────────┤
│  C core (src/)                      │
│   ├─ dns_conf/geosite.c             │  text sources, download, diff, atomic hot reload
│   ├─ dns_conf/domain_match.c        │  geosite-db (libgeosite) / keyword / regexp / gen guard
│   ├─ dns_conf/domain_rule.c         │  rule tree, rwlock, replay & group option parsing
│   ├─ dns_server/rule_trace.c        │  shared real-query trace pipeline (CLI + WebUI)
│   └─ smartdns.c                     │  CLI entry (--check-domain-rule) & monitor restart
└─────────────────────────────────────┘
```

Key design constraints:

- **The plugin shares the address space with the main process** (loaded via `dlopen`).
  Strings allocated by C `malloc` and returned to Rust must be copied and freed via
  `libc::free()` — **never** via `CString::from_raw()`, which causes cross-allocator UB when
  jemalloc or another allocator is enabled. Release builds use `panic = "abort"`, so panics
  must not escape callbacks or FFI boundaries.
- **The C core is the single source of truth for geosite sources and runtime state.** Rust
  calls C-side JSON export functions rather than re-parsing config files, so main and
  `conf-file` sub-configs stay consistent by construction.
- **CLI and WebUI share query and validation logic.** Rule inspection shares
  `dns_server_trace_domain()`, and config pre-commit checks reuse the running binary's
  `-t --internal-check-config-file` mode.

---

## 2. Development History

Organized by timeline (see git log for the full history; only major milestones are listed).

### 2026-04 — geosite core and management loop take shape

| Commit | Description |
|------|------|
| `eec96d7` | Initial geosite domain-list support: `geosite.c/h` (~2400 lines), `domain_rule.c` rule extensions, first WebUI geosite panel |
| `f6a7bd5` | Data-file hot reload; `a2ad637` code-review fixes (hash lookup, reload logic, log cleanup); `0b35f47` fixed reload crash |
| `fd27448` → `50167f4` | Iterations on the `--check-domain-rule` CLI: sync download, code dedup, download safety (temp dir + atomic write), fast geosite startup |
| `6629d7f` / `ff0ee93` / `bb8288a` | Docker build pipeline rework, static plugin release support, OpenSSL/libcurl static-build hardening |
| `3793493` / `c50ffaf` | geosite file metadata API, single-file download, reload fix; **geosite list now exported from the C hash table via FFI** (fixing Rust-side failure to see sub-configs) |
| `3c22682` | Sub-config online editing + config validation API + config parser fix |

### 2026-05 — rule-chain diagnostics and stability fixes

| Commit | Description |
|------|------|
| `cc84e3d` / `3fb2a10` / `ee2212e` | `--check-domain-rule` and rule-chain API: added `IpPingResult` and cache fields, IPv6 server support, result selection per `response_mode` |
| `f1b885f` / `873b456` | Correctly reset `last_update` timers when downloads report no change (both URL and local-file paths) |
| `2201d89` / `2600079` | Activated geosite config; fixed TCP ping use-after-free crash (see §3.3) |
| `e2df55b` / `4541604` | Merged upstream fast_ping race-condition fixes |

### 2026-11 — build system and documentation

| Commit | Description |
|------|------|
| `26adf04` | Build support for custom dependency paths via `LOCAL_DEPS_PREFIX` (e.g. `/opt`) |
| `55b289c` / `6c5338e` / `b62880e` | arm64 Dockerfile rework with gdb/strace debugging tools; amd64 support |
| `824cfca` | Switched to bindgen-cli for the musl target; fixed `http_server_stream` compile error |
| `5c6a19b` / `bc5685e` | README rewritten with the SmartDNS Pro Max fork positioning and cross-repo links |

Change scale (relative to upstream `origin/master`, as of 2026-11):

- C core: 23 files in `src/`, roughly **+4000 lines** (geosite.c alone ~2400 lines)
- Rust plugin: 5 files in `plugin/smartdns-ui/`, roughly **+1500 lines** (file_ops.rs ~675 lines)
- Total: 32 files changed, **+5662 / -58**

### December 2026 — Unified Trace Pipeline, Dual Engine, Hardening, and `main` Cutover

| Theme | Key Commits & Summary |
|-------|-----------------------|
| Trace DAG & unified pipeline | `f1ad32b` / `d979b41` / `c211434` / `9851705` (webui) — core emits `role`/`parent`/`state` DAG directly; CLI and WebUI share `dns_server_trace_domain()` with non-IP rdata and cache controls |
| Split DBs, dashboard & `soa-ttl` | `1b378115` / `683402f2` / `4ec1ef2` (webui) / `30bd8ce` (webui) — split `smartdns.db` and `smartdns-log.db` with online maintenance and grouped backups; draggable dashboard charts; `soa-ttl` and batch cache delete |
| Safe config & `geosite-db` dual engine | `81d58ffb` / `d25b2b59` / `8e72a49d` / `2862f3c1` / `c6a6913` / `17cb18f` (webui) — full-context config pre-validation + atomic rename; [libgeosite](https://github.com/onion83/geosite-inspector) selective loading, PCRE2 stack arena, and layered rules |
| Docker & WebUI toolchain | `ef743493` / `71eea83e` / `1264178d` / `424ce48`–`47dbe9a` (webui) — unified `/smartdns` layout, Alpine 3.25, and baked-in WebUI; upgraded frontend to Next.js 16 / React 19 / MUI 9 / ESLint 10 / `tsrs` with iOS 15 compatibility |
| Upstream sync, hardening & `main` | `f498542d` / `9b2f5e07` / `27f41e04` / `6fbf675b` / `4b0c5303` / `9fb8beb1` / `fd4766d` (webui) — synced upstream (Prometheus, optional DHCP plugin, multi-hop CNAME loop detection); migrated org URLs to `smartdns`; hardened connection/cache generations and API body limits; switched both repos to `main` with manual-only CI/Dependabot |

Change scale (as of 2026-12-28, `HEAD` vs upstream, excluding uncommitted doc/WebUI edits):

- Backend `smartdns` (vs `origin/master`, **238** commits ahead): **155 files, +23,265 / -760**
  - C core `src/`: 61 files, **+9,767 / -366**
  - Rust plugin `plugin/smartdns-ui/`: 20 files, **+4,907 / -86**
  - Tests `test/`: 15 files, **+2,291 / -6**
  - Docs `doc/`: 33 files, **+4,263 / -0**
  - Other (examples / Docker / CI / `third_party`, etc.): 26 files, **+2,037 / -302**
- Frontend `smartdns-webui` (vs `origin/main`, **68** commits ahead): **89 files, +13,575 / -4,017** (excluding `package-lock.json`: 88 files, **+9,234 / -708**; `src/` alone: 60 files, **+7,228 / -636**)

---

## 3. Key Problems and Solutions

Key implementation notes and pitfalls, grouped by topic.

### 3.1 Main Timer and geosite Scheduling

The geosite 5-second check does not use the cache timer wheel; it rides the query main loop.
The split is:

```
┌──────────────── Timer-wheel thread (1 s tick) ────────────────┐
│ DNS answer cached ──> queue tw_timer_list                     │
│ expiry ──> dns_cache_expired() ──> delete / prefetch / re-arm │
└───────────────────────────────────────────────────────────────┘
        (DNS cache only, no overlap with geosite)

epoll main loop (100 ms base tick)
├─ every 10 ticks: per-second work (TCP idle, IPv6 ready, cache dump, stats)
├─ sec % 5 == 0
│   ├─ refresh hosts file
│   └─ geosite_check_and_download()
│       ├─ gate each source by its own interval
│       ├─ local file: stat/hash -> changed -> reload on the main thread
│       └─ URL source: pthread_create + detach background download
│                        (blocking HTTP, ETag, retries)
│                        │
│                        └─ eventfd wakes the main loop -> reload there
└─ when the request queue is empty, epoll_wait sleeps up to ~1 s
```

**Why geosite does not share the cache timer wheel**

- Cache expiry is high-volume, has very short callbacks, and must never block; a dedicated
  thread with 1-second resolution fits it well.
- The geosite 5-second check is coarse-grained, and a reload after a local file change rewrites
  the ART rule table and flushes the DNS cache, so it must run on the same thread as query
  handling. It therefore stays on the main loop and only does cheap stat/hash checks there.
- URL downloads are blocking I/O (curl timeouts up to hundreds of seconds, plus retries); running
  them on the main loop would stall every DNS query. Each source gets its own detached thread,
  which only downloads and then hands "ready to reload" back to the main thread via eventfd.
  Timing stays with the main loop; download threads do not schedule anything.

In one line: the wheel handles cache expiry, the main loop handles periodic checks, and
geosite's separate threads exist only to keep blocking downloads off the DNS path.

### 3.2 Geosite subsystem

**Rust side could not see geosite directives in `conf-file` sub-configs** (`c50ffaf`)

- Problem: `file_ops::get_geosite_list()` initially parsed the main config file text
  directly in Rust and could not handle `geosite-dat` directives inside sub-configs
  included via `conf-file`, so the WebUI list diverged from the rules actually in effect.
- Solution: `geosite.c` gained `geosite_dat_list_to_json()`, which walks the parsed
  `geosite_dat_table` hash table (`hash_for_each`) and builds a
  `[{name, path, url, is_url}]` JSON array; Rust fetches it over FFI and frees the
  C memory; the frontend sorts alphabetically and invalidates its cache after saves.

**argv corrupted during reload, causing bogus `-n` parsing**

- Problem: `_config_domain_rules()` calls `getopt_long_only()` internally, which
  **reorders the argv array**. If the original argv is replayed during hot reload,
  subsequent entries can turn into `-n`, corrupting parsing.
- Solution: pass a shallow argv copy (`calloc + memcpy`) to the parsing function to
  protect the original replay argv. Verified by the three-step
  `integration-test-geosite-reload.sh` integration test.

**`last_update` not reset when downloads report no change** (`f1b885f` / `873b456`)

- Problem: when a remote URL returned 304 / a local file's mtime was unchanged, the
  update timer was not reset, causing an immediate repeated download check on the
  next cycle.
- Solution: reset the `last_update` timer on the "no change" branch in both the
  URL download and local-file detection paths.
- **Subsequent refinement:** later refactors cleanly separated the two timestamps so file
  change-detection baselines are never clobbered — `last_check` gates the polling `interval`,
  while `last_update` holds the file mtime/hash baseline (or last URL download time) and is
  never overwritten with wall-clock time. See [geosite-config_en.md](geosite-config_en.md)
  for current behavior.

### 3.3 Stability (crashes)

**TCP ping use-after-free**

- Problem: TCP ping triggered by `speed-check-mode tcp:443` had a use-after-free
  that crashed the process in practice.
- Solution: short-term workaround with `speed-check-mode ping` (ICMP) (`2600079`),
  followed by merging the upstream fast_ping race fix (`e2df55b`), then restoring
  TCP ping capability in `2201d89`.

**fast_ping race condition**

- Problem: upstream fast_ping had a race condition causing occasional crashes under
  high-concurrency probing.
- Solution: tracked and merged the upstream fix, keeping the branch regularly synced
  with `origin/master` (multiple merges).

**geosite hot-reload crash** (`0b35f47` / `f6a7bd5` series)

- Problem: consistency between the rule table and caches was not guaranteed during
  reload, triggering crashes.
- Solution: reworked reload logic (hash lookup instead of linear scan, phased rule
  table replacement, clearing caches of affected domains), plus code-review fixes
  (`a2ad637`).

### 3.4 Rule-chain diagnostics (check-domain-rule)

**No IPv6 server support**

- Problem: `_parse_server_addr()` and `_resolve_udp_query()` only handled IPv4.
- Solution: the parser now accepts `[::1]:53` format; the query layer switched to
  `sockaddr_storage` with `AF_INET6`. (That probing implementation has since been
  removed — see the entry below.)

**Inconsistent response_mode display** (`3fb2a10` / `ee2212e`)

- Problem: the rule-chain result did not reflect the effective `response-mode`, and
  Rust emitted enum values as raw numbers that the frontend mapped incorrectly.
- Solution: added a `response_mode` field to `domain_rule_check_result` and
  `domain_rule_resolve_chain` (defaults to the global setting, overridable per rule);
  `FIRST_PING_IP` takes the first server with an IP, while `FASTEST_RESPONSE` /
  `FASTEST_IP` take the one with the lowest ping_ms; Rust→frontend conversion is
  uniformly string-based. (That hand-written selection logic was later removed
  together with the probing path — see the entry below.)

**Safe staging for curl downloads**

- Solution: staging files moved to the system temp directory (`$TMPDIR` → `P_tmpdir`
  → `/tmp`); extracted `_geosite_download_one_url()` as a shared core used by both
  async/sync paths; `geosite_download_url_files_sync()` covers URL downloads
  (ETag/retries) and local-file change detection (mtime/crc32/md5).

**CLI and WebUI share the traced query pipeline** (`c211434`)

- Problem: the CLI implemented its own synchronous probing in `domain_rule.c`
  (`_parse_server_addr`, `_resolve_udp_query`, parallel jobs, `_resolve_query_servers`),
  covering only some protocols; it was a second query path beside the runtime and the
  WebUI, so behaviors such as `response-mode` and timeouts had to be re-simulated and
  could diverge from real results.
- Solution: removed the whole hand-written path (645 lines net), and switched the CLI
  to call `dns_server_trace_domain()` like the WebUI, producing the `RESULT:` and
  `TRACE:` sections from the same real request and covering every upstream type the
  runtime supports (UDP / TCP / TLS / HTTPS / QUIC / HTTP3). The async pipeline does
  not report per-upstream round-trip time, so per-server results carry status code /
  CNAME / IP / TTL but no ms; when no upstream answers, it prints `[无上游应答]`
  (the CLI output strings are not localized). The CLI renders plain text plus a
  terminal graph and DOT; it has no JSON output (use the WebUI API when structured
  data is needed).
- Verification: one upstream of each type (UDP / TCP / TLS / HTTPS / QUIC / HTTP3) was
  tested and all returned per-server results. QUIC and HTTP3 require an OpenSSL build
  with the QUIC API (`--is-quic-supported` returns 0 otherwise and such a config is
  rejected). The test container resolved `dns.adguard-dns.com` to AAAA only, so QUIC
  was verified with `quic://94.140.14.14 -host-name dns.adguard-dns.com` and H3 with
  `server-h3 https://223.5.5.5/dns-query -host-name dns.alidns.com`.

### 3.5 Build and toolchain

**Makefile syntax errors** (`c6517eb`)

- Main Makefile: `export CFLAGS="$(pkg-config ...)"` is invalid syntax;
  changed to `export CFLAGS := $(shell pkg-config --cflags openssl)`;
- `src/Makefile`: `BASE_FILE_NAME` quote definition error, changed to
  `-DBASE_FILE_NAME=\"$(notdir $<)\"`; non-static builds were missing `-lz`,
  causing zlib link failures.

**musl-target bindgen**

- Problem: the default bindgen does not work for musl static builds, and
  `http_server_stream` failed to compile.
- Solution: switched to bindgen-cli for the musl target (`824cfca`) and fixed the
  corresponding stream-processing code.

**libgcc missing in the dynamic runtime image** (`ef17b73`)

- Problem: the cdylib plugin failed to load in the runtime image due to missing
  `libgcc_s`.
- Solution: installed libgcc in the runtime image.

**Rust incremental compilation cache reusing stale artifacts**

- Problem: after C header changes, bindgen-generated bindings could come from cache,
  leading to inconsistent behavior.
- Solution: agreed convention of running `rm -rf plugin/smartdns-ui/target` before
  every Docker build (recorded in project build conventions).

**Local compilation on macOS is not viable**

- Conclusion: FFI and linking depend on the Linux toolchain; always build via Docker
  (builder-base → builder/release, two stages); macOS locally is used for frontend
  development only.

### 3.6 Dual-Engine Geosite and Rule Layering

**Why keep both `geosite-dat` (text) and `geosite-db` (binary)**

- Text lists are easy to edit manually for small custom lists, whereas community
  `geosite.dat` archives contain hundreds of thousands of rules that would consume
  excessive memory and reload slowly if expanded into native ART nodes.
- `geosite-db` calls `gs_open_selected()` via [libgeosite](https://github.com/onion83/geosite-inspector) to **decode only categories
  referenced by active `domain-rules`**. Updates publish via private candidate files,
  validation, atomic swap, and a short lock, retaining the previous runtime on failure and
  capping concurrent runtime generations at 4.
- Regex engines are intentionally split: handwritten `/regexp:/` uses libc POSIX ERE
  (zero extra dependency), while DAT regexes use PCRE2 with stack-arena allocation and
  match/depth/heap limits.
- Layer priority is `geosite-db` < `keyword` < `regexp` < native domain rules (first-match
  within a layer, merged per action across layers); see [geosite-db_en.md](geosite-db_en.md).

### 3.7 Safe Config Updates and Split Databases

**Why config saves validate with the running binary**

- Writing invalid config directly to disk breaks the next restart. `PUT /api/config/file`
  validates candidates in the full main-config context via `-t --internal-check-config-file`
  overlay mode before atomically renaming a same-directory temp file, and refuses to
  overwrite single-file bind mounts. See [safe-config-updates_en.md](safe-config-updates_en.md).

**Why split `smartdns.db` and `smartdns-log.db`**

- Settings and aggregated stats are low-write durable state (e.g., flash on OpenWrt), while
  query logs are high-write and bulky (often RAM or separate storage). Splitting them (with
  automatic migration from legacy single DBs) decouples backup, cleanup, VACUUM, and
  recovery lifecycles.
- WebUI backup grouping keys on type + timestamp + batch suffix to isolate legacy single-file
  backups from paired `-log` / `-settings` backups, and chains restore commands with `&&`
  so WAL/SHM cleanup only runs for databases actually restored.

### 3.8 Concurrent Connection Lifecycle and Generation Isolation

- **Connection generation guards (`conn_gen`)**: upstream TLS/HTTP2/QUIC/TCP connections
  increment a monotonic generation on each reconnect. Locked OpenSSL I/O, conditional close
  helpers, and resetting the receive buffer on new connections prevent stale callbacks or
  handshake results from affecting a newly established connection.
- **Policy/cache generation isolation (`policy_gen`)**: requests and pending-query
  coalescing now track a unified `policy_gen` covering both binary `geosite-db` and legacy
  text geosite reloads, preventing in-flight requests from repopulating flushed caches.
- **Two-pass option parsing and API limits**: attached `-gchild` / `--group=child` forms
  are prescanned on an argv copy via `getopt_long_only()` without mutating replay argv, and
  the config tokenizer preserves empty-quoted arguments. All HTTP body reads (including
  login) share `collect_body_limited()`, separating `413` (too large) from `400` (read error).

### 3.9 `main` Branch Cutover and CI / Image Governance

- **`main` as product line**: after 200+ commits of sustained product work, both repos
  switched default branches from `feature/geosite` to `main` (archiving old snapshots).
  `origin` remains pointed at upstream (`smartdns/smartdns` and `smartdns/smartdns-webui`)
  for continued syncing.
- **Manual-only CI**: day-to-day builds and tests run in local Docker; GitHub Actions and
  Dependabot in both repos are set to `workflow_dispatch` / paused to avoid redundant cloud
  runs.
- **Release image contract**: `Dockerfile.release` keeps `/smartdns/www` baked inside the
  image instead of declaring it as a volume so upgrades are never frozen by stale volumes.
