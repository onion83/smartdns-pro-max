# SmartDNS Pro Max

**[EN](ReadMe_en.md)**

**基于 [smartdns/smartdns](https://github.com/smartdns/smartdns)（原 pymumu/smartdns）的增强分支** — 在上游高速 DNS 分流解析之上，补齐 geosite 域名分流的完整管理闭环、全新的规则链诊断工具，以及可拖拽的 WebUI 仪表盘与数据库维护。

<p align="center"><img src="doc/smartdns-pro-max-logo-transparent.png" alt="SmartDNS Pro Max" width="480"></p>

SmartDNS 是运行在本地的 DNS 服务器：从多个上游并发查询，测速后把访问最快的 IP 返回给客户端；支持指定域名 IP 实现广告过滤，支持 DoT / DoH / DoQ / DoH3。本分支新增：

| 特性 | 说明 |
| --- | --- |
| **Geosite 域名分流** | `geosite-dat` 文本域名列表与 `geosite-db` 二进制分类数据库（基于 [libgeosite](https://github.com/onion83/geosite-inspector)），自动下载、变更检测、按需加载、热重载、WebUI 管理 |
| **规则链诊断** | `--check-domain-rule` CLI 与 WebUI 规则检查器，一眼看清域名命中哪条规则、走了哪台服务器 |
| **全新仪表盘** | 可拖拽网格布局；服务器组延时气泡图、应答结果分布、记录类型分布（对数刻度）、每小时查询对比昨日 |
| **数据库维护** | 设置库与查询日志库分离；在线备份、按保留天数清理、统计重算、VACUUM 压缩 |
| **配置在线编辑** | WebUI 直接编辑主配置与子配置，多文件切换，保存即时生效 |
| **稳定性增强** | 持续合并上游修复，并解决 fast_ping 竞态、geosite reload 崩溃等问题 |
| **新指令和规则** | `-soa-ttl` 自定义 SOA TTL ｜ 域名匹配规则：`/regexp:^test1/` ｜ `/keyword:test2/` |
| **Docker 多架构** | amd64 / arm64 双架构镜像开箱即用，内嵌示例配置与 WebUI |

---

## 快速体验（Docker）

镜像为 multi-arch manifest，自动匹配 amd64 / arm64：

```shell
docker run -d \
  --name smartdns-pro-max \
  --restart always \
  -p 53:53/udp \
  -p 6080:6080/tcp \
  -v smartdns-conf:/smartdns/conf \
  -v smartdns-db:/smartdns/db \
  -v smartdns-cache:/smartdns/cache \
  -v smartdns-geosite:/smartdns/geosite \
  ghcr.io/onion83/smartdns-pro-max:latest
```

1. 设备 DNS 指向运行 Docker 的主机 IP 即可解析；
2. 浏览器打开 `http://<主机IP>:6080` 进入 WebUI，默认 `admin` / `password`，**登录后立即改密码**；
3. 镜像内置 geosite 分流示例配置，首次启动自动下载订阅数据到 `smartdns-geosite` 卷；配置存在 `smartdns-conf` 卷中，升级重建不丢失（新示例配置不会覆盖卷中已有配置）；WebUI 静态文件 `/smartdns/www` 与插件 `/smartdns/smartdns_ui.so` 随镜像内置发布，不要挂载覆盖，否则升级后 WebUI 不会更新；
4. 其他标签：`latest-amd64` / `latest-arm64`（锁定架构）、`<YYMMDD>`（锁定版本）；端口被占用可自由映射，如 `-p 1053:53/udp`。

升级：`docker pull` 后用相同参数重建容器即可。

![Geosite 配置](doc/smartdns-pro-max_geosite-command.png)

---

## 二进制运行（Linux）

从 [Releases](https://github.com/onion83/smartdns-pro-max/releases) 下载最新 `Release-YYMMDD`：

- `smartdns-ui-linux-<arch>-<libc>-<YYYYMMDD>.tar.gz` — 含 `smartdns`、`smartdns_ui.so`、`www/`、示例配置
- `smartdns-linux-<arch>-<libc>-<YYYYMMDD>.tar.gz` — 仅 `smartdns`

`arch` 为 amd64 / arm64；`libc` 为 glibc（Debian / Ubuntu 等）或 musl（Alpine / OpenWrt 等），**按目标系统选择、不能混用**。包内已静态链入 OpenSSL / libcurl / zlib，仅依赖系统 libc 与 `libgcc_s`。

```shell
sudo tar -xzf smartdns-ui-linux-amd64-glibc-YYYYMMDD.tar.gz -C /
/smartdns/smartdns -f -R -c /smartdns/conf/smartdns.conf
```

示例配置使用 `/smartdns` 下的绝对路径，启动前按本机修改 `conf-file`、`data-dir`、`cache-file`、`smartdns-ui.www-root`、`plugin` 路径与 `geosite-updater -data-dir`。WebUI 在 `http://<主机IP>:6080`，默认 `admin` / `password`。

**从原版升级**：配置与目录布局与原版兼容，用发布包的 `smartdns` 二进制覆盖原文件即可，配置、数据、启动方式全部沿用；需要 WebUI 再补 `smartdns_ui.so` 与 `www/`。deb / apk 原生包 CI 尚未完成，可先用原版官方包安装再覆盖二进制。

---

## 特色功能

- **全新仪表盘**：概览页可拖拽网格，含服务器组延时气泡图、应答结果分布、域名组占比、记录类型分布（对数刻度开关）、每小时查询对比昨日。

![全新仪表盘](doc/smartdns-pro-max_new-dashboard.png)

- **数据库维护**：设置库与日志库分离（旧单库自动迁移，OpenWrt 可日志放 RAM），维护页支持在线备份、按保留天数清理、统计重算与 VACUUM。细节见 [ChangeLog](doc/ChangeLog.md)。

![数据库维护](doc/smartdns-pro-max_database-maintenance.png)

- **Geosite 分流**：文本列表通过 `geosite-dat` 引入本地或远程域名、`geosite-set` 多源组合；二进制分类数据库通过 `geosite-db` 加载 V2Ray 风格 `geosite.dat`，底层由独立项目 [libgeosite](https://github.com/onion83/geosite-inspector) 提供解码与分类匹配。`domain-rules /geosite-db:TAG[@ATTR]/` 只按活跃选择器按需加载分类，不把未使用分类灌进内存；`geosite-updater` 定时下载并以 ETag / mtime / crc32 / md5 检测变更，内容有变化才热更新，WebUI 的 `geosite.dat*` 入口可手动检查更新并查看原始/加载统计。语法见 [Geosite 配置说明](doc/geosite-config.md) 与 [GeoSite 数据库与核心域名选择器](doc/geosite-db.md)，设计背景见 [geosite-db 与域名匹配设计备忘](doc/geosite-db-design-memo.md)。

![Geosite 数据查看器](doc/smartdns-pro-max_geosite-data-viewer.png)

![Geosite 原生数据库](doc/smartdns-pro-max_geosite-data-rawdb.png)

- **配置在线编辑**：WebUI 多文件切换编辑。geosite 数据变更保存即时生效；其他指令修改仍需重启。

![在线配置编辑](doc/smartdns-pro-max_geosite-online-editor.png)

- **规则链诊断**：CLI 与 WebUI 共用同一条真实查询管线，展示命中的规则与动作、Cache 状态、服务器组、每台服务器的真实结果（状态码 / CNAME 链 / IP 列表），并把动作链渲染成有向图（DAG）：主路径按执行顺序推进，`ttl` / `ipset` / `nftset` 等 post 动作是旁支，多上游并发先分叉再汇入 `answer`。CLI 输出 ASCII 图并附 DOT，可交 Graphviz 渲染。

![规则检查器](doc/smartdns-pro-max_rule-inspect.png)

![WebUI 规则链 DAG](doc/smartdns-pro-max_rule-inspect-dag.png)

![CLI 规则链 DAG](doc/smartdns-pro-max_rule-inspect-dag-cli.png)

- **稳定性与上游同步**：持续合并上游修复（HTTP/2 / HTTP/3、TLS 握手限制、fast-ping、缓存与并发生命周期等），同步 OpenWrt / LuCI 单页整合。见 [设计意图与开发历史](doc/design-and-history.md)。

---

## 上游核心特性

继承自 [smartdns/smartdns](https://github.com/smartdns/smartdns)：多虚拟 DNS 服务器、多上游并发查询、返回最快 IP、多协议（UDP / TCP / DoT / DoH / DoQ / DoH3、socks5 / HTTP 代理）、20 万条域名后缀匹配 < 1ms、ipset / nftset 分流、按 MAC / IP 客户端控制、IPv4 / IPv6 双栈与 DNS64、多平台（树莓派、OpenWrt、华硕路由器、WSL）。完整配置文档见上游官网：https://smartdns.github.io/smartdns

<p align="center"><img src="doc/architecture.png" alt="Architecture" width="600"></p>

## 构建

本地编译 `make`（含 UI 插件 `make WITH_UI=1`，macOS 请用 Docker）。Docker 多架构构建、CI 自动构建见[构建指南](doc/build.md)；亦可用 `package/build-pkg.sh` 打 LuCI / Debian / OpenWrt / Optware 包。

## 文档

- [构建指南](doc/build.md)（[English](doc/build_en.md)）
- [Geosite 配置说明](doc/geosite-config.md)（[English](doc/geosite-config_en.md)）
- [GeoSite 数据库与核心域名选择器](doc/geosite-db.md)（[English](doc/geosite-db_en.md)）
- [geosite-db 与域名匹配设计备忘](doc/geosite-db-design-memo.md)
- [WebUI 安全配置保存与测试](doc/safe-config-updates.md)（[English](doc/safe-config-updates_en.md)）
- [配置路径解析说明](doc/config-paths.md)（[English](doc/config-paths_en.md)）
- [设计意图与开发历史](doc/design-and-history.md)（[English](doc/design-and-history_en.md)）
- [从分槽模型到 action 抽象](doc/inspect-pro-max-design.md)（[English](doc/inspect-pro-max-design_en.md)）
- [规则检查 DAG 模型](doc/smartdns-rule-inspect-dag.md)（[English](doc/smartdns-rule-inspect-dag_en.md)）
- [NexT 二期计划](doc/smartdns-next-design.md)（[English](doc/smartdns-next-design_en.md)）
- [变更记录](doc/ChangeLog.md)

## 致谢与开源声明

本项目基于上游 [smartdns/smartdns](https://github.com/smartdns/smartdns)（原 pymumu/smartdns）开发，感谢原作者 [@nickpeng](https://github.com/pymumu) 及所有上游贡献者。SmartDNS 基于 GPL V3 协议开源，本分支亦遵循同一准则。
