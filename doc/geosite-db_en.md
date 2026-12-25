# GeoSite Database and Core Domain Selectors

> 中文版见 [geosite-db.md](geosite-db.md)

Merged into the `feature/geosite` branch. The standalone library project is [geosite-inspector](https://github.com/onion83/geosite-inspector), providing the `libgeosite` library and the `geosite-inspector` CLI; original design-phase semantics are preserved in the [geosite-db and Domain Matching Design Memo](geosite-db-design-memo.md) (Chinese).

## Build and Deployment

```sh
make WITH_GEOSITE_DB=1
# Keep runtime dynamic loading mode:
make WITH_GEOSITE_DB=1 GEOSITE_LINK=dynamic
# Manual rules only:
make WITH_GEOSITE_DB=0
```

The default is `WITH_GEOSITE_DB=auto`: when `pkg-config` finds PCRE2 >= 10.42 the library is built automatically, and the default `GEOSITE_LINK=static` links `libgeosite.a` and `libpcre2-8.a` directly into the main binary so neither shared library is required at runtime. If the static PCRE2 archive is missing, the build fails instead of falling back to dynamic linking. `make geosite-lib` can build the selected library mode standalone. `GEOSITE_LINK=dynamic` builds and loads `libgeosite.so` at runtime, while still linking PCRE2 statically inside that shared library. On Linux the dynamic lookup order is `libgeosite.so` next to the executable, followed by the system dynamic library search path; it never loads arbitrarily from the current working directory. Older libraries lacking the selector ABI are explicitly reported as incompatible.

`third_party/build_geosite.sh` fetches the pinned commit `674a325624d7f83f0f25ce70442f15439db284e7` from the standalone [geosite-inspector](https://github.com/onion83/geosite-inspector) repository, builds inside the git-ignored `third_party/geosite/` cache, and installs only the library, public header, and MIT license into `third_party/geosite/install/`. The SmartDNS repository only keeps the build script and the public API header needed by the core — it does not commit the standalone implementation sources. The script verifies that the header matches the pinned revision and isolates build artifacts per compiler target. Override the install prefix with `LOCAL_GEOSITE_INSTALL` or point to a clean local checkout with `GEOSITE_SOURCE_DIR`; always update the public header when bumping the pinned commit.

`make install WITH_GEOSITE_DB=1 GEOSITE_LINK=dynamic` installs the shared library to `SLIBDIR`. For manual dynamic deployments, place `libgeosite.so` next to the `smartdns` binary. Static mode does not install a standalone library. The static PCRE2 archive must match the target architecture and libc. Existing OpenSSL/libcurl static build options remain unchanged; local regressions link against system dynamic OpenSSL/libcurl and are not static release bundles. The current SmartDNS integration target is Linux; see the standalone project docs for macOS/Windows build support.

## Configuration

```conf
geosite-updater -data-dir /var/lib/smartdns -http-use-etag yes -http-timeout 60
geosite-db https://cdn.jsdelivr.net/gh/Loyalsoldier/v2ray-rules-dat@release/geosite.dat 86400

domain-rules /geosite-db:google/ -n free -speed-check-mode none
domain-rules /geosite-db:google,microsoft,baidu/ -n free
domain-rules /geosite-db:category-ads-all/ -a #
domain-rules /geosite-db:steam@cn/ -n domestic

domain-rules /keyword:apple/ -n free
domain-rules /regexp:^facebook/ -n free
```

Local files are also supported: `geosite-db /absolute/path/geosite.dat 300`. Relative filenames resolve against `geosite-updater`'s `data-dir`, defaulting to `./data` (with SmartDNS's working directory determined by its standard startup behavior). Only a single `geosite-db` declaration is allowed; omitting the interval inherits `geosite-updater`'s default interval, and `0` loads only at startup. The main loop schedules checks every 5 seconds, so the effective polling granularity is at least ~5 seconds.

`geosite-updater` may appear multiple times: later declarations override only the global options they explicitly specify and keep previous values for omitted options; the default interval is likewise updated only when explicitly provided. Declaring it once before any `geosite-dat` and `geosite-db` directives is recommended so paths and intervals do not depend on declaration order. `geosite-db` may only be declared once; a second declaration fails config loading and will never merge or load a second DAT file. When saving configs in the WebUI, the backend validates the candidate via the C binary first and preserves the original file on failure; direct on-disk edits are not auto-validated — run `smartdns -t -c <config>` manually to check.

Category selectors accept `tag`, `tag@attribute`, and comma-separated multiple selectors. Multiple categories are combined with OR: any match triggers the same rule's action, while rule priority is still calculated for the rule as a whole. Category names are lowercased as ASCII, while attribute names preserve case; empty items are syntax errors. All `full`/`domain`/`keyword`/`regexp` entries inside the database participate in membership matching. Any missing category or attribute fails startup or candidate updates instead of being silently ignored. When saving in the WebUI, missing categories are reported by name while keeping the previous config. You can inspect available categories beforehand with the standalone CLI. Binary sources are stored separately from legacy `geosite-dat`/`geosite-set` text sources and do not enter the legacy text edit/replace APIs.

Manual `keyword:` is a case-insensitive ASCII substring match. Manual `regexp:` uses libc POSIX ERE, compiled at config load and executed via `regexec` at query time; it does not load `libgeosite` or require a DAT file. It is **not** PCRE2 or Go regexp, so `(?:...)`, lookarounds, and backreferences are unsupported; grouping `(...)`, escaped dots `\.`, and `{2}` quantifiers work, but `\d` is **not** a digit class — write `[0-9]` instead. In testing, `^bar\d{2}\.example\.com$` fails to match `bar42.example.com` and instead matches `bardd.example.com`, whereas `^foo[0-9]{2}\.example\.com$` matches `foo42.example.com`. Regular expressions inside a GeoSite DAT are handled by `libgeosite`'s PCRE2 engine, where `\d` works (`^img\d{2}\.example\.com$` matches `img42.example.com`). Inputs are DNS domain names, supporting existing IDNA-converted ASCII domains. Selectors are limited to 1024 bytes and at most 4096 distinct expressions.

`/` remains the configuration delimiter with no new escape convention. `/regexp:^https?://example/`, empty expressions, and protocol/port forms fail with configuration syntax errors. Valid regex metacharacters are allowed; plain keywords only accept ASCII letters, digits, dots, hyphens, and underscores.

## Coexistence with Legacy `geosite-dat`

Legacy `geosite-dat`/`geosite-set` and the new `geosite-db` can be configured side by side; the two update pipelines build and publish rules independently. Legacy lists expand into native ART domain rules, so overlapping domains carry native-rule priority. Priority merges **per action**: for example, if a legacy rule sets `-n isp` and a new rule sets `-a 192.0.2.43 -rule-name BINARY-APPLE`, `apple.com` can display the legacy auto-generated rule name `drn-...` while returning the new rule's static address. To keep rule names and actions under one policy, avoid covering the same domain in both rule sets or disable the overlapping `geosite-set` rule.

## Priority and Actions

Priority from lowest to highest: `geosite-db`, `keyword`, `regexp`, native domain rules. Within the same group, GeoSite rules are evaluated in first-declaration order and the first matching rule determines that layer's rule name and actions; subsequent GeoSite rules do not participate. The `keyword` and `regexp` layers are still processed in selector first-appearance order, with later matching selectors overriding identical actions while inheriting unset ones. Matching order and the four wildcard semantics inside native ART remain unchanged:

- `*-a.example.com`: existing prefix wildcard.
- `*.example.com`: subdomains only.
- `-.example.com`: apex domain only.
- `+.example.com`: apex domain and subdomains.

Each selector stores a single isolated key in the policy tree, reusing address, CNAME, nameserver, TTL, SOA, speed-check, and all other existing actions without expanding DAT domains into ART nodes. Inherited groups continue to share actions via reference counting and copy-on-write. `-g` edits to an existing group do not re-inherit over that group, and auto-generated rule names stay in the target group. Expressions do not generate meaningless automatic PTR records.

When overriding across layers, an explicit address overrides a lower-layer SOA/ignore for that address family; an IPv4-only exception keeps a lower-layer IPv6 block intact. Runtime matching errors return `SERVFAIL` rather than falling through as a miss. Diagnostic queries share the same matching path as live queries; debug logs print the matched raw expression.

## Updates, Memory, and Shutdown

At startup the full DAT and all active categories/attributes are validated before accepting queries. URL sources download synchronously when no cache exists, or load directly from cache when present. Background updates reuse existing HTTP timeout, retry, User-Agent, ETag, size limit, and safe publishing logic; the binary size cap is a separate `128 MiB` limit instead of the text list `64 MiB` limit. Download, copy, parsing, indexing, and regex compilation all run on a dedicated worker thread; the DNS main loop only submits tasks.

Each candidate builds a complete snapshot and category selectors. Once validated, the candidate is atomically renamed to `data-dir/geosite-db.dat` and synced before swapping the runtime under a short lock. Failed file publication never swaps the runtime; if directory `fsync` fails after rename, a durability warning is reported accurately. Unchanged candidates do not trigger rebuilds, and ETags advance only after a candidate is accepted. Corrupt files, missing categories/attributes, or OOM keep the previous version.

A single request pins one runtime across group selection, rule matching, and CNAME target re-checks. New queries pick up the new snapshot, and CNAME/DNS64 sub-requests inherit the parent request's runtime reference; an old snapshot is reclaimed once its last reference drops. At most **4** runtimes (including a candidate) may coexist; exceeding this cap rejects the current update cycle and retries later. During publication, new queries temporarily bypass the answer cache and old-runtime requests are barred from writing back to it; a short read lock guards cache insert/replace so stale responses cannot pollute the new generation. Cache flushing runs outside the runtime lock. Starting with `geosite-db` enabled discards any previously persisted answer cache to avoid serving answers computed under stale category policies.

Selectors only add a rule-pointer index without duplicating domain strings or compiled PCRE2 objects; updates still require old and new versions to coexist briefly, so memory is not a fixed double-slot overwrite.

Local files are first copied to a private candidate while checking pre-/post-copy metadata before building; if an external process overwrites the local input with a corrupt file, only the old in-memory runtime is retained — SmartDNS does not claim to restore that external file. Update local DAT files with a temp file plus atomic `rename`.

The private candidate temp directory uses the process `TMPDIR`, falling back to `/tmp`. Candidate directories are cleaned up after startup and background refreshes complete. The runtime user must be able to create files in that directory.

Worker threads start only after daemon `fork`. On shutdown, in-flight libcurl transfers are cancelled, retry waits are woken up, worker threads are joined, and then the database is freed; binary URL sources require a libcurl-enabled build and do not fall back to shell downloaders.

## Verification

```sh
make WITH_GEOSITE_DB=1
python3 test/integration/geosite_db.py
# Project GoogleTest suite (requires gtest, dig, libcurl, and test deps):
make -C test
LD_LIBRARY_PATH="$PWD/src${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  ./test/test.bin --gtest_filter='DomainMatch.*:Rule.*:Address.*:Cname.*:Group.*:DomainRule*.*:DomainSet.*:Geosite.*'
```

The standalone library includes ASan/UBSan, CLI, and differential tests; the integration script uses real local UDP DNS and HTTP servers to cover core rules without extensions, wildcards, priority, actions, concurrent reads, local edits, ETag, remote switches, and failure retention. `DomainMatch` tests hold old generations across concurrent publishes, verifying the 4-generation cap and generational consistency.

## WebUI Maintenance Entry and Statistics

When `geosite-db` is configured, the WebUI appends `geosite.dat*` to the end of the Geosite file dropdown:

- Switching to it shows the "Remote" tag and "Update" button on the right, and disables the text editor; binary sources do not enter the legacy text list edit/replace APIs.
- Clicking "Update" calls `POST /api/config/geosite/download?tag=geosite.dat*`, checking changes using `geosite-updater`'s diff algorithm (`mtime` / `crc32` / `md5`) and rebuilding/hot-reloading only when content changes; for URL sources, `force` only clears the ETag to force a re-download and does not bypass diffing.
- The `geosite_db` field in `GET /api/config/geosite/list` provides statistics:
  - Last updated time (`modified`, UTC timestamp of file mtime) and file size (`size`);
  - Original records / original groups (`total_rules` / `total_groups`): lightweight top-level protobuf group-boundary scan counting entries without decoding rule payloads;
  - Loaded records / loaded groups (`rule_count` / `group_count`): from the active selective runtime's `gs_rule_count()` / `gs_group_count()`;
  - Memory usage (`memory_rss`): process `VmRSS` from `/proc/self/status` — includes DNS cache and other modules, not memory exclusive to the database.

## Selective Category Loading

At startup and on every refresh, SmartDNS collects all active `geosite-db:tag[@attribute]` selectors across configured rules, splitting comma-separated multi-category rules into individual selectors before passing them to `gs_open_selected`. The library reads DAT protobuf boundaries and category names, decoding rules, compiling regexes, and building indexes only for referenced categories. When multiple groups reference the same category, only one copy of that category's rules is retained. Selectors with attribute filters currently keep the category's full rule set so attributes and combined queries remain accurate. The standalone inspector CLI and Web viewer continue to load the full database for browsing.

Filtering lowers resident rule memory and index-build overhead. Reading raw DAT bytes still incurs temporary memory roughly equal to the file size. Rules inside unreferenced categories are not individually validated, so if a DAT file is corrupted strictly inside an unreferenced category, loading may still succeed. Referenced categories, top-level protobuf boundaries, and category names remain validated. Use the standalone CLI's `check` command when you need full-file content verification.
