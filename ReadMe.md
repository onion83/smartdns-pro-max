# SmartDNS Pro Max

**[EN](ReadMe_en.md)**

**基于 [pymumu/smartdns](https://github.com/pymumu/smartdns) 的增强分支** — 在上游高速 DNS 分流解析能力之上，补齐 geosite 域名分流的完整管理闭环，提供全新的规则链诊断工具，并带来可拖拽的 WebUI 仪表盘与数据库维护能力。

<p align="center"><img src="doc/smartdns-pro-max-logo-transparent.png" alt="SmartDNS Pro Max" width="480"></p>

SmartDNS 是一个运行在本地的 DNS 服务器，接受本地客户端的 DNS 查询请求，从多个上游 DNS 服务器获取结果，并将访问速度最快的 IP 返回给客户端。同时支持指定特定域名 IP 地址实现广告过滤，支持 DOT / DOH / DOQ / DOH3 保护隐私。

本分支在此之上新增的核心能力：

| 特性 | 说明 |
| --- | --- |
| **全新仪表盘** | 可拖拽网格布局，新增服务器组延时气泡图、应答结果分布堆叠柱图、记录类型分布柱图等图表 |
| **数据库维护** | 设置库与查询日志库分离，支持在线备份、按保留天数清理旧记录、统计重算与 VACUUM 压缩 |
| **Geosite 域名分流** | 完整支持 `geosite-dat` 域名列表：自动下载、变更检测、热重载、WebUI 管理 |
| **规则链诊断** | 独创 `--check-domain-rule` CLI 与 WebUI 规则检查器，一眼看清域名命中哪条规则、走了哪台服务器 |
| **配置在线编辑** | WebUI 直接编辑主配置与子配置文件，支持多文件切换，保存即时生效 |
| **稳定性增强** | 持续合并上游修复，并解决 TCP ping use-after-free、fast_ping 竞态、geosite reload 崩溃等问题 |
| **Docker 多架构** | 双架构发布镜像开箱即用（内嵌示例配置与 WebUI），详见[构建指南](doc/build.md) |

---

## 快速体验（Docker）

镜像为 multi-arch manifest，`docker pull` 会自动匹配 amd64 / arm64，无需手动选架构：

```shell
docker run -d \
  --name smartdns-pro-max \
  --restart on-failure \
  -p 53:53/udp \
  -p 6080:6080/tcp \
  -v smartdns-data:/smartdns/data \
  -v smartdns-db:/smartdns/db \
  -v smartdns-conf:/etc/smartdns \
  ghcr.io/onion83/smartdns-pro-max:latest
```

1. 将设备（电脑 / 手机 / 路由器）的 DNS 服务器指向运行 Docker 的主机 IP，即可开始解析；
2. 浏览器打开 `http://<主机IP>:6080` 进入 WebUI。默认账号 `admin` / 密码 `password`，
   **登录后请立即在「设置 → 修改密码」中更改**（也可用 `smartdns-ui.user` /
   `smartdns-ui.password` 配置项自定义）；
3. 镜像已内置 geosite 分流示例配置（`examples/conf`），首次启动会自动下载订阅数据到
   `/smartdns/data` 卷；WebUI 静态文件已打包在镜像内，无需单独部署；
4. **配置持久化**：`/etc/smartdns` 也是卷——首次运行自动灌入示例配置，之后在 WebUI
   中编辑保存的配置都存在 `smartdns-conf` 卷里，升级 / 重建容器不会丢失。注意镜像
   升级带来的新示例配置不会覆盖卷中已有的配置，需要时可自行对比取用；
5. 其他标签：`latest-amd64` / `latest-arm64`（锁定架构的最新版）、`<YYMMDD>`
   （按日期锁定版本）；主机端口被占用时可自由映射，如 `-p 1053:53/udp -p 16080:6080`。

![Geosite 配置](doc/smartdns-pro-max_geosite-command.png)

---

## 特色功能

- **可拖拽仪表盘与新图表**：概览页改为响应式网格布局（`react-grid-layout`），拖动卡片标题栏即可调整位置，桌面 / 平板双列、小屏自动单列；布局保存在浏览器 `localStorage` 中，页面底部提供重置布局按钮。除指标卡片、每小时查询次数（新增对比昨日）、每日查询次数、Top 客户端 / 域名外，还新增：
  - **服务器组查询延时气泡图**：纵轴为平均延迟、气泡大小表示查询量，可按服务器组筛选查看；
  - **应答结果分布堆叠柱图**：按小时堆叠展示 NOERROR / SERVFAIL / NXDOMAIN / Blocked 等应答码，动态配色保证互不重复；
  - **域名组占比饼图** 与 **记录类型分布柱状图**：记录类型数量使用 K/M 紧凑刻度，横轴标签不再倾斜遮挡；
  - 坐标轴留白、图例样式与图例尺寸同步优化，暗色模式下更清晰。

![全新仪表盘](doc/smartdns-pro-max_new-dashboard.png)

- **数据库维护**：设置 / 统计主库 `smartdns.db` 与查询日志库 `smartdns-log.db` 分离，旧版单库启动时自动拆分迁移；OpenWrt 场景下设置可存 flash、查询日志可放入内存。WebUI 侧栏「数据库维护」页面集中展示数据库路径、记录数与占用大小，并支持：
  - **在线备份**：生成 `backup-YYYYMMDDHHMM.db`（同目录临时文件原子改名），可查看备份列表并删除旧备份；页面同时给出恢复数据库的手动操作步骤（自动恢复尚未实现）；
  - **清理旧记录**：按 7 / 14 / 21 天保留期清理过期日志；
  - **重算统计**：扫描当前查询记录重建小时 / 日统计与 Top 列表，并同步累计计数；
  - **压缩数据库**：执行 `VACUUM` 回收已删除记录占用的磁盘空间，并显示压缩前后大小与释放量；
  - 所有维护操作均带确认弹窗与结果反馈；后端对数据库目录、备份文件名白名单与符号链接做了校验。

![数据库维护](doc/smartdns-pro-max_database-maintenance.png)

- **Geosite 域名分流**：通过 `geosite-dat` 引入本地 list 或远程 URL 域名列表，以 `geosite-set` 进行多源数据组合，配合 `domain-rules` 执行不同的规则。`geosite-updater` 定时自动下载并基于 ETag / mtime / crc32 / md5 检测变更，内容有变化则热重载即时生效；WebUI 可视化管理每个数据源。每条 `geosite-dat` 可独立配置拉取时间，适应不同列表的频率。完整语法见 [Geosite 配置说明](doc/geosite-config.md)

![Geosite 数据查看器](doc/smartdns-pro-max_geosite-data-viewer.png)

- **配置在线编辑**：WebUI 中多配置文件切换编辑，保存即时生效。**仅限于 geosite 的数据内容变更**，如果涉及到其他指令和配置修改，仍需重启。

![在线配置编辑](doc/smartdns-pro-max_geosite-online-editor.png)

- **规则链诊断**：`--check-domain-rule` CLI 与 WebUI 规则检查器，展示命中的规则与动作、Cache 状态、服务器组、每台服务器的真实查询结果（状态码 / CNAME 链 / IP 列表），以及终端图 / DOT 形式的动作链；CLI 与 WebUI 共用同一条真实查询管线，支持 UDP / TCP / TLS / HTTPS / QUIC / HTTP3 上游，结果随 `response-mode`、`--clear-cache`、`--query-all-servers` 等配置与检查参数变化

![规则检查器](doc/smartdns-pro-max_rule-inspect.png)

规则链在执行时会被渲染成一张**有向图（DAG）**：主路径（匹配 → `nameserver` 选路 → 上游 `server` → `answer`）按执行顺序推进；`ttl` / `ipset` / `nftset` 等 post 动作是 `answer` 之后的旁支（虚线 `side effect`）；多上游并发的应答先分叉再汇入同一个 `answer`，`cname` 子请求则另起一张子图。WebUI 规则检查器与 CLI 共用同一份图模型，两侧呈现一致。

WebUI 规则检查器 —— 图形化 DAG，下方并列同一查询的图例化 Trace 事件：

![WebUI 规则链 DAG](doc/smartdns-pro-max_rule-inspect-dag.png)

CLI `--check-domain-rule` —— 同一张图的终端 ASCII 版本，末尾附有 DOT 输出，可直接交给 Graphviz 渲染：

![CLI 规则链 DAG](doc/smartdns-pro-max_rule-inspect-dag-cli.png)

- **稳定性增强与上游同步**：持续合并上游修复（HTTP/2 / HTTP/3、TLS 握手限制、fast-ping、缓存与并发生命周期、规则解析、EDNS keepalive 等），并修复多处崩溃与竞态问题（TCP ping UAF、fast_ping 竞态、geosite reload argv 重排等）；同步 OpenWrt / LuCI 单页整合，WebUI 设置存 flash、查询日志放 RAM，系统备份可携带并恢复 WebUI 设置。详情见[设计意图与开发历史](doc/design-and-history.md)与 [ChangeLog](doc/ChangeLog.md)

---

## 二进制运行（Linux）

从 [GitHub Releases](https://github.com/onion83/smartdns-pro-max/releases) 下载最新 `Release-YYMMDD` 中的 tar 包：

- `smartdns-ui-linux-<arch>-<libc>-<YYYYMMDD>.tar.gz` — 含 `smartdns`、`smartdns_ui.so`、`www/`、`conf/`（示例配置）
- `smartdns-linux-<arch>-<libc>-<YYYYMMDD>.tar.gz` — 仅 `smartdns`

`arch` 为 `amd64` / `arm64`；`libc` 为 `glibc`（Debian / Ubuntu / CentOS 等）或 `musl`（Alpine / OpenWrt 等）。**按目标系统 libc 选择，两者不能混用**——包内已静态链入 OpenSSL / libcurl / zlib，仅依赖系统 libc 与 `libgcc_s`。

```shell
tar -xzf smartdns-ui-linux-amd64-glibc-YYYYMMDD.tar.gz
cd smartdns
./smartdns -f -c conf/smartdns.conf
```

`conf/smartdns.conf`（即 `examples/conf/smartdns.conf`）默认是 Docker 路径，**启动前按本机实际情况修改**：

- `data-dir`、`cache-file`：改为可写的目录 / 文件（如 `/var/lib/smartdns`、`/var/lib/smartdns/smartdns.cache`），相对路径以 `conf/` 为基准；
- `smartdns-ui.www-root`：指向解压出的 `www` 目录（如 `../www` 或绝对路径）；
- `plugin smartdns_ui.so`：仅按系统插件目录和 `conf/` 查找，必须改为实际路径（如 `../smartdns_ui.so` 或 `/opt/smartdns/smartdns_ui.so`）；
- `conf/geosite.conf` 中 `geosite-updater -data-dir`：改为可写的绝对路径目录。

WebUI 监听 `http://<主机IP>:6080`，默认 `admin` / `password`。

---

## 升级与安装方式

本分支与原版 [pymumu/smartdns](https://github.com/pymumu/smartdns) 的配置和目录布局兼容。

### 从原版升级（覆盖二进制）

如果你已按原版方式安装，只需**用发布包中的 `smartdns` 二进制文件直接覆盖原文件**（通常为 `/usr/sbin/smartdns`）：原有配置、数据和启动方式全部沿用，无需任何迁移。需要 WebUI 时，再把 `smartdns_ui.so` 与 `www/` 放到本机，按上一节说明设置 `plugin`、`smartdns-ui.www-root` 等路径后重启即可。

### Docker 升级

配置与订阅数据都保存在卷中，升级镜像不会丢失。拉取最新镜像后，用首次启动时的相同参数重建容器即可：

```shell
docker pull ghcr.io/onion83/smartdns-pro-max:latest
docker stop smartdns-pro-max && docker rm smartdns-pro-max
# 用上面「快速体验」中相同的 docker run 命令重新创建容器
```

需要锁定版本时把 `latest` 换成对应的 `<YYMMDD>` 标签。新镜像中的示例配置不会覆盖卷中已有配置，如需取用请自行对比。

### 软件包安装（deb / apk）

`deb` / `apk` 等原生软件包的 CI/CD 流程尚未完成，稍后放出。在此之前，可先用**原版官方安装包**完成安装，再用本分支的二进制文件覆盖即可（需要 WebUI 时同样补上插件文件）。

## 上游核心特性

以下能力继承自上游 [pymumu/smartdns](https://github.com/pymumu/smartdns)：

- **多虚拟 DNS 服务器**：不同端口、规则、客户端独立控制
- **多上游并发查询**：单点故障不影响解析
- **返回最快 IP**：从解析结果中测速并返回访问最快的地址
- **多协议**：UDP / TCP / DOT / DOH / DOQ / DOH3，非 53 端口，socks5 / HTTP 代理
- **域名高性能后缀匹配**：20 万条记录过滤 < 1ms
- **域名分流**：不同域名走不同上游，支持 ipset / nftset（本分支增强为每个域名多个目标）
- **客户端独立控制**：基于 MAC / IP 的家长控制
- **IPv4 / IPv6 双栈**、**DNS64**
- **多平台**：树莓派、OpenWrt、华硕路由器、WSL

## 原始架构图

<p align="center"><img src="doc/architecture.png" alt="Architecture" width="600"></p>

1. SmartDNS 接收本地网络设备（PC、手机）的 DNS 查询请求；
2. 将查询请求发送到多个上游 DNS 服务器（含 geosite 分流选路）；
3. 上游返回 IP 列表后，SmartDNS 检测本地访问速度最快的服务器 IP；
4. 将最快 IP 返回给本地客户端。

## 构建

**本地编译**：`make`（含 UI 插件用 `make WITH_UI=1`；FFI 依赖 Linux 工具链，macOS 请用 Docker）

**Docker 构建**（推荐，多架构）：

```shell
# 编译环境镜像可直接拉取 CI 预构建版本（免装任何编译工具链）：
docker pull ghcr.io/onion83/smartdns-pro-max-builder-base:amd64
docker tag  ghcr.io/onion83/smartdns-pro-max-builder-base:amd64 smartdns-builder-amd64-base

# 发布镜像（全静态，内嵌示例配置与 WebUI）：
docker buildx build -f Dockerfile.release --platform linux/amd64 -t smartdns-release-amd64 .
```

完整的三步构建流程、Dockerfile 说明与 GitHub Actions 自动构建见[构建指南](doc/build.md)。

SmartDNS 同样提供编译脚本（`package/build-pkg.sh`），支持 LuCI、Debian、OpenWrt 和 Optware 安装包。

## 文档

- [快速体验](#快速体验docker) — 一条命令跑起来
- [构建指南](doc/build.md)（[English](doc/build_en.md)） — Docker 镜像体系、构建步骤、CI 自动构建
- [设计意图与开发历史](doc/design-and-history.md)（[English](doc/design-and-history_en.md)） — 设计目标、架构分层、主要历史修改与踩坑记录
- [Geosite 配置说明](doc/geosite-config.md)（[English](doc/geosite-config_en.md)） — `geosite-updater` / `geosite-dat` / `geosite-set` / `domain-rules` 完整语法指令与参数说明
- [配置路径解析说明](doc/config-paths.md)（[English](doc/config-paths_en.md)） — 各配置项与命令行参数的路径解析基准、默认值；部署建议统一使用绝对路径
- [从分槽模型到 action 抽象](doc/inspect-pro-max-design.md)（[English](doc/inspect-pro-max-design_en.md)） — 18 个规则槽位的由来与局限、action 抽象的必要性，以及一期 trace 的实现附记
- [规则检查 DAG 模型](doc/smartdns-rule-inspect-dag.md)（[English](doc/smartdns-rule-inspect-dag_en.md)） — 16 个 action 的语义、执行时序、依赖矩阵、事件契约与验收矩阵
- [NexT 二期计划](doc/smartdns-next-design.md)（[English](doc/smartdns-next-design_en.md)） — 解析 / 匹配 / 动作三引擎：规则编译成执行计划、全正则匹配、geosite 编译期展开
- [变更记录](doc/ChangeLog.md) — 按日期的开发变更、修复与踩坑记录

## 上游使用文档

完整配置文档请参考上游官网：[https://pymumu.github.io/smartdns](https://pymumu.github.io/smartdns)

## 致谢与捐赠

本项目基于上游 [pymumu/smartdns](https://github.com/pymumu/smartdns) 开发，感谢原作者 [@nickpeng](https://github.com/pymumu) 及所有上游贡献者的工作。

## 开源声明

SmartDNS 基于 GPL V3 协议开源，本分支亦遵循同一准则。
