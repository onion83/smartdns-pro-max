# Geosite Configuration Guide

> 中文版见 [geosite-config.md](geosite-config.md)

The geosite module provides group-based rule management over domain lists, supporting both local files and remote URL data sources, plus runtime hot updates (automatic download, diff comparison, incremental rule add/remove, and clearing the affected DNS caches).

Two parallel rule sources are currently available: the `geosite-dat` / `geosite-set` text-list engine, and category selectors backed by the `geosite-db` binary database (which can be paired with manual `keyword:` / `regexp:` selectors). Both can be configured simultaneously and are documented below; see [geosite-db_en.md](geosite-db_en.md) for build details, internals, and priority semantics.

---

## Directive Overview

| Directive | Description |
|------|------|
| `geosite-updater` | Global update settings (interval, diff algorithm, HTTP parameters, data-dir, etc.), shared by both engines |
| `geosite-dat` | Register a text domain-list data source (local file or remote URL) |
| `geosite-set` | Combine multiple `geosite-dat` sources into one set |
| `geosite-db` | Register a binary category database (local DAT or remote URL) |
| `domain-rules` | Reference a `geosite-set`, `geosite-db` category, or manual selector to apply DNS rules |

---

## geosite-updater

Global update parameters governing download and change-detection behavior for both `geosite-dat` and `geosite-db`; `-data-dir` is also the default data directory for both engines.

```
geosite-updater [interval] [options...]
```

### Positional Arguments

| Argument | Description | Default |
|------|------|--------|
| `interval` | Default **background check interval** (seconds) for all `geosite-dat` sources when omitted on individual directives | `300` (5 minutes) |

### Options

| Option | Description | Default |
|------|------|--------|
| `-data-dir DIR` | Local cache directory for URL data sources | `{working dir}/data` |
| `-diff-algo ALGO` | File change-detection algorithm: `mtime`, `crc32`, `md5` | `mtime` |
| `-http-use-etag yes/no` | Use HTTP ETag conditional requests (requires libcurl at build time) | `no` |
| `-user-agent UA` | User-Agent for HTTP downloads | `smartdns/{version}` |
| `-http-timeout SEC` | Per-download HTTP timeout (seconds), range 1-3600 | `300` |
| `-http-retry N` | Retry count on download failure, range 0-5 | `2` |
| `-http-retry-intval SEC` | Retry interval (seconds), range 1-60 | `3` |

### Example

```conf
geosite-updater 300 -data-dir /smartdns/geosite -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 \
                  -http-retry 3 -http-retry-intval 3
```

If `interval` is omitted on the first declaration, it defaults to 300 seconds; if an earlier `geosite-updater` declaration already exists, its interval is retained. Repeated declarations override only the options they explicitly supply while keeping prior values for the rest; declaring it once is recommended. When `geosite-db` omits its own interval, it inherits the global default interval active at that point in the config. The main loop triggers scheduling every 5 seconds, so the effective check granularity is at least ~5 seconds.

---

## geosite-dat

Register a domain-list data source. It can be a local file path or a remote URL.

```
geosite-dat <name> <file-or-url> [interval] [options...]
```

### Arguments

| Argument | Description |
|------|------|
| `name` | Data source name (unique identifier), e.g. `google`, `gfw` |
| `file-or-url` | Local file path or HTTP(S) URL |
| `interval` | Background check interval (seconds), overriding the global default. `0` disables background auto-checking (does **not** affect the immediate reload triggered by WebUI saves) |

### Options

| Option | Description |
|------|------|
| `-name NAME` | Data source name (same as positional argument) |
| `-file FILE` | File path or URL (same as positional argument) |
| `-interval SEC` | Update interval (same as positional argument) |

### Path Resolution Rules

| Path Format | Resolution | Example |
|----------|----------|------|
| Absolute path | Used as-is | `/etc/smartdns/google.list` |
| `./xxx` or `../xxx` | Relative to `data-dir` | `./google.list` → `{data-dir}/google.list` |
| Bare filename | `data-dir` + filename | `google.list` → `{data-dir}/google.list` |
| `http://...` or `https://...` | Remote URL, auto-downloaded into `data-dir` | `https://example.com/domains.list` |

### Cache File Naming for URLs

Local cache files of URL sources are stored under `data-dir`, named `{domain}-{filename}`:
- `https://example.com/path/gfw.list` → `{data-dir}/example.com-gfw.list`
- `https://raw.githubusercontent.com/xxx/domains` → `{data-dir}/raw.githubusercontent.com-domains`

### Relation to `--check-domain-rule`

Before matching rules, `smartdns --check-domain-rule` synchronously prepares URL sources, but it only downloads sources that have **no local cache file yet**. Sources with a cache are used directly, with no network request (so a check does not wait on HTTP every time). To force a refresh, use the "Download" button in the WebUI, or call the internal `geosite_download_url_files_sync_force()`, which ignores the cache and downloads again.

On a cache hit the check command prints:

```
  cn-services: cached, skip download (/var/lib/smartdns/example.com-cn.list)
```

When a download actually happens, progress is printed per source so a long silent run is not mistaken for a hang:

```
  cn-services: downloading https://example.com/cn.list ...
  cn-services: downloaded
```

### Domain List Format

One domain per line, with the following formats supported:

```
# Comment line
*.google.com          # Wildcard match
.example.com          # Suffix match (equivalent to *.example.com + example.com)
+.example.com         # Include match (matches itself and all subdomains)
google.com            # Exact match
xn--nxasmq6b.com      # Punycode domain (auto-converted from UTF-8)
```

### Examples

```conf
# Local file, checked for changes every 30 seconds
geosite-dat tencent /smartdns/geosite/tencent.list 30

# Bare filename, looked up automatically under data-dir
geosite-dat google google.list

# Remote URL, using the global default interval
geosite-dat gfw https://raw.githubusercontent.com/.../gfw.list

# Remote URL, 60-second update interval
geosite-dat openai https://raw.githubusercontent.com/.../openai.list 60

# Disable automatic updates
geosite-dat custom /etc/smartdns/custom.list 0
```

---

## geosite-set

Combine multiple `geosite-dat` sources into a single set for one-shot reference in `domain-rules`.

```
geosite-set <set-name> <dat1> [dat2] [dat3] ...
```

### Arguments

| Argument | Description |
|------|------|
| `set-name` | Set name |
| `dat1, dat2, ...` | Names of referenced `geosite-dat` sources (must be registered) |

### Example

```conf
# Define data sources
geosite-dat tencent /smartdns/geosite/tencent.list
geosite-dat sina /smartdns/geosite/sina.list
geosite-dat google google.list

# Combine into sets
geosite-set cn-services tencent sina
geosite-set search-services google
```

---

## geosite-db

Register a binary category database (GeoSite DAT) for use by `domain-rules` category selectors. Requires building with `WITH_GEOSITE_DB=1` (default `auto`: automatically enabled when PCRE2 >= 10.42 is found). Decoding and category matching are provided by the standalone [libgeosite](https://github.com/onion83/geosite-inspector) project; see [geosite-db_en.md](geosite-db_en.md) for build and deployment details.

```
geosite-db <file-or-url> [interval]
```

| Argument | Description |
|------|------|
| `file-or-url` | Local DAT file or HTTP(S) URL |
| `interval` | Background check interval (seconds); inherits `geosite-updater`'s default when omitted, `0` loads only at startup |

- Only one `geosite-db` declaration is allowed; relative filenames resolve against `geosite-updater -data-dir` (default `./data`).
- A second `geosite-db` declaration fails config loading and never merges or loads a second DAT file. Saving configs in the WebUI validates the candidate via the C binary first, showing the error and preserving the original file on failure; for manual on-disk edits, run `smartdns -t -c <config>`.
- URL sources are always cached to `{data-dir}/geosite-db.dat`; if no cache exists at startup, it downloads synchronously and reuses `geosite-updater`'s HTTP timeout, retry, ETag, and User-Agent settings. URL sources require a libcurl-enabled build.
- Binary sources have a separate `128 MiB` size limit (text lists are limited to `64 MiB`) and are stored separately from legacy `geosite-dat` text sources, never entering the WebUI text edit/replace APIs.
- Startup validates the full DAT and all active categories/attributes before accepting queries; any missing category or attribute fails startup or candidate updates instead of being silently ignored.
- Download, copy, parsing, indexing, and regex compilation run on a dedicated worker thread; validated candidates are atomically published and synced first (URL sources publish to `{data-dir}/geosite-db.dat`; local input files are read-only) before swapping the runtime under a short lock. Failed publication, corrupt files, missing categories, OOM, or hitting the 4-generation runtime cap retain the previous version.
- Starting with `geosite-db` enabled discards any previously persisted answer cache to avoid serving answers computed under stale category policies.
- The WebUI appends a `geosite.dat*` entry to the end of the Geosite file dropdown. Clicking "Update" checks changes with `geosite-updater`'s diff algorithm (`mtime` / `crc32` / `md5`) and hot-reloads only when changed, while showing last updated time, original/loaded record and group counts, file size, and process RSS. See [geosite-db_en.md](geosite-db_en.md#webui-maintenance-entry-and-statistics) for field definitions.

### Example

```conf
geosite-updater 21600 -data-dir /smartdns/geosite -http-use-etag yes -http-timeout 10
geosite-db https://cdn.jsdelivr.net/gh/Loyalsoldier/v2ray-rules-dat@release/geosite.dat 86400

# Local DAT file, checked every 300 seconds
# geosite-db /smartdns/geosite/geosite.dat 300
```

---

## domain-rules (Referencing Selectors)

`domain-rules` can reference `geosite-set` sets, `geosite-db` categories, and manual `keyword:` / `regexp:` selectors.

```
domain-rules /<selector>/ [options...]
```

| Selector | Description |
|--------|------|
| `/geosite-set:NAME/` | Reference a text-list set; hot-reloads automatically when any source in the set changes |
| `/geosite-db:TAG/` | Reference a binary database category; category names are ASCII-lowercased |
| `/geosite-db:TAG@ATTR/` | Filter a category by attribute; attribute names preserve case |
| `/geosite-db:TAG1,TAG2,.../` | Comma-separated categories (OR): any match applies the same rule's actions |
| `/keyword:TEXT/` | Case-insensitive ASCII substring match; allows only ASCII letters, digits, dots, hyphens, and underscores |
| `/regexp:EXPR/` | libc POSIX ERE (`REG_ICASE\|REG_NOSUB`), compiled at config load and matched at query time |

`/` remains the configuration delimiter with no escape syntax. `/regexp:^https?://example/`, empty expressions, protocol/port forms, and empty items in multi-category lists are all syntax errors. Selectors are limited to 1024 bytes and at most 4096 distinct expressions. `keyword:` and `regexp:` do not depend on `libgeosite` or any DAT file — only `geosite-db` selectors require the database.

When any data source in a `geosite-set` changes, the corresponding `domain-rules` are hot-updated automatically:
- Rules and DNS caches of removed domains are deleted
- Newly added domains have their rules created automatically

### Priority

Priority from lowest to highest: `geosite-db`, `keyword`, `regexp`, native domain rules. Within the same group, GeoSite rules are matched in first-declaration order and the first match sets that layer's rule name and actions; `keyword` / `regexp` layers are processed in selector first-appearance order, with later matching selectors overriding identical actions while inheriting unset ones.

Legacy `geosite-dat`/`geosite-set` lists expand into native ART domain rules, so overlapping domains carry native-rule priority. Both engines can coexist, merging **per action** — e.g., legacy `-n isp` and new `-a 192.0.2.43` can both apply. To keep rule names and actions under one policy, avoid overlapping the same domain across both rule sets.

### Options and Actions

All selectors reuse existing `domain-rules` actions (`-n`, `-a`, `-cname`, `-rr-ttl`, etc.) without expanding DAT domains into ART nodes; `-address` is a valid long-option alias for `--address`.

When saving config files in the WebUI, the backend validates the candidate via the C binary; referencing a category absent from the DAT reports the exact category name and leaves the original file untouched.

### Examples

```conf
# Text-list sets
domain-rules /geosite-set:cn-services/ -n cn
domain-rules /geosite-set:gfw-services/ -n free
domain-rules /geosite-set:ad-services/ -n cn -address 127.0.0.1

# Binary database categories
domain-rules /geosite-db:google/ -n free -speed-check-mode none
domain-rules /geosite-db:google,microsoft,baidu/ -n free
domain-rules /geosite-db:category-ads-all/ -a #
domain-rules /geosite-db:steam@cn/ -n domestic

# Manual selectors
domain-rules /keyword:apple/ -n free
domain-rules /regexp:^facebook[0-9]+[.]com$/ -n free
```

---

## Full Configuration Example (Text-List Engine)

```conf
# Upstream DNS server groups
server 223.5.5.5 -g cn -e
server 8.8.8.8   -g free -e
server 119.29.29.29 -g default

# Global update settings
geosite-updater 300 -data-dir /smartdns/geosite -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 -http-retry 3

# Data source definitions
geosite-dat tencent /smartdns/geosite/tencent.list 30
geosite-dat sina    ./sina.list 30
geosite-dat gfw     https://raw.githubusercontent.com/.../gfw.list 60
geosite-dat openai  https://raw.githubusercontent.com/.../openai.list
geosite-dat ad      https://raw.githubusercontent.com/.../category-ads-all.list

# Set definitions
geosite-set cn-services tencent sina
geosite-set ai-services openai
geosite-set gfw-services gfw
geosite-set ad-services ad

# Rule references
domain-rules /geosite-set:cn-services/ -n cn
domain-rules /geosite-set:ai-services/ -n free -address #6
domain-rules /geosite-set:gfw-services/ -n free
domain-rules /geosite-set:ad-services/ -n cn -address 127.0.0.1
```

---

## geosite-db Configuration Example

The snippet below matches `examples/conf/geosite-db.conf`, included from the main config via `conf-file conf/geosite-db.conf`:

```conf
geosite-updater 21600 -data-dir /smartdns/geosite -diff-algo crc32 \
               -http-use-etag yes -http-timeout 10 -http-retry 3 -http-retry-intval 3
geosite-db https://cdn.jsdelivr.net/gh/Loyalsoldier/v2ray-rules-dat@release/geosite.dat 86400

domain-rules /geosite-db:category-ads-all/ -n block -a #
domain-rules /geosite-db:microsoft/ -n isp
domain-rules /geosite-db:apple/ -n isp
domain-rules /geosite-db:gfw/ -n free -speed-check-mode none
domain-rules /geosite-db:openai/ -n free -speed-check-mode none

domain-rules /regexp:^test1/ -address 127.0.0.1
domain-rules /keyword:test2/ -address 127.0.0.2
```

> `keyword:` and `regexp:` are exact selector prefixes — do not mistype them as `keyworkd:` or `regex:`, which are treated as literal domain strings and silently fail to match.

Manual `/regexp:/` uses POSIX ERE: `(...)`, `\.`, and `{2}` work, but `\d` matches literal `'d'` — use `[0-9]` for digits. Regexes inside a GeoSite DAT use PCRE2, where `\d` works; the two syntaxes are not interchangeable. See [geosite-db_en.md](geosite-db_en.md) for verified examples.

---

## Runtime Behavior

### Startup Phase

1. Parse the `geosite-updater` global settings
2. Parse `geosite-dat` and register data sources:
   - **Local file**: verify existence, record initial state (mtime/crc32/md5), cache the domain list
   - **Remote URL**: if the local cache exists, use it directly and snapshot the domain list (for diffing); if not, do not block startup — the first download is submitted at the first periodic check (about 5 seconds after startup) and retried automatically every 5 seconds on failure until it succeeds
3. Parse `geosite-set` and build set-to-source references
4. Parse `geosite-db` (if configured): download synchronously when no URL cache exists, validate the full DAT and all active categories/attributes, and build category indexes; any missing category or attribute fails startup instead of being ignored
5. Parse `domain-rules`: text sets expand into ART rules; `geosite-db` / `keyword` / `regexp` selectors register policy keys only without expanding DAT domains

### Runtime Updates (Linux)

1. The main loop runs a periodic check every 5 seconds; each data source is gated by its own `interval` (the gate timestamp is independent of the file mtime/hash baseline)
2. **URL sources**: due sources are submitted to a background thread for async download (non-blocking); on completion the main thread is notified via eventfd and runs `geosite_reload_rules()`
3. **Local files**: due sources are checked with a cheap stat/hash probe; when a change is detected, `geosite_reload_rules()` runs synchronously in the main loop
4. `geosite_reload_rules()` behavior:
   - Diff the old and new domain lists (pure in-memory diff) and delete ART rules of removed domains
   - Replay the saved rule argv, re-expanding all domain rules from the new file content
   - When content actually changed (domains added or removed), run `dns_cache_flush()` to clear the DNS cache (reloads with unchanged content do not flush)
5. After the update the domain cache is swapped and the next change-detection cycle begins

### Binary Database Updates (`geosite-db`)

Unlike text-list `geosite_reload_rules()`, `geosite-db` builds a complete candidate snapshot on a dedicated worker thread:

1. The main loop schedules checks every 5 seconds gated by `interval`; URL sources reuse HTTP timeout/retry/ETag, while local sources are copied to a private candidate while checking pre-/post-copy metadata.
2. The worker thread performs copying, parsing, selective category indexing, and regex compilation; the candidate must contain every active category/attribute or it is rejected.
3. Once validated, URL-source candidates are atomically published and fsynced to `{data-dir}/geosite-db.dat` before swapping the in-memory runtime under a short lock; local input files are read-only. Failed file publication never swaps. Corrupt files, missing categories, OOM, or hitting the 4-generation cap keep the previous version.
4. Each request pins one runtime across group selection, rule matching, and CNAME target re-checks; CNAME/DNS64 sub-requests inherit the parent generation, and an old generation is freed after its last reference drops.
5. During publication new requests temporarily bypass the answer cache and old-generation requests cannot write to it; stale cache entries are cleared after the swap.
6. Private candidate temp directories use `TMPDIR` (default `/tmp`) and are cleaned up after startup and refresh; the runtime user must be able to create files there.

Update local DAT files via temp file + atomic `rename`; if an external process overwrites the file with corrupt data, only the old in-memory runtime is preserved and SmartDNS does not claim to restore that external file.

### Hot-Reload Scope and Effect Latency

> **Important: hot reload covers only the content of geosite data files** — `geosite-dat` text lists or the `geosite-db` DAT file, using separate mechanisms (ART rule replay vs. category-runtime snapshot swap). Everything else — including `geosite-dat` / `geosite-set` / `geosite-db` / `domain-rules` definition lines, server configuration, and any global parameters in the config file — is **outside the hot-reload scope and requires a service restart**.

The diagram below shows the text-list engine; see the previous subsection for the `geosite-db` update flow.

```
                    geosite data file content change
                                  │
             ┌────────────────────┴────────────────────┐
             │                                          │
   WebUI edit + save (active)              External edit / URL subscription (passive)
             │                                          │
  PUT /api/config/geosite/file           Periodic check (5s tick,
             │                           gated by interval)
  geosite_dat_mark_updated()                        │
             │                              Change detection (mtime / crc32 / md5)
             └────────────────────┬─────────────────────────┘
                                  │
                     geosite_reload_rules() (synchronous)
                                  │
          ┌───────────────────────┼────────────────────────┐
          │                       │                        │
  Diff old/new domain lists   Replay saved rule argv   Content changed?
  Delete rules of removed     Re-expand from the new          │
  domains                     file content              yes → dns_cache_flush()
                                                          no  → skip (no flush)
                                  │
                Subsequent queries use the new rules immediately, no restart
```

| Change | How it takes effect |
|------|----------|
| Editing/saving a geosite file in the WebUI | **Immediate**: after writing the file, `geosite_dat_mark_updated()` triggers a synchronous reload, bypassing the interval gate |
| External local-file modification (scp/vim etc.) | Detected by the periodic check and reloaded automatically (latency ≤ interval + 5 seconds) |
| URL subscription updates | Reloaded as soon as the download completes; the wait is the subscription polling interval (`interval`) |
| `geosite-db` URL / local DAT updates | Checked per `interval`; worker validates candidate, atomically publishes and swaps runtime; failures retain previous version |
| Modifying `smartdns.conf` (`geosite-dat` / `geosite-set` / `geosite-db` / `domain-rules` / server definitions) | **Service restart required**, outside the hot-reload scope |
| Saving config files in the WebUI | Backend validates candidate via the C binary; missing DAT categories report the exact name and preserve the old file; restart is still required after validation passes |

`interval` only controls the background polling frequency (external-edit detection, subscription update checks, DAT update checks). To make external modifications take effect faster, lower the corresponding source's `interval`. `interval=0` does not affect the immediate reload triggered by WebUI saves of text files; for `geosite-db`, it means load at startup only.

### Change-Detection Algorithms

| Algorithm | Description | Typical Use |
|------|------|----------|
| `mtime` | Compare file modification times (default) | Local files, low overhead |
| `crc32` | Compare CRC32 checksums | URL-downloaded files requiring accurate content-change detection |
| `md5` | Compare MD5 hashes | Highest accuracy, slightly higher CPU cost |

For `crc32` / `md5`, hashing is skipped entirely when the file mtime is unchanged (mtime fast path), so periodic checks cost roughly the same as the `mtime` algorithm.

### Startup Logs

Once running normally, the geosite feature logs at NOTICE level:
```
[2026-04-03 14:00:00,000][NOTICE] ... geosite feature geosite-mod-202604031400
[2026-04-03 14:00:00,000][NOTICE] ... geosite: 8 dat source(s) (3 local, 5 url), 5 set rule(s), interval=300, diff_algo=crc32
```

During updates, INFO-level logs are emitted:
```
[2026-04-03 14:05:00,000][ INFO] ... geosite: tencent changed (crc32), reloading domain rules
[2026-04-03 14:05:00,100][ INFO] ... geosite: reload complete, 15230 domains added, 12 rules removed
```

Saving a geosite file via the WebUI triggers an immediate reload:
```
[2026-04-03 14:05:00,000][ INFO] ... geosite-dat tencent: file updated, reloading domain rules
```

When `geosite-db` is enabled, after a candidate is validated and published (URL source path):
```
geosite-db: validated generation published from /smartdns/geosite/geosite-db.dat
```

> The main timer and periodic scheduling are analysed in the [Design Intent and Development History](design-and-history_en.md).
