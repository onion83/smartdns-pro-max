# CODEBUDDY.md This file provides guidance to CodeBuddy when working with code in this repository.

## Build Commands

**C Core (Makefile):**
```bash
make -j$(nproc)                    # Build smartdns binary only
make WITH_UI=1 -j$(nproc)          # Build with Rust UI plugin
make clean                         # Clean build artifacts
make install DESTDIR=/path         # Install to destination
```

**Rust Plugin (plugin/smartdns-ui/):**
```bash
cd plugin/smartdns-ui
cargo build --release              # Build smartdns_ui.so (cdylib)
cargo test                         # Run Rust unit tests
```
Build system uses bindgen to generate FFI bindings from C headers. The plugin is a cdylib loaded by C via dlopen().

**Tests (test/):**
```bash
make -C test test                  # Build and run gtest suite
./test/test.bin --gtest_filter=*geosite*  # Run specific test pattern
```
Tests use gtest framework, link against libsmartdns-test.a built from src/.

**虚拟化环境**
```bash
orb start
```

**Docker (默认使用 arm64 原生镜像，macOS Apple Silicon 无需模拟):**
```bash
# Build base image ONCE (~5 min):
docker buildx build -f Dockerfile.builder-base --platform linux/arm64 \
  -t smartdns-builder-arm64-base .

# Build dynamic image (~2 min):
docker buildx build -f Dockerfile.builder --platform linux/arm64 \
  -t smartdns-dynamic-arm64 .

# Build release image (static, with examples/conf + WebUI baked in):
docker buildx build -f Dockerfile.release --platform linux/arm64 \
  -t smartdns-release-arm64 .
```
三份 Dockerfile 均双架构（amd64/arm64）：
- `Dockerfile.builder-base`：musl 工具链、Rust + bindgen、静态 OpenSSL/libcurl（/opt），每架构一次
- `Dockerfile.builder`：动态链接二进制 + UI 插件，运行层仅 ca-certificates/binutils/bind-tools
- `Dockerfile.release`：全静态发布镜像（~33MB），内嵌 `examples/conf` 示例配置（/smartdns/conf）、插件（/smartdns/smartdns_ui.so）与 WebUI 静态文件（/smartdns/www），运行层仅 ca-certificates + libgcc

**注意**:
- 每次 Docker 构建前建议删除 Rust 插件 target 目录避免缓存问题（`Dockerfile.release` 已内置此步骤）：
```bash
rm -rf plugin/smartdns-ui/target
```
- legacy builder（`DOCKER_BUILDKIT=0`）不会自动设置 TARGETARCH，必须显式传：
  `--build-arg TARGETARCH=amd64`（或 arm64）；buildx 按 `--platform` 自动注入
- release 镜像的 www 来自构建上下文的 `www-out/`（已 gitignore）：在 smartdns-webui 仓库
  `npm run build` 后 `rsync -a out/ /Users/onion/C/smartdns/www-out/` 再构建

**Docker Run**（仅用于动态开发镜像，发布镜像不要挂载 `/smartdns/www`）：
```bash
docker stop $(docker ps -q --filter ancestor=smartdns-dynamic-arm64) 2>/dev/null
docker rm -f smartdns-arm64-test 2>/dev/null

docker run -d --name smartdns-arm64-test --restart always \
    -v /Users/onion/C/smartdns/examples/conf:/smartdns/conf \
    -v /Users/onion/C/smartdns/data:/smartdns/geosite \
    -v /Users/onion/C/smartdns/www-out:/smartdns/www \
    -v smartdns-db:/smartdns/db \
    -v smartdns-cache:/smartdns/cache \
    -p 53:53/udp -p 53:53 -p 6080:6080 \
    smartdns-dynamic-arm64 smartdns -f -x -c /smartdns/conf/smartdns.conf
```

**x86_64 镜像**（仅在需要 x86 环境时使用）:
```bash
# Base: docker buildx build -f Dockerfile.builder-base --platform linux/amd64 -t smartdns-builder-amd64-base .
# Build: DOCKER_BUILDKIT=0 docker build -f Dockerfile.builder --build-arg TARGETARCH=amd64 --platform linux/amd64 -t smartdns-dynamic-amd64 .
```

## Architecture Overview

### C Core (src/, ~265 files, ~100K LOC)

**Major Subsystems:**
- `dns_server/` — DNS server core: UDP/TCP/DoT/DoH/DoQ/DoH3 listeners, request handling, caching
- `dns_client/` — Upstream DNS query client, speed measurement, parallel queries
- `dns_conf/` — Configuration parser (smartdns.conf), geosite/geodata loading, domain rules
- `fast_ping/` — ICMP/TCP ping for IP speed testing
- `dns_plugin.c` — Plugin loader using POSIX dlopen/dlsym

**Entry Point:** `src/smartdns.c` — main() parses CLI args, loads config, starts DNS server

**Plugin System (C side):**
- Plugins are C dynamic libraries (.so) loaded at runtime via dlopen()
- Must export 3 ABI symbols:
  - `dns_plugin_init(struct dns_plugin *)` — initialize plugin
  - `dns_plugin_exit(struct dns_plugin *)` — cleanup
  - `dns_plugin_api_version()` — returns `0x00000101`
- Register hooks via `struct smartdns_operations`:
  - `server_recv()` — intercept incoming DNS packets
  - `server_query_complete()` — called when query finishes
  - `server_log()` / `server_audit_log()` — receive log messages
- Plugin shares address space with main process — plugin crash crashes main process
- Monitor process (`_smartdns_run_monitor()`) forks and auto-restarts on crash

### Rust Plugin (plugin/smartdns-ui/)

**Purpose:** Provides HTTP REST API + SQLite database for WebUI on port 6080

**Structure:**
- `Cargo.toml` — cdylib crate, dependencies: hyper, tokio, rusqlite, serde_json, bindgen
- `build.rs` — runs bindgen to generate FFI bindings from `src/include/smartdns/*.h`
- `src/lib.rs` — plugin entry: ctor/dtor register `SmartdnsOperations` trait impl
- `src/smartdns.rs` — FFI wrappers for C functions (config, geosite, logging)
- `src/http_server_api.rs` — REST API handlers (~1800 lines)
- `src/file_ops.rs` — File I/O for config/geosite files
- `src/db/` — SQLite schema and queries for stats/logs

**FFI Pattern:**
```rust
// C function: int geosite_download_url_files_sync(void);
pub fn geosite_download_url_files_sync() -> Result<(), String> {
    unsafe {
        let ret = smartdns_c::geosite_download_url_files_sync();
        if ret == 0 { Ok(()) } else { Err("failed".to_string()) }
    }
}
```
Bindgen generates `smartdns_c` module from C headers. Rust wraps unsafe calls with Result types.

**HTTP API Endpoints (examples):**
- `GET /api/config` — Get main config file content
- `PUT /api/config` — Save config file
- `GET /api/config/geosite/list` — List geosite data sources
- `POST /api/config/geosite/download` — Force download remote geosite files
- `GET /api/stats` — Query statistics from SQLite

**Threading:** Plugin creates independent Tokio runtime inside cdylib. HTTP server runs on this runtime, not on C's threads.

### Frontend (smartdns-webui/)

**Tech Stack:** Next.js 16 (App Router) + React 19 + MUI 7 + TanStack Query + CodeMirror

**Key Files:**
- `next.config.mjs` — Dev mode rewrites `/api/*` → `http://127.0.0.1:6080/api/*`; Production uses `output: 'export'` for static SPA
- `src/lib/backend/server.ts` — API client class with typed fetch methods
- `src/components/dashboard/settings/` — Config editor panels (main config, geosite)

**Data Fetching Pattern:**
- TanStack Query's `useQuery` for declarative data fetching
- `useMutation` for save/download operations
- Query invalidation after mutations to refetch fresh data

**Development:**
```bash
cd smartdns-webui
npm run dev              # Dev server on :3000 with API proxy
npm run build            # Production build (static export)
npm run lint             # ESLint
```

### Geosite System

**C Side (src/dns_conf/geosite.c):**
- `geosite_dat_table` — Hash table of configured geosite data sources
- `geosite_download_url_files_sync()` — Download remote URLs with ETag caching
- `geosite_download_url_files_sync_force()` — Force download (clear ETags, bypass 304)
- `geosite_reload_rules()` — Reload domain rules from downloaded files
- `geosite_check_and_download()` — Periodic update check (5s tick, interval-gated via `last_check`; URL sources → async download + eventfd, local files → stat/hash detection + synchronous reload)
- `geosite_dat_mark_updated()` — Immediate reload entry point used by the WebUI save API (bypasses the interval gate, works even with `interval=0`)

**Hot-reload semantics:**
- `last_check` = interval gate timestamp; `last_update` = mtime/hash change-detection baseline (local files) or last-download time (URL sources) — never overwritten with wall-clock time
- Reload flushes the whole DNS cache (`dns_cache_flush()`) only when the file content actually changed
- WebUI saves take effect immediately; external file edits are detected within `interval` seconds; config-file changes (`geosite-dat`/`geosite-set`/`domain-rules` definitions) still require a restart

**Rust FFI:**
- `smartdns.rs` wraps C functions for download/reload
- `file_ops.rs` provides `get_geosite_file_metadata()` for file info (path, size, mtime)

**Frontend:**
- `geosite-config-panel.tsx` — Lists sources, editor with 3-line metadata header, Update button for remote sources

### Configuration

**Main Config (smartdns.conf):**
- Parsed by `dns_conf/conf.c` via `config_load()`
- Supports `conf-file` directive to include sub-configs
- Geosite: `geosite-dat <name> <path-or-url>` — path can be local file or URL

**Geodata Directory:** `/smartdns/geosite/` — stores downloaded geosite files, cache for remote URLs

### Memory Management Across FFI

**C → Rust:**
- C functions returning strings (e.g., `geosite_dat_list_to_json()`) malloc memory
- Rust receives `CString`, converts to `String`, then must free C memory:
  ```rust
  let c_str = smartdns_c::geosite_dat_list_to_json();
  let result = CString::from_raw(c_str).into_string()?;
  // CString destructor frees the C memory
  ```

**Rust → C:**
- Rust strings passed to C must be null-terminated: `CString::new(s)?.as_ptr()`
- C callbacks must not panic across FFI boundary — catch_unwind in Rust wrappers

### Testing Strategy

**Unit Tests (test/):**
- gtest framework, link against `libsmartdns-test.a` (C code compiled with -DTEST)
- Integration tests for geosite reload, updater, datadir

**Rust Tests:**
- Standard `cargo test` in plugin/smartdns-ui/
- Mock C functions via trait injection where possible

**Manual Testing:**
- Docker container with config file mounts
- Frontend dev server proxying to container's API port
- 根据修改的文件，确认是否需要重新编译 rust 插件，然后重新启动容器（如有运行实例可以自动kill掉），然后再访问前端页面，查看是否生效
- 不要试图在 macos 环境下编译，一定要使用 docker 环境（orb start）