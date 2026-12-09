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

## Appendix: SmartDNS Main Timer Implementation

> This section looks at the two timing mechanisms in this branch: the timer-wheel thread used for
> cache expiry, and the tick of the query-serving main loop. The geosite 5-second check belongs to
> the latter and has nothing to do with `dns_timer_*`.

### 1. Two clocks

| | Timer-wheel thread | epoll main loop |
|---|---|---|
| Entry | `dns_timer_init()` → `tw_init_timers()` | `dns_server_run()` |
| Tick | fixed 1 second | 100 ms base, stretched to about 1 s when idle |
| Thread | dedicated pthread | main thread |
| Responsibility | DNS cache entry expiry | TCP idle reclaim, IPv6 readiness check, hosts update, geosite check, stats, cache dump |

The split is deliberate: cache expiry involves many timers with very short callbacks, so running
it on its own thread does not disturb the query event loop; a geosite hot reload changes rule
tables and flushes the DNS cache and must stay serialized with query handling, so it belongs to
the main loop.

### 2. A five-level timer wheel

`struct tw_base` is a Linux-kernel-style five-level wheel:

- `tv1`: 1024 slots (`TVR_BITS = 10`), one second per slot, covering 1024 seconds;
- `tv2`–`tv5`: 64 slots each (`TVN_BITS = 6`), each level 64× wider than the previous one;
- total span `MAX_TVAL = 2^(10 + 4×6) - 1` seconds, about 2^34 s (~545 years); longer expiries are
  clamped to this limit;
- a timer is a `struct tw_timer_list` with an embedded `list_head`, owned by the user's object
  (a cache entry), so inserting into the wheel needs no allocation.

Callers pass a **relative number of seconds**. `tw_add_timer()` converts it to a logical instant
under the spinlock:

```c
timer->expires += base->jiffies - 1;
```

It then picks a level from `expires - jiffies`: less than 1024 seconds goes to `tv1`, larger
values to `tv2`…`tv5`; an already-expired timer (negative difference) goes into the current `tv1`
slot and fires on the next tick.

### 3. The runner thread

`timer_work()` is a permanent thread that loops over three steps:

1. `run_timers()` handles the current tick;
2. align the next wake-up to a 1-second boundary relative to the start time
   (`expect_time = start_time + n × 1000`), avoiding accumulated drift from callback run time;
3. `pthread_cond_timedwait()` until that instant; the same condition variable doubles as the stop
   signal, and the clock is `CLOCK_MONOTONIC`.

Inside `run_timers()`:

- when the low 10 bits of `jiffies` are 0 (a `tv1` wrap), `tv2` is cascaded; because
  `_tw_cascade()` returns the bucket index, deeper levels continue only when that index is 0
  (the next level's wrap), and `tv3` / `tv4` / `tv5` follow the same rule;
- the whole current `tv1` slot is moved to a temporary list, `jiffies++`, then each callback runs;
- **the spinlock is released before each callback**, so callbacks may safely `add` / `del` / `mod`
  timers — cache expiry relies on exactly that.

The price is that callbacks run serially on the timer thread: any blocking callback delays every
cache expiry on that thread, and logical time falls behind the wall clock. Today callbacks only
touch cache state and submit prefetches, with no network waits, so the impact is bounded.

### 4. Logical time: no catch-up, no replay

`jiffies` starts from the `gettimeofday()` second count and then increments once per tick. It is not
wall-clock time but "seconds the wheel has walked":

- NTP stepping the wall clock neither jumps nor rewinds timers;
- after a process pause (SIGSTOP, container freeze, host suspend) `jiffies` does not catch up, so
  due timers are postponed uniformly instead of firing in a burst;
- a slow callback also advances `jiffies` only by ticks, so expiry slips later but no slot is
  skipped.

That is the right trade-off for a DNS cache: deleting an expired entry a little late only keeps
the cache around longer, while a wall-clock jump invalidating a large batch of entries at once
would be much worse.

### 5. Resolution and boundaries

- 1-second resolution; no sub-second timers. A due instant is recorded as "jiffies at insertion +
  timeout - 1", so the actual firing error is 1–2 ticks and usually slightly early.
- `tw_add_timer()` does not check whether a timer is already queued; for a pending timer you must
  use `tw_mod_timer*()`. The cache code does "call `dns_timer_mod()` first, and only when it
  returns 0 (was not pending) follow with `dns_timer_add()`".
- `tw_mod_timer_pending()` only adjusts pending timers; for a non-pending timer it returns 0 and
  does not queue it. `tw_mod_timer()` always queues the timer.
- On shutdown `dns_timer_stop()` only stops and joins the thread; `base` stays usable for `del`
  until `dns_timer_destroy()` after the cache is torn down. `_smartdns_exit()` stops the timer
  before exiting the client/server precisely so no callback touches objects being destroyed.

### 6. The only user: the DNS cache

In this branch the wheel has exactly one user, `src/dns_cache.c`. A cache entry is queued at
insert time; on expiry `dns_cache_expired()` calls `_dns_server_cache_expired()` and acts on the
returned action:

| Action | Behavior |
|---|---|
| `OK` | release one reference; with prefetch enabled the entry is left for the prefetch response to update |
| `UPDATE` | re-arm with `info.timeout` (no caller currently returns this) |
| `DEL` | delete the entry (unhash, unlink, remove timer) |
| `RETRY` | the comment intends a retry after 5 minutes (`DNS_CACHE_FAIL_TIMEOUT`) |

The queued delay is not the raw TTL: `_dns_server_get_cache_timeout()` combines `prefetch`,
`serve-expired`, EDNS0 DO and other settings; with prefetch off, a non-NOERROR result is deleted
on expiry.

One implementation detail worth noting: when the callback runs, the timer has already been
detached from the wheel, and `dns_timer_mod()` now only modifies pending timers
(`tw_mod_timer_pending()`). The `UPDATE` / `RETRY` branches therefore do not actually re-arm the
timer; they only release one reference. A successful prefetch re-arms it through
`dns_cache_update_timer()` in the prefetch response, so the normal path is unaffected; when
prefetch submission fails (`RETRY`), the entry stays in the hash until a query for the same name
replaces it or capacity eviction removes it. It is never served as valid cache (a TTL check
follows the lookup), but this differs from the "retry after 5 minutes" comment.

### 7. The main loop's 100 ms / 1 s / 5 s cadence

`dns_server_run()` uses 100 ms as its base tick:

- each tick calls `_dns_server_period_run(msec)`; when `msec % 10 == 0` the per-second maintenance
  runs (TCP idle check, IPv6 readiness check, cache dump, stats);
- the second counter `sec` increments on every per-second maintenance, and when `sec % 5 == 0`
  the hosts file is refreshed and `geosite_check_and_download()` is called;
- when the request list is empty, `msec` is rounded up to a multiple of 10 and `epoll_wait` sleeps
  up to about one second, cutting idle CPU while still guaranteeing that per-second work is not
  skipped;
- after a stall, the loop performs maintenance once for the current `msec`; missed seconds are not
  replayed one by one. The 5-second check therefore counts executions rather than wall time and is
  postponed, never caught up in a burst.

geosite URL downloads do not run in the main loop: a due source is submitted to a background
thread, and completion writes an eventfd that wakes the main loop, which then runs
`geosite_reload_rules()` on the main thread. That is why the timer wheel has no part in geosite —
a hot reload needs the main-thread context, not a short "run at this instant" callback.

### 8. Summary

- Cache expiry: dedicated wheel thread, 1-second resolution, logical time, re-armable and
  removable, serial callbacks;
- Service maintenance: query main loop, 100 ms base tick, per-second work, 5-second
  geosite/hosts, idle frequency reduction;
- neither depends on the wall clock; after a pause they postpone rather than compensate;
- the boundary is clear: the wheel only handles single-object, short, non-blocking timers;
  anything needing main-thread context or able to block goes to the main loop or a background
  thread plus eventfd.
