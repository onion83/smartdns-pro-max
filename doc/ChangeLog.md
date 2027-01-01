# ChangeLog

> SmartDNS Pro Max（`main` 分支）变更记录。按日期倒序排列。

## 2027-01-02：上游合并、登录态稳定性修复、打包扩展与 WebUI 改进

- **合并上游**（`8cc92173`、`72acadb`）：
  - 后端合入 `smartdns/smartdns` 至 `dba9b1e9`（含 DoQ/DNS 数据包边界检查、`getopt` 状态重置、`qpack` 头格式化、ALPN 支持、`server -set-mark` 十六进制/八进制支持及 OpenWrt 订阅脚本整合）。
  - 前端同步 `smartdns/smartdns-webui` 至 `6760546`，保留 Pro Max 定制树。
- **WebUI 登录态与插件优化**：
  - 修复服务重启后默认密码哈希重新随机加盐导致会话失效的问题，密码读取优先级调整为「配置文件 → 数据库 → 持久化默认哈希」。
  - 默认 JWT 会话有效期调整为 3 天（`259200s`）。
  - `smartdns-ui` 默认 release profile 启用 `lto`、`opt-level = "z"`、`strip` 与 `codegen-units = 1`。
  - 静态 OpenSSL 与 libcurl 构建脚本新增协议与算法裁剪选项。
- **OpenWrt / LuCI 与多格式打包**：
  - LuCI 新增 `ui_data_dir` 数据目录配置与中文翻译，补齐 `luci-base` 依赖；OpenWrt 默认 `custom.conf` 引入 `dns-upstream.conf` 与 `geosite-db.conf`。
  - `build-packages.yml` 新增 `.deb`（含 systemd unit、`conffiles` 与 `root` 属主打包）、OpenWrt `.ipk` / `.apk` 及 `luci-app-smartdns` 独立打包步骤。
  - 修复安装脚本变量拼写与运行目录预建逻辑。
- **WebUI 交互改进**（`smartdns-webui` 同步更新）：
  - GeoSite 数据库信息栏支持指标变动彩虹渐变动画（3.6s）与右上角增量角标（9s 淡入淡出）。
  - 缓存域名弹窗支持「剩余时间（TTL）」排序、「类型」与「域名（按根域名分组）」前端过滤（桌面端与窄屏均可用），支持搜索关键字联动计数与一键重置全部条件。
  - 数据库维护弹窗的恢复命令框右上角新增复制按钮（兼容 HTTP 与弹窗焦点场景）。

## 2026-12-28：主分支切换、上游合并与功能改进

- **主分支与 CI**：两仓默认分支统一为 `main`；GitHub Actions 调整为仅手动触发，`dependabot.yml` 停用自动更新 PR。
- **合并上游**（`9fb8beb1`）：
  - 新增 Prometheus 指标接口 `GET /api/stats/prometheus`（需登录鉴权）。
  - 优化测速逻辑，保留实测最优延迟。
  - 改进 OpenWrt 启动脚本下载代理作用域隔离。
- **连接管理与配置解析**（`4b0c5303`）：
  - 优化 TLS / HTTP/2 / QUIC / TCP 连接生命周期与并发处理（含连接拆除时的生命周期代号更新与待发队列保护）。
  - 完善文本 GeoSite 热重载的缓存一致性。
  - 完善 `--group` / `-g` 附着参数及空引号参数解析。
- **CI 与编译基础镜像**（`ca4b7fe7`、`4991a0bb`）：
  - 新增手动触发的双架构 `builder-base.yml` 工作流（默认强制刷新基础镜像并校验 `geosite.h` 与许可证一致性）。
  - 发布与基础镜像工作流升级 `docker/login-action` 至 `v4`（Node 24）。
- **缓存管理与 WebUI**（`smartdns-webui` 同步更新）：
  - `/api/cache/domains` 新增缓存记录值字段（`dns_cache_foreach_with_value()`），覆盖常见 IP、非 IP rdata 与负缓存状态。
  - 缓存域名弹窗支持点击查看详情（含记录类型、TTL、可选中记录值）与桌面端悬停预览，并支持直达「规则检查器」自动查询（窄屏与自动查询时不弹出软键盘）；优化窄屏列宽比例与单行精简分页。
  - 仪表盘服务器组图例与图表配色改为与顶部 6 张实时指标卡同源顺排的全局防撞色方案。
  - 为 `POST /api/auth/login` 及其他 API 请求体增加大小限制（超限返回 `413`）。
  - 补充 `browserslist`（含 `ios_saf 15`）并调整相关数组排序写法，提升 iOS 15 兼容性。

## 2026-12-27：合并上游 master、并发与热更新改进及 WebUI 维护

- **上游合并与地址迁移**（`f498542d`、`9b2f5e07`）：合入 [smartdns/smartdns](https://github.com/smartdns/smartdns) 至 `731f3c1e`（含默认关闭的 DHCP 插件 `6b446c10`）；两仓上游地址与文档链接迁移至 `smartdns` 组织，保留原作者署名。
- **核心与规则匹配**：优化上游连接回收、接口监听与周期任务调度；改进 CNAME 规则跟踪、透传检查与响应缓存处理；优化规则诊断快照与域名规则热重载隔离（沿用 `4da709ae`）。
- **Geosite 更新与统计**：完善同步更新协调、变更检测与统计输出，限制并发运行时数量。
- **插件与 HTTP API**：统一相关接口的登录校验与请求体大小限制，`PUT /api/config/geosite/file` 支持可选 `allow_empty` 参数，优化回调容错处理。
- **WebUI**（`dea62e4`）：完善数据库备份分组展示、删除确认与恢复命令流程；更新首页与页脚链接指向。
- **构建脚本**：`Makefile` 插件构建任一步失败即退出，同步更新 Geosite 集成测试配置。

## 2026-12-26：libgeosite 性能优化与前端工具链升级

- **libgeosite 性能优化**（`c6a6913`）：升级 [geosite-inspector](https://github.com/onion83/geosite-inspector) 固定版本，减少正则匹配与热重载开销，热重载保留分类过滤规则，并增加正则匹配资源上限。
- **WebUI 前端工具链**：升级 Next.js 16、React 19、MUI 9、Vitest 5、ESLint 10；类型检查切换为 `tsrs`，清理过时路径与冗余代码。
- **文档**：同步更新中英文 README、配置路径、设计沿革、Geosite 与配置更新说明文档。

## 2026-12-25：Docker 镜像统一与稳定性改进

- **Docker 与 CI**（`ef743493`、`71eea83e`、`754be045`、`c0642dfc`、`1264178d`）：统一三份 Dockerfile 与示例配置的 `/smartdns` 目录布局，运行基础镜像升级为 Alpine 3.25，发布镜像预置 `geosite-db.dat`；按源码哈希命名 `builder-base` 缓存，`/smartdns/www` 内嵌于镜像；补充 [构建指南](build.md)。
- **核心与上游同步**（`6dc4e6e7`、`9d9d8db3`、`2cbdeab3`、`2f3a4372`）：完善进程监控重启与请求生命周期处理；合并上游多跳 CNAME 循环检测（返回 `SERVFAIL`）与 HTTP/2 相关改进。

## 2026-12-24：geosite-db 二进制数据库与 WebUI 维护

- **二进制分类数据库**（`8e72a49d`、`467eefb0`、`26fabed0`、`2e57fa34`、`de8b7703`）：集成 [libgeosite](https://github.com/onion83/geosite-inspector)，支持 `geosite-db` 按需分类加载与静态链接；支持 `tag`、`tag@attribute` 及多分类组合，明确 `geosite-db`、`keyword:`、`regexp:` 与原生域名规则的优先级，并与旧版文本列表兼容。
- **热更新与统计**：支持基于内容差异的热更新与原子切换，提供数据库原始/加载记录数、分组数、文件大小及内存占用统计；补充 `examples/conf/geosite-db.conf` 与 `geosite-list.conf`。
- **插件与 WebUI**：扩展 `GET /api/config/geosite/list` 返回 `geosite_db` 信息，支持 `POST /api/config/geosite/download?tag=geosite.dat*` 触发更新；WebUI 新增 `geosite.dat*` 入口、信息展示、多语言文案与编辑器 `geosite-db` 语法高亮。
- **文档**：更新 [Geosite 配置说明](geosite-config.md)、[GeoSite 数据库与核心域名选择器](geosite-db.md) 及中英文 README。

## 2026-12-22：Geosite 更新流程与 WebUI 交互改进

- **后端与插件**（`d25b2b59`、`81d58ffb`、`70fc9052`）：引入严格的 Geosite 解析与原子候选发布流程，完善数据库备份完整性校验；配置文件保存采用目录边界检查、候选校验与原子替换；优化规则重放逻辑与手动保存错误处理，输出结构化错误阶段信息。
- **WebUI**（`f11d287`、`8f8b801`）：完善轮询取消与超时处理；新增重启倒计时跳转、缓存域名搜索与重置、按钮点击动效；简化 Geosite 保存交互并改进错误提示；同步 en / zh-CN / de-DE 翻译。

## 2026-12-20：SOA TTL 可配置与缓存域名管理

- **后端**（`683402f2`）：新增全局 `soa-ttl` 与域名规则 `-soa-ttl` 选项（规则优先于全局），自动对齐 SOA `minimum` 字段，规则检查输出补充 `soa_ttl` / `soa_minimum`；新增 `DELETE /api/cache/domains` 支持单条与批量删除缓存记录。
- **插件**（`1b378115`）：新增 `POST /api/database/check` 完整性检查接口；备份改为同时导出日志库与设置库，完善 `/api/database/info` 返回字段与备份流程稳定性。
- **WebUI**：缓存域名弹窗支持记录类型名称展示、搜索、复制、单条与批量删除，优化窄屏布局与状态重置；优化侧栏选中态、仪表盘拖拽持久化与重置布局、重启确认弹窗与顶部栏自适应；规则检查页新增 SOA TTL 卡片；补齐英文、中文与德文语言包。
- **构建与依赖**（`06a4f5ee`、`6b8e6221`、`e2cc5379`）：OpenSSL 升级至 4.1.1、curl 升级至 8.24.0，精简 README。

## 2026-12-18：合并上游 master、数据库拆分与仪表盘图表

- **合并上游**（`deb4840d`）：合入 55 个提交，涵盖 HTTP/2/HTTP/3/HPACK、EDNS TCP_KEEPALIVE、SVCB/HTTPS、mDNS、TLS 限流、fast-ping、nftset、OpenWrt/LuCI 单页整合与隔离网络测试脚本。
- **插件**：拆分为主库 `smartdns.db` 与查询日志库 `smartdns-log.db` 并支持自动迁移；新增服务器组/记录类型/延时/应答码统计接口，以及数据库信息、备份、清理、VACUUM 与重算接口；完善目录与备份文件名校验。
- **WebUI**：引入可拖拽仪表盘网格，新增服务器组延时、应答分布、记录类型分布、服务器组占比图表及昨日对比；新增数据库维护页面与页脚署名链接。

## 2026-12-17：规则解析与文档修正

- 修正 `geosite-set:` 引用 flag 类规则（如 `address #`、`#4`、`#6`、`--no-cache`）的解析问题。
- 修正 Geosite 配置文档中的后缀包含匹配示例写法（`+.example.com`）。
- 合并上游修复分支 `merge/upstream-fixes-20261217`，改进 DoH 数据包拷贝与 fast-ping 事件校验。

## 2026-12-16：安装文档、配置路径说明与上游合并

- **文档**：中英文 README 新增 Linux 二进制运行与升级/安装说明；新增配置路径说明文档 `doc/config-paths{,_en}.md` 及示例注释。
- **合并上游**：合入 DNS/SVCB/HTTPS 解码校验、HTTP/2 与 HPACK 限流保护、TLS session cache 及插件 rustls 兼容性更新。
- **WebUI**：优化规则检查器与 Geosite 维护页窄屏布局；支持点击远程/本地标签复制原始地址并更新多语言提示。

## 2026-12-10：设计文档英译与首页调整

- 补齐设计文档英文版，新增规则链 DAG 截图，调整 README 特性排序与中英文互链。

## 2026-12-09：规则检查器统一真实查询管线与追踪 DAG

- `--check-domain-rule` 与 WebUI 统一复用 `dns_server_trace_domain()` 真实查询管线，覆盖 UDP/TCP/TLS/HTTPS/QUIC/HTTP3 上游协议，合并 `--trace-domain-rule` 入口。
- 新增追踪 DAG 有向图展示，完善并发分叉、节点标注、SOA 命名、缓存命中及超时展示。
- 改进追踪查询退出稳定性并补充调度分析文档。

## 2026-12-05：追踪查询能力补齐

- 恢复追踪查询的逐服务器结果、非 IP 记录 rdata 及缓存命中状态，支持 `clear_cache` / `query_all_servers`，检查模式不再绑定监听端口。

## 2026-12-03：GHCR 包名迁移与 Docker 构建体系整合

- **镜像与包名**：GHCR 发布路径统一为 `ghcr.io/onion83/smartdns-pro-max`，CI 接入预构建 `builder-base` 镜像缓存；`/etc/smartdns` 加入持久化卷，缓存文件移至持久化目录；拆分完整构建流程至 `doc/build{,_en}.md`。
- **多架构 Dockerfile 整合**：合并为 `Dockerfile.builder-base`、`Dockerfile.builder`、`Dockerfile.release` 三份双架构文件，修复 `TARGETARCH` 注入问题。
- **发布镜像与示例配置**：全静态发布镜像精简运行层并内置 WebUI 与 `examples/conf` 示例配置；CI 新增自动构建并发布 multi-arch GHCR 镜像。

## 2026-12-02：geosite 热重载改进与保存即生效

- **热重载与下载**：完善检查模式与 URL 源的缓存就绪判断及域名快照，改进下载失败后的自动重试策略；分离变更检测基准与轮询门控，内容实际变化时刷新 DNS 缓存并修正日志文案。
- **保存即生效**：新增 `geosite_dat_mark_updated()`，WebUI 保存后立即触发规则重载，不再受 `interval` 门控限制。
- **构建**：`builder-base` 镜像补齐静态链接所需的 `zstd-static` 与 `brotli-static`。

## 2026-11-26：域名规则检查器升级

- **记录类型与交互**：支持 A / AAAA / CNAME / NS / MX / SRV / TXT / SOA / PTR / HTTPS 记录查询（含 HTTPS SvcParams 解析）；新增「查询所有服务器」与「清除缓存重查」选项。
- **可靠性改进**：修正缓存测速值有符号范围、检查模式缓存保护、wire 记录解析边界与 HTTP 环境下的剪贴板复制降级。
- **WebUI 调整**：优化规则匹配流程、服务器组标签、缓存状态展示与多语言翻译。
