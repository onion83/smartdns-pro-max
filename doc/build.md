# 构建指南

（[English](build_en.md)）

## Docker 镜像体系

三份 Dockerfile 均同时支持 `amd64` / `arm64`（`buildx` 按 `--platform` 自动选择架构；legacy builder 需显式传 `--build-arg TARGETARCH`）：

| Dockerfile | 用途 | 说明 |
| --- | --- | --- |
| `Dockerfile.builder-base` | 预置编译环境 | musl 工具链、Rust + bindgen、静态 OpenSSL / libcurl（/opt），每架构构建一次 |
| `Dockerfile.builder` | 开发/运行镜像 | 动态链接二进制 + UI 插件，可挂载调试 |
| `Dockerfile.release` | 发布镜像 | 全静态链接，内嵌 `examples/conf` 示例配置、WebUI 静态文件与预置 `geosite-db.dat`，单架构约 46MB |

## 构建步骤

```shell
# 1) 编译环境镜像（每架构构建一次，原生约 5 分钟；跨架构 QEMU 模拟约 18 分钟）
#    加 --load 确保镜像进入本地 docker images，供后续 FROM 使用
docker buildx build --load -f Dockerfile.builder-base --platform linux/amd64 -t smartdns-builder-amd64-base .
docker buildx build --load -f Dockerfile.builder-base --platform linux/arm64 -t smartdns-builder-arm64-base .

# 或者直接拉取 CI 预构建好的编译环境镜像（免装任何编译工具链，包可见性为 Public 时无需登录）：
docker pull ghcr.io/onion83/smartdns-pro-max-builder-base:amd64
docker tag  ghcr.io/onion83/smartdns-pro-max-builder-base:amd64 smartdns-builder-amd64-base
# arm64 同理（-builder-base:arm64 → smartdns-builder-arm64-base）
# CI 还发布了按源码哈希命名的不可变标签，如 :amd64-8b64f63cded4，便于固定复现

# 2) 运行镜像（约 2 分钟）
docker buildx build --load -f Dockerfile.builder --platform linux/amd64 -t smartdns-dynamic-amd64 .
docker buildx build --load -f Dockerfile.builder --platform linux/arm64 -t smartdns-dynamic-arm64 .

# 3) 发布镜像（全静态，内嵌示例配置、WebUI 与预置 geosite-db.dat）
docker buildx build --load -f Dockerfile.release --platform linux/amd64 -t smartdns-release-amd64 .
```

`Dockerfile.builder` 生成的开发镜像不含示例配置和 WebUI 静态文件，启动时需自行挂载配置并指定 `-c /smartdns/conf/smartdns.conf`（示例见根目录 `CODEBUDDY.md`）。

发布镜像的 WebUI 静态文件来自构建上下文的 `www-out/`（已 gitignore）：在
[smartdns-webui](https://github.com/onion83/smartdns-webui) 仓库 `npm run build` 后，
把 `out/` 同步到 smartdns 仓库根目录的 `www-out/` 再执行第 3 步。

## 运行发布镜像

```shell
docker run -d --name smartdns-pro-max --restart always \
  -p 53:53/udp -p 53:53 -p 6080:6080 \
  -v smartdns-conf:/smartdns/conf -v smartdns-db:/smartdns/db \
  -v smartdns-cache:/smartdns/cache -v smartdns-geosite:/smartdns/geosite \
  -v smartdns-www:/smartdns/www \
  smartdns-release-amd64
```

- 数据卷：`/smartdns/conf`（主配置 + 子配置，首次运行自动灌入示例）、
  `/smartdns/db`（插件数据库）、`/smartdns/cache`（DNS 缓存文件）、
  `/smartdns/geosite`（geosite 订阅缓存，镜像已预置 `geosite-db.dat` 供冷启动免下载）、
  `/smartdns/www`（WebUI 静态文件）；插件 `/smartdns/smartdns_ui.so` 由镜像内置
- 持久化与升级语义见主 README「快速体验」第 4 条

## 架构选择（TARGETARCH）

- `buildx`：`--platform linux/amd64` 或 `linux/arm64` 自动注入 `TARGETARCH`，无需额外参数
- legacy builder（`DOCKER_BUILDKIT=0`）：**不会**自动设置，必须显式传：
  ```shell
  docker build -f Dockerfile.release --build-arg TARGETARCH=amd64 --platform linux/amd64 -t smartdns-release-amd64 .
  ```
- 注意 `ARG TARGETARCH` 不能带默认值——实测带默认值时 buildx 的自动注入会失效
  （详见 `doc/design-and-history.md`）

## 本地编译

```shell
make                    # 仅 C 核心
make WITH_UI=1          # 含 Rust UI 插件（FFI 依赖 Linux 工具链，macOS 本地不可行，
                        # 请使用上面的 Docker 构建体系）
```

## 安装包

`package/build-pkg.sh` 支持 LuCI、Debian、OpenWrt 和 Optware 安装包。

## GitHub Actions 自动构建

手动触发 `build-packages.yml`（Actions → Build SmartDNS Pro Max → Run workflow）：

- 四个平台的 tar 包（plain / with-UI × glibc / musl × amd64 / arm64），发布到
  `Release-YYMMDD` 形式的 GitHub Release
- Docker 发布镜像（amd64/arm64 原生 runner 构建 + 容器冒烟测试），合并为 multi-arch
  manifest 推送到 `ghcr.io/<owner>/smartdns-pro-max`（`latest` / `<YYMMDD>` /
  `latest-amd64` / `latest-arm64`）
- 编译环境镜像自动发布为 `ghcr.io/<owner>/smartdns-pro-max-builder-base:<arch>`
- 可用 `publish_ghcr` 输入开关跳过镜像发布
