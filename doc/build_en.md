# Build Guide

（[中文](build.md)）

## Docker Image Set

All three Dockerfiles support both `amd64` / `arm64` (buildx selects the architecture automatically via `--platform`; the legacy builder requires an explicit `--build-arg TARGETARCH`):

| Dockerfile | Purpose | Notes |
| --- | --- | --- |
| `Dockerfile.builder-base` | Prebuilt build environment | musl toolchain, Rust + bindgen, static OpenSSL / libcurl (/opt); built once per architecture |
| `Dockerfile.builder` | Development/runtime image | dynamically linked binary + UI plugin, mount-friendly for debugging |
| `Dockerfile.release` | Release image | fully static, ships `examples/conf` sample configs, WebUI static files and pre-seeded `geosite-db.dat`, ~46MB per architecture |

## Build Steps

```shell
# 1) Build environment image (once per architecture, ~5 min native;
#    ~18 min under QEMU emulation for cross-architecture builds)
#    --load puts the image into local docker images so later FROM can find it
docker buildx build --load -f Dockerfile.builder-base --platform linux/amd64 -t smartdns-builder-amd64-base .
docker buildx build --load -f Dockerfile.builder-base --platform linux/arm64 -t smartdns-builder-arm64-base .

# Or simply pull the CI-prebuilt toolchain image (no compiler toolchain to
# install locally; no login needed when the package is Public):
docker pull ghcr.io/onion83/smartdns-pro-max-builder-base:amd64
docker tag  ghcr.io/onion83/smartdns-pro-max-builder-base:amd64 smartdns-builder-amd64-base
# same for arm64 (-builder-base:arm64 → smartdns-builder-arm64-base)
# CI also publishes immutable source-hash tags like :amd64-8b64f63cded4 for reproducible pins

# 2) Runtime image (~2 min)
docker buildx build --load -f Dockerfile.builder --platform linux/amd64 -t smartdns-dynamic-amd64 .
docker buildx build --load -f Dockerfile.builder --platform linux/arm64 -t smartdns-dynamic-arm64 .

# 3) Release image (fully static, with sample configs, WebUI and pre-seeded geosite-db.dat)
docker buildx build --load -f Dockerfile.release --platform linux/amd64 -t smartdns-release-amd64 .
```

The development image built by `Dockerfile.builder` ships no sample configs or WebUI
static files; mount your config and pass `-c /smartdns/conf/smartdns.conf` at runtime
(see `CODEBUDDY.md` for an example).

The release image's WebUI static files come from `www-out/` in the build context
(git-ignored): run `npm run build` in the
[smartdns-webui](https://github.com/onion83/smartdns-webui) repo, then sync `out/`
into `www-out/` at the smartdns repo root before step 3.

## Running the Release Image

```shell
docker run -d --name smartdns-pro-max --restart always \
  -p 53:53/udp -p 53:53 -p 6080:6080 \
  -v smartdns-conf:/smartdns/conf -v smartdns-db:/smartdns/db \
  -v smartdns-cache:/smartdns/cache -v smartdns-geosite:/smartdns/geosite \
  smartdns-release-amd64
```

- Volumes: `/smartdns/conf` (main + sub-configs, seeded with the sample configs on
  first run), `/smartdns/db` (plugin database), `/smartdns/cache` (DNS cache file),
  `/smartdns/geosite` (geosite subscription cache, pre-seeded with `geosite-db.dat`
  for cold start without downloading)
- Baked into the image (do not mount over them): `/smartdns/www` (WebUI static
  files) and `/smartdns/smartdns_ui.so` (UI plugin) — they update with the image
- Persistence and upgrade semantics: see "Quick Start" item 4 in the main README

## Architecture Selection (TARGETARCH)

- `buildx`: `--platform linux/amd64` or `linux/arm64` injects `TARGETARCH` automatically, no extra flags needed
- Legacy builder (`DOCKER_BUILDKIT=0`): **does not** set it automatically, pass it explicitly:
  ```shell
  docker build -f Dockerfile.release --build-arg TARGETARCH=amd64 --platform linux/amd64 -t smartdns-release-amd64 .
  ```
- Note: `ARG TARGETARCH` must be declared **without** a default value — with a default,
  buildx's automatic injection silently loses to the default (see `doc/design-and-history_en.md`)

## Local Build

```shell
make                    # C core only
make WITH_UI=1          # with the Rust UI plugin (FFI needs the Linux toolchain;
                        # not viable on macOS — use the Docker build system above)
```

## Packages

`package/build-pkg.sh` builds LuCI, Debian, OpenWrt, and Optware packages.

## GitHub Actions Automated Builds

Trigger `build-packages.yml` manually (Actions → Build SmartDNS Pro Max → Run workflow):

- Tarballs for four platforms (plain / with-UI × glibc / musl × amd64 / arm64), published
  to a `Release-YYMMDD` GitHub Release
- Docker release image (built natively per architecture + container smoke test), merged
  into a multi-arch manifest pushed to `ghcr.io/<owner>/smartdns-pro-max` (`latest` /
  `<YYMMDD>` / `latest-amd64` / `latest-arm64`)
- The build environment image is published as `ghcr.io/<owner>/smartdns-pro-max-builder-base:<arch>`
- Publishing can be skipped with the `publish_ghcr` input
