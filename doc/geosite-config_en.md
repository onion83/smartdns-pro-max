# Geosite Configuration Guide

> 中文版见 [geosite-config.md](geosite-config.md)

The geosite module provides group-based rule management over domain lists, supporting both local files and remote URL data sources, plus runtime hot updates (automatic download, diff comparison, incremental rule add/remove, and clearing the affected DNS caches).

---

## Directive Overview

| Directive | Description |
|------|------|
| `geosite-updater` | Global update settings (interval, diff algorithm, HTTP parameters, etc.) |
| `geosite-dat` | Register a domain data source (local file or remote URL) |
| `geosite-set` | Combine multiple geosite-dat sources into one set |
| `domain-rules` | Reference a geosite-set and apply DNS rules to matching domains |

---

## geosite-updater

Global update parameters that affect the download and change-detection behavior of all geosite-dat sources.

```
geosite-updater [interval] [options...]
```

### Positional Arguments

| Argument | Description | Default |
|------|------|--------|
| `interval` | Default **background check interval** (seconds) for all geosite-dat sources | `300` (5 minutes) |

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
geosite-updater 300 -data-dir /smartdns/data -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 \
                  -http-retry 3 -http-retry-intval 3
```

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
| `./xxx` or `../xxx` | Relative to data-dir | `./google.list` → `{data-dir}/google.list` |
| Bare filename | data-dir + filename | `google.list` → `{data-dir}/google.list` |
| `http://...` or `https://...` | Remote URL, auto-downloaded into data-dir | `https://example.com/domains.list` |

### Cache File Naming for URLs

Local cache files of URL sources are stored under data-dir, named `{domain}-{filename}`:
- `https://example.com/path/gfw.list` → `{data-dir}/example.com-gfw.list`
- `https://raw.githubusercontent.com/xxx/domains` → `{data-dir}/raw.githubusercontent.com-domains`

### Relation to `--check-domain-rule`

Before matching rules, `smartdns --check-domain-rule` synchronously prepares URL sources,
but it only downloads sources that have **no local cache file yet**. Sources with a cache
are used directly, with no network request (so a check does not wait on HTTP every time).
To force a refresh, use the "Download" button in the WebUI, or call the internal
`geosite_download_url_files_sync_force()`, which ignores the cache and downloads again.

On a cache hit the check command prints:

```
  cn-services: cached, skip download (/var/lib/smartdns/example.com-cn.list)
```

When a download actually happens, progress is printed per source so a long silent run is
not mistaken for a hang:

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
+example.com          # Include match (matches itself and all subdomains)
google.com            # Exact match
xn--nxasmq6b.com      # Punycode domain (auto-converted from UTF-8)
```

### Examples

```conf
# Local file, checked for changes every 30 seconds
geosite-dat tencent /smartdns/data/tencent.list 30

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

Combine multiple geosite-dat sources into a single set for one-shot reference in `domain-rules`.

```
geosite-set <set-name> <dat1> [dat2] [dat3] ...
```

### Arguments

| Argument | Description |
|------|------|
| `set-name` | Set name |
| `dat1, dat2, ...` | Names of referenced geosite-dat sources (must be registered) |

### Example

```conf
# Define data sources
geosite-dat tencent /smartdns/data/tencent.list
geosite-dat sina /smartdns/data/sina.list
geosite-dat google google.list

# Combine into sets
geosite-set cn-services tencent sina
geosite-set search-services google
```

---

## domain-rules (Referencing geosite-sets)

Use the `/geosite-set:<name>/` syntax to reference a geosite-set in `domain-rules`.

```
domain-rules /geosite-set:<set-name>/ [options...]
```

When any data source in a geosite-set changes, the corresponding domain-rules are hot-updated automatically:
- Rules and DNS caches of removed domains are deleted
- Newly added domains have their rules created automatically

### Example

```conf
# Domains in the cn-services set use the domestic DNS server
domain-rules /geosite-set:cn-services/ -n cn

# Domains in the gfw set use the proxy DNS
domain-rules /geosite-set:gfw-services/ -n free

# Ad domains return an empty address
domain-rules /geosite-set:ad-services/ -n cn -address 127.0.0.1
```

---

## Full Configuration Example

```conf
# Upstream DNS server groups
server 223.5.5.5 -g cn -e
server 8.8.8.8   -g free -e
server 119.29.29.29 -g default

# Global update settings
geosite-updater 300 -data-dir /smartdns/data -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 -http-retry 3

# Data source definitions
geosite-dat tencent /smartdns/data/tencent.list 30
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

## Runtime Behavior

### Startup Phase

1. Parse the `geosite-updater` global settings
2. Parse `geosite-dat` and register data sources:
   - **Local file**: verify existence, record initial state (mtime/crc32/md5), cache the domain list
   - **Remote URL**: if the local cache exists, use it directly and snapshot the domain list (for diffing); if not, do not block startup — the first download is submitted at the first periodic check (about 5 seconds after startup) and retried automatically every 5 seconds on failure until it succeeds
3. Parse `geosite-set` and build set-to-source references
4. Parse `domain-rules`, loading domains into the ART tree

### Runtime Updates (Linux)

1. The main loop runs a periodic check every 5 seconds; each data source is gated by its own
   `interval` (the gate timestamp is independent of the file mtime/hash baseline)
2. **URL sources**: due sources are submitted to a background thread for async download
   (non-blocking); on completion the main thread is notified via eventfd and runs
   `geosite_reload_rules()`
3. **Local files**: due sources are checked with a cheap stat/hash probe; when a change is
   detected, `geosite_reload_rules()` runs synchronously in the main loop
4. `geosite_reload_rules()` behavior:
   - Diff the old and new domain lists (pure in-memory diff) and delete ART rules of removed domains
   - Replay the saved rule argv, re-expanding all domain rules from the new file content
   - When content actually changed (domains added or removed), run `dns_cache_flush()` to
     clear the DNS cache (reloads with unchanged content do not flush)
5. After the update the domain cache is swapped and the next change-detection cycle begins

### Hot-Reload Scope and Effect Latency

> **Important: hot reload currently covers only the content of geosite data files (domain lists).**
> Everything else — including the `geosite-dat` / `geosite-set` / `domain-rules` definition
> lines, server configuration, and any global parameters in the config file — is **outside
> the hot-reload scope and requires a service restart**.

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
| Modifying smartdns.conf (`geosite-dat` / `geosite-set` / `domain-rules` / server definitions) | **Service restart required**, outside the hot-reload scope |

`interval` only controls the background polling frequency (external-edit detection,
subscription update checks). To make external modifications take effect faster, lower the
`interval` of the corresponding `geosite-dat`. `interval=0` does not affect the immediate
reload triggered by WebUI saves.

### Change-Detection Algorithms

| Algorithm | Description | Typical Use |
|------|------|----------|
| `mtime` | Compare file modification times (default) | Local files, low overhead |
| `crc32` | Compare CRC32 checksums | URL-downloaded files requiring accurate content-change detection |
| `md5` | Compare MD5 hashes | Highest accuracy, slightly higher CPU cost |

For `crc32` / `md5`, hashing is skipped entirely when the file mtime is unchanged (mtime
fast path), so periodic checks cost roughly the same as the `mtime` algorithm.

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

---

## Appendix: Main Timer and geosite Scheduling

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
