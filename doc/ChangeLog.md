# ChangeLog

> SmartDNS Pro Max（`feature/geosite` 分支）变更记录。按日期倒序排列。

## 2026-12-27：合并上游 master、规则热更新并发修复与 WebUI 备份维护

本次涉及 `smartdns` 与 `smartdns-webui` 两个仓库，一并记录上游合并及分别基于 `f498542d`、`dea62e4` 的本地修复。

### 上游合并与仓库地址迁移

- **合并上游 master**（`f498542d`）：合入 [smartdns/smartdns](https://github.com/smartdns/smartdns) 至 `731f3c1e` 共 43 个提交。DHCP 插件（`6b446c10`）保持默认关闭（`WITH_DHCP=0`），DHCP 与 OpenWrt 相关改动保留合并结果，本次未另行修改或专项验证。
- **上游地址迁移**（`9b2f5e07`）：两仓本地 `origin` 分别改为 `smartdns/smartdns`、`smartdns/smartdns-webui`。同步更新中英文 README、设计沿革与前端 README，保留原作者 [@nickpeng](https://github.com/pymumu) 署名及「原 pymumu/smartdns」括注。

### SmartDNS 核心并发、请求生命周期与规则匹配

- **上游连接回收**：`RTM_DELADDR` 事件去重入队，`fd_wakeup` 唤醒后由 client 线程在本批 epoll 事件处理完毕时清零匹配连接的收发缓冲区长度并关闭连接，避免跨线程释放 TLS 对象。ALPN 读取前检查 `ssl`，先初始化锁、队列、epoll 与唤醒描述符再启动线程，补齐 `errout:` 失败清理。
- **监听与周期任务**：`_dns_server_follow_interfaces()` 遵守 `no-bind`；每 5 秒检查 hosts 时复用其中的租约检查，去掉同一轮重复调用。client / server 均按单调时钟推进 `next_second_time`，避免空闲唤醒打乱秒级任务。
- **CNAME 与透传**：`cname.c` 在 `ip_map_lock` 下协调 `ip-rules -cname` 子查询启动、完成与超时，超时新增 `cname-timeout` 跟踪事件，回调返回受限 TTL（上限 5 秒）。`rules.c` 透传检查先按名称逐跳追踪 CNAME，再检查 A / AAAA，兼容乱序应答。
- **回调与缓存**：`context.c` 将 `qr` 生命周期延长至结果回调结束；正、负缓存写入及透传回复剥离上游连接的 EDNS `TCP_KEEPALIVE`，按下游请求重新设置。
- **规则诊断**：聚合结果与 `rule_trace` 分别在各自锁内取快照，上游应答与跟踪事件在同一次加锁中复制，解锁后补齐 CNAME / TTL；检查规则摘要拼接时的 `snprintf` 返回值。
- **域名规则热重载**：`_dns_conf_domain_rule_rwlock` 保护 ART 查找与各组根节点切换，旧树在锁外释放，请求对命中的叶子规则持有引用至替换或销毁。沿用 `4da709ae` 的重放机制，按组保存同一集合的不同声明，`-g` 在目标组候选树上重放；共享的 `ipset` / `nftset` 链表写前深拷贝，重放时去重。

### Geosite 更新与统计

- **同步更新**：`geosite.c` 的更新线程在锁内取出 `claimed_gen` / `claimed_force`，只确认本轮处理的请求，启动后由该线程独占 `etag`。同步调用以 `pthread_cond_timedwait()` 等待，超时 60 秒。
- **变更检测与统计**：本地 mtime 模式采用源文件 `fstat` 的纳秒级时间戳与大小，避免临时副本触发无效重载；URL 候选文件在 `rename` 前统计原始分组与规则数。`geosite_db_info_to_json()` 加锁复制源信息与计数，补齐 `snprintf` 边界及文本列表 `changed_names_len` 截断检查。
- **运行时并发限制**：`domain_match.c` 通过 CAS 在 `live < 4` 时预留名额，最多同时保留 4 代运行时，各代按自身 `selector_count` 匹配和释放选择器。

### SmartDNS-UI 插件与 HTTP API

- **登录校验与请求体限制**：`GET /api/config/check-domain-rule`、`PUT /api/auth/password` 统一启用路由登录校验。`DELETE /api/cache/domains` 与修改密码的请求体上限分别为 1 MiB、64 KiB，超限返回 413，读取失败返回 400。
- **参数与回调**：`PUT /api/config/geosite/file` 接受可选布尔参数 `allow_empty`，省略时仍为 `true`，类型错误返回 400。移除请求完成、日志与审计回调中的 `.unwrap()`，插件未就绪或日志级别无效时直接返回。

### WebUI 前端（`smartdns-webui` 仓库）

- **数据库备份**：删除与恢复按备份类型、时间戳及 `_N` 批次后缀分组，区分旧版单文件与 `-log` / `-settings` 双文件备份。确认弹窗列出全部待删文件；缺少日志备份时禁用恢复，恢复命令用 `&&` 串联，复制失败即停止，仅清理对应数据库的 WAL / SHM 文件。
- **首页与页脚**：`package.json` 的 `homepage` 与页脚官网链接改为 [smartdns.github.io/smartdns](https://smartdns.github.io/smartdns/)，源码与 Issues 指向 [onion83/smartdns-pro-max](https://github.com/onion83/smartdns-pro-max)。

### 构建与验证

- **构建脚本**：`Makefile` 的 `PLUGINS_TARGETS` 增加 `set -e;`，任一插件构建失败即退出；`test/integration/geosite_db.py` 的文本列表共存用例改用 `examples/conf/geosite-list.conf`。
- **Docker 回归**（`linux/arm64`）：`WITH_UI=1 WITH_GEOSITE_DB=1 GEOSITE_LINK=dynamic` 构建核心与 `smartdns_ui.so` 通过，修改文件无新增 C 警告。定向 GoogleTest 40/40 通过，隔离网络命名空间下单独运行 `Server.upstream_tcp_after_local_address_change` 通过，`test/integration/geosite_db.py` 73/73 通过。
- **前端与审查**：WebUI `lint`、`tsrs --noEmit`、Vitest（9/9 个测试文件、36/36 个用例）与 `next build` 通过。Agy（Gemini Neon High）独立复核本轮修复，0 项 Must-fix、0 项 Should-fix，另有 3 项可选建议。
- **发布包**：`/tmp/smartdns-ui-linux-amd64-musl-20261227.tar.gz`（15.0 MiB），SHA-256 `0ef97effc14f1987837921b1acea46852bf1cb90189e7ae55bb57eae3b6fed80`。主程序与插件的 `DT_NEEDED` 均仅含 `libgcc_s.so.1`、`libc.musl-x86_64.so.1`，主程序 `GNU_STACK` 为 `0x100000`，预置 `geosite-db.dat`（12.1 MiB）。
- **留待后续**：重编码时保留未知 EDNS 选项（M2）、按更新代次隔离同步调用的返回结果（M5）、防止旧请求在文本规则重载后回填缓存（M6）。基线中已有 3 个 `IPRule.IpRuleCnameRefresh*` 用例失败，原因仍待排查，未计入上述定向通过数。

## 2026-12-26：libgeosite 性能优化与前端工具链升级

### libgeosite 性能优化（[geosite-inspector](https://github.com/onion83/geosite-inspector) `c6a6913`）

- `third_party/build_geosite.sh` 的 pinned revision 升级至 `c6a6913`，引入 PCRE2 栈竞技场分配、分类选择器保留与匹配上限：
  - 正则匹配每次查询 malloc 从 3 次降至 1 次；在真实 12.1 MB `geosite.dat`（1571 组 / 587,439 条规则）上，正则分类吞吐提升约 34%–39%。
  - `gs_reload()` 不再丢失分类过滤，热重载耗时约 300 ms → 150 ms、malloc 减少约 43%，同时修复重载后退化成全量加载的正确性问题。
  - 新增 PCRE2 匹配/深度/堆上限防止 ReDoS，补齐非法选择器校验与对应回归测试。

### WebUI 前端工具链（`smartdns-webui` `feature/geosite`）

- 依赖全量升级：Next.js 16、React 19、MUI 9、Vitest 5、ESLint 10（`import-x` / `unicorn 81`）；类型检查切换至 `tsrs --noEmit`，`prebuild` 统一执行 `lint` + `typecheck`。
- 清理旧 MUI 深路径、过期 `/smartdns/data` 路径与死代码；CI 类型解析显式声明 `node` / `next`，`npm audit` 漏洞清零。

### 文档

- 同步更新中英文 README、配置路径、设计沿革、Geosite 配置与数据库说明，并补充 `geosite-db_en.md`、`safe-config-updates_en.md`。

## 2026-12-25：Docker 镜像统一与稳定性修复

### Docker 与 CI

- **镜像与路径统一**（`ef743493`）：统一三份 Dockerfile 与示例配置的 `/smartdns` 目录布局，运行基础镜像升级为 Alpine 3.25，发布镜像构建期预置 `/smartdns/geosite/geosite-db.dat` 供冷启动直接使用。
- **构建与运行时修复**（`71eea83e`、`754be045`、`c0642dfc`、`1264178d`）：CI 的 `builder-base` 缓存改为按源码哈希命名；`Dockerfile.builder` 动态运行层补装 `brotli-libs`；`Dockerfile.release` 保持 `/smartdns/www` 内嵌于镜像（不再声明为 volume），避免升级后 WebUI 被旧卷冻结；[构建指南](build.md) 补充 `docker buildx build --load` 说明。

### 核心稳定性与上游同步

- **监控重启与生命周期修复**（`6dc4e6e7`）：恢复 `_smartdns_run_monitor()` 监控重启机制，修复 `cname.c`、`server_http2.c` 与 `smartdns.c` 中的 DNS 请求生命周期问题并补充回归用例。
- **合并上游 master**（`9d9d8db3`、`2cbdeab3`、`2f3a4372`）：合入多跳 CNAME loop 检测（返回 `SERVFAIL`）及 HTTP/2 缺失方法时的线程 CPU 自旋测试。

## 2026-12-24：geosite-db 二进制数据库与 WebUI 维护闭环

本次涉及 SmartDNS 后端、Rust 插件与 WebUI 前端；发布前整理文档与示例配置一并记录。

### SmartDNS 后端与 libgeosite

- **二进制分类数据库集成**（`8e72a49d` 等）：通过固定提交引入独立 [libgeosite](https://github.com/onion83/geosite-inspector)，支持 `geosite-db <file-or-url> [interval]` 声明 V2Ray 风格 `geosite.dat`，二进制源与旧 `geosite-dat/geosite-set` 文本源分开保存，不进入旧文本编辑/替换接口。静态链接模式将 `libgeosite.a` 与 `libpcre2-8.a` 链入主程序，发布镜像无需额外共享库。
- **按需分类加载**：按 `domain-rules` 中活跃的 `geosite-db:tag[@attribute]` 选择器调用 `gs_open_selected()`，只为命中的分类解码规则、编译正则和建立索引；热更新复用 `dns_match_prepare()` + 短锁 `dns_match_publish()`，不把未使用分类全部灌进内存，发布期间 flush DNS 缓存。
- **匹配与优先级**：支持 `tag`、`tag@attribute` 与逗号分隔多分类（OR），同一条规则中按首次声明顺序取首条命中；`keyword:` / `regexp:` 手工选择器由核心实现，不依赖 DAT。优先级从低到高为 `geosite-db`、`keyword`、`regexp`、原生域名规则；与旧版文本列表共存时按动作合并（`467eefb0`、`26fabed0`、`2e57fa34`、`de8b7703`）。
- **diff 与热更新**：`geosite-updater` 统一以 mtime / crc32 / md5 判断内容变化，无变化不重建运行时；URL 源与启动缓存使用同一算法，`force` 仅清 ETag 强制重新下载而不绕过 diff。候选私有文件 → 校验 → 原子发布 → 短锁切换，失败保留旧版本；二进制上限 128 MiB。
- **统计信息**：新增 `dns_match_stats()` 与 `geosite_db_info_to_json()`，提供最后更新时间、原始记录/原始分组（顶层 protobuf 轻量扫描，不解码规则）、加载记录/加载分组（活跃 selective runtime）、文件大小与进程 RSS（`VmRSS`）。
- **示例配置**：新增 `examples/conf/geosite-db.conf`、`examples/conf/geosite-list.conf`，修正 `geosite-db.conf` 中 `netfix` → `netflix` 分类拼写；主配置默认引入 `conf/geosite-db.conf`。

### SmartDNS-UI 插件与 HTTP API

- bindgen 新增 `geosite_db_info_to_json` / `geosite_db_update_sync`，Rust 侧封装 `get_geosite_db_info()` 与同步更新调用，C `malloc` 字符串由 Rust `free`。
- `GET /api/config/geosite/list` 增加 `geosite_db` 字段（配置、路径、URL、修改时间、大小、原始/加载计数、`memory_rss`、`diff_algo`）；`configured` 输出布尔值 true/false，解析失败写 WARN 日志。
- `POST /api/config/geosite/download?tag=geosite.dat*` 触发同步 diff 检查与热更新，返回 `updated` 区分「更新完成」与「无变化，无需更新」。

### WebUI 前端（`smartdns-webui` 仓库）

- 配置 `geosite-db` 时在 Geosite 文件下拉框末尾固定追加 `geosite.dat*` 作为二进制数据库更新入口；切换后右侧显示「远程」标签与「更新」按钮，禁用文本编辑器。
- 信息区两行展示最后更新时间、原始记录、原始分组、文件大小，以及加载记录、加载分组、占用内存（tooltip 说明为进程 RSS）；en / zh-CN / de-DE 文案同步。
- 配置文本编辑器 CodeMirror 语法高亮新增 `geosite-db` 关键字。

### 文档

- 同步更新 [Geosite 配置说明](geosite-config.md)、[GeoSite 数据库与核心域名选择器](geosite-db.md)、[geosite-db 与域名匹配设计备忘](geosite-db-design-memo.md) 及中英文 README。

## 2026-12-22：Geosite 安全更新合并、错误细化与 WebUI 交互打磨

本次涉及前后端两个仓库；当日合并的安全提交与本地修复/细化一并记录。

### SmartDNS 后端与 Rust 插件

- **安全更新合入 `feature/geosite`**（`d25b2b59`，来自 `onion83/fix/security-20261222`）：Geosite 改用严格共享解析器，限制 64 MiB / 单行 4096 字节 / 最多 1,048,576 条；更新流程改为随机私有候选文件 → 校验 → 候选规则 → DNS 主线程发布 → `renameat`/`fsync`，失败保留旧文件与旧规则；`generation` 防止迟到下载覆盖新编辑。数据库备份补 `.pending` 标记、成对发布、0600 权限与完整性校验。
- **配置安全保存**（`81d58ffb`）：路径限定在主配置目录内，拒绝 `..` 与 symlink 逃逸，同目录临时文件 + `rename` 原子替换；校验改用隐藏内部参数 + overlay，在完整主配置上下文中替换候选内容；单文件 bind mount 明确报错。另清理误合入的构建辅助文件（`70fc9052`）。
- **规则重放修复**：`geosite_is_replaying()` 门控使 candidate replay 克隆 live 规则树后重放 `domain-rules -N <name>` 不再被唯一性检查误判，初次解析仍校验；此前导致 WebUI 编辑保存不生效。
- **手动保存与错误细化**：HTTP 层固定允许清空、用户输入即生效，自动下载与外部空列表仍不清除旧规则；C 层 `geosite_last_error()` 提供带行号与具体原因的阶段化错误，Rust 统一 `[geosite-save:<stage>]` / `[geosite-download]` 并写 WARN 日志，输入类返回 400、发布/内部类返回 500，前端与日志同源。数据目录须可写可执行且非 group/world writable（推荐 `0755` / `0700`）。

### WebUI 前端（`smartdns-webui` 仓库）

- **安全合并与加固**（`f11d287`、`8f8b801`）：轮询与请求取消加固（`AbortSignal`、超时、metrics stream）、回归文档与 Vitest 用例。
- **重启确认**：确认后按钮禁用并显示 3 秒倒计时警告 Alert，结束跳转 `/auth/sign-in`。
- **缓存域名弹窗**：新增搜索/重置与自适应搜索框；按钮统一用 Web Animations API 播放 220ms 缩放点击动画。
- **Geosite 数据文件页**：去掉空列表确认弹窗与冗余 `allow_empty` 请求字段；下载失败改走 error Alert，错误提示多行展示并把 C 层行号换算为编辑器行号（+3）。
- **多语言**：en / zh-CN / de-DE 同步新增倒计时、搜索、重置条目。

## 2026-12-20：SOA TTL 可配置 + 缓存域名管理 + WebUI 仪表盘与弹窗打磨

本次涉及 SmartDNS 后端、SmartDNS-UI 插件与 WebUI 前端三个部分；当日分散记录的各条改动按模块合并如下。

### SmartDNS 后端（`683402f2`）

- **SOA TTL 可配置**：
  - 新增全局指令 `soa-ttl <seconds>`，默认 30，范围 `0..2147483647`；0 表示未设置，运行时仍回退到 30。
  - 新增域名规则选项 `domain-rules /domain/ -soa-ttl <seconds>`；命中规则时覆盖全局值，0 同样表示未设置。
  - `-address #` 等返回 SOA 的路径不再固定使用 30，改为按“规则 > 全局 > 默认 30”选择。
  - SOA 记录的 `minimum` 字段在小于 SOA RR TTL 时自动抬升到相同值，避免客户端按 `minimum` 取更短缓存时间。
  - 补充示例配置与 `test-address.cc` 回归用例，覆盖全局覆盖、规则覆盖和规则 0 回退，并校验 `minimum` 抬升。
  - `check-domain-rule` 结果新增 `soa_ttl` / `soa_minimum`；执行链新增 `soa-ttl` 与 `soa-minimum` 事件。
- **缓存条目删除**：新增 `DELETE /api/cache/domains?domain=&qtype=`，按域名与记录类型删除缓存条目；同时支持
  `{"items":[{"domain":"...","qtype":1}]}` 批量请求，未命中返回 404。

### SmartDNS-UI 插件（`1b378115`）

- **数据库维护 API**：新增 `POST /api/database/check`，对查询日志库与附加的 settings 库执行
  `quick_check`。
- **数据库信息/备份**：`/api/database/info` 与备份结果补充设置库路径、大小、记录数，以及日志库
  备份路径和大小；备份改为同时导出 `*-log.db` 与 `*-settings.db`，文件名兼容旧格式。
- **健壮性**：备份 schema 限制为 `main`/`settings`，备份文件名白名单扩展并保留旧格式兼容；
  数据库状态统计拆分到独立 helper，避免临时锁守卫造成重入死锁。
- **文档**：更新中英文 README 与发布说明。

### WebUI 前端（`smartdns-webui` 仓库）

- **缓存域名弹窗**：数字 qtype 显示为 `A` / `AAAA` / `CNAME` 等记录类型，搜索也支持类型名；记录表在
  剩余时间后增加删除按钮并在删除后自动刷新；新增当前页全选、批量删除和清空缓存按钮，批量删除通过
  一次请求提交多个域名/类型，底部按钮样式与数据库备份页一致。
- **窄屏缓存表与按钮**：窄屏只显示操作、域名、类型三列且操作列置顶，首列改为多选复选框，表头全选与
  行选择共用批量删除流程；域名列左对齐、类型列右对齐，列宽按 10% / 60% / 30% 分配；窄屏按钮文案为
  「删除 / 清空 / 关闭」并去掉图标，宽屏为「批量删除 / 清空缓存 / 关闭」并给关闭按钮补图标，统一居中布局。
- **复制体验**：点击缓存域名可直接复制到剪贴板；针对移动端补充 Clipboard API 失败后的 textarea /
  execCommand 降级路径，并补充中英文复制失败提示。
- **删除请求修复**：无请求体的 DELETE 不再发送空 JSON 对象，避免后端将其误判为批量删除参数。
- **缓存弹窗状态**：关闭对话框（含加载失败分支）统一清空搜索词，重新打开不再残留过滤条件。
- **导航选中态**：修复生产静态导出的尾斜杠路由与 `isNavItemActive()` 不匹配的问题；左侧导航点击后
  恢复主题色反白高亮，并随浅色/深色主题变化。
- **仪表盘间距与高度**：首屏顶部内边距由 32px 调整为 16px，与卡片间距一致；统一六个主要图表面板
  高度（网格 372px、卡片 355.6px、图表区 260px）。
- **拖拽布局持久化**：修复桌面拖拽结束时未写入 `localStorage` 的问题；按当前断点保存并恢复布局，
  窄屏长按拖拽行为保持不变。
- **窗口缩放体验**：resize 期间将网格项过渡缩短为 120ms，结束后恢复 200ms，避免指标卡换行时出现
  持续晃动或生硬跳变。
- **重置布局**：重置时清空动态行高缓存并在网格重挂载后重新绑定测量，避免一栏/两栏切换时
  “每小时查询次数”覆盖顶部实时指标。
- **重启确认**：顶部重启图标恢复默认色；点击后弹出确认对话框，首句警告使用红色加粗大字号 Alert，
  Docker / Systemd / OpenRC 说明使用代码引用背景的普通段落；确认按钮改为“确认重启”。
- **不再提醒**：弹窗支持“不再提醒”，仅在确认重启时写入 `localStorage`；取消不会触发重启，也不会
  保存状态；首页“重置布局”会清除该记忆并立即恢复提醒。
- **顶部栏自适应**：按页面宽度、头部可用宽度和标题原始宽度判断标题显示；窄屏隐藏标题但保留运行
  时间，宽屏同时显示，并用隐藏测量节点避免显示/隐藏抖动。
- **规则检查页**：新增 SOA TTL 卡片，展示 `soa_ttl` / `soa_minimum`。
- **多语言**：新增完整英文语言包（`public/locales/en/translation.json`，307 个键）并接入资源，英文导航
  “Rule Checker”调整为“Rule Inspector”；语言下拉仍保留国旗，设置页“语言”Tab 图标改为 `Translate`。
- **其他**：补充通用提示组件、替换部分 Tooltip、调整卡片头部间距与中/德文翻译。

### 构建与依赖

- third_party 默认版本与 `build-packages` workflow 同步升级：OpenSSL 升至 4.1.1、curl 升至 8.24.0
  （`06a4f5ee`、`6b8e6221`）；README 精简并恢复仪表盘与数据库维护章节说明（`06a4f5ee`、`e2cc5379`）。

## 2026-12-18：合并上游 master + WebUI 数据库维护/新图表 + 插件数据库拆分

### 合并 `origin/master`（截至 `deb4840d`，55 个提交）

- **协议与解析健壮性**：HTTP/2/HTTP/3/HPACK 状态机、边界与流控修复（GOAWAY 排空、REFUSED_STREAM
  重试、Huffman 截断校验、DoH 长包/写状态保持等）；EDNS TCP_KEEPALIVE 仅限 TCP/TLS 并钳制超时；
  SVCB/HTTPS、mDNS、本地地址与域名压缩等边界修正。
- **并发与生命周期**：相同 pending 查询共享缓存键并保持一致、等待者释放与请求超时处理；上游组/代理
  引用在请求结束后安全回收；缓存 checkpoint 关闭等待与权限保持；插件退出回调失败时保留参数，
  原生启动插件参数校验与失败收尾。
- **TLS / 速度探测 / 规则**：TLS 全局与单源握手限制；fast-ping 每主机事件校验与 epoll 存活期；
  nftset 刷新串行化与超时语义、IP 规则目标匹配与地址项锁定；配置行解析失败不再留下半更新状态；
  force-qtype-SOA 范围钳制等。
- **OpenWrt / LuCI**：LuCI 单页整合（标签页、状态栏、Open Web UI 按钮）；WebUI 设置存 flash、
  查询日志放 RAM；系统备份携带并恢复 WebUI 设置；升级后重启服务并保留安装文件归属/升级保留列表；
  cron 项精确清理。
- **测试**：扩充 C 回归用例（HTTP/2、cache、mdns、neighbors、ping、shutdown、startup-policy 等），
  新增 `test/run_isolated.sh` 在独立网络命名空间运行测试。

### SmartDNS-UI 插件

- **数据库拆分**：设置/统计主库 `smartdns.db` 与查询日志库 `smartdns-log.db` 分离；旧版单库自动
  拆分迁移；日志支持独立目录/内存模式（OpenWrt RAM 日志）；设置文件与备份恢复逻辑适配。
- **统计接口**：新增 `domain-group-query-count`、`domain-type-query-count`、
  `hourly-query-latency`、`hourly-reply-code-stats`；`database/recalculate` 可重建统计并同步累计计数。
- **数据库维护**：新增 `GET /api/database/info`、`POST /api/database/backup`、
  `GET /api/database/backups`、`DELETE /api/database/backups/{file_name}`、
  `POST /api/database/cleanup`、`POST /api/database/vacuum`、`POST /api/database/recalculate`。
- **安全与健壮性**：数据库目录 canonicalize + 目录/可写校验，备份文件名白名单与拒绝符号链接/目录，
  备份结果原子替换与 WAL sidecar 清理；`CString` 构造失败不再 panic；统计清理错误记录日志。
- **测试**：新增 `tests/db_split_test.rs` 与 REST API 集成测试覆盖新接口；Docker 构建基线升级
  OpenSSL 4.1.1 / curl 8.24.0。

### WebUI 前端（`smartdns-webui` 仓库）

- **可拖拽仪表盘**：引入 `react-grid-layout`，概览页卡片统一纳入可拖拽/可调整网格。
- **新增概览图表**：服务器组查询延时气泡图、应答结果分布堆叠柱图、记录类型分布横向柱图、
  服务器组查询占比饼图；每小时查询次数支持对比昨日；修复折线顶部留白与坐标轴遮挡；图例改为
  小方块/小圆点，记录类型刻度按 K/M 缩写，应答分布 RCODE 动态配色且与「已阻止」颜色不重复。
- **数据库维护页**：新增侧栏入口与维护面板，支持数据库信息、备份/下载/删除、按保留天数清理、
  VACUUM 与统计重算。
- **其他**：页脚增加 smartdns-pro-max 署名链接；补齐中/德文翻译与后端 API 方法。

## 2026-12-17：修复 geosite-set flag 规则失效 + 合并上游修复分支

### 修复 geosite-set flag 类规则静默失效

- `_config_domain_rule_flag_set()` 原先仅识别 `domain-set:` 前缀，导致经 `geosite-set:` 引用的
  `address #` / `#4` / `#6`、`--no-cache`、`--dualstack-ip-selection` 等 flag 类规则被当作普通域名
  插入 ART 树，规则看似命中但不产生实际效果；改为使用 `_domain_get_set_name()`，与 address /
  nameserver 等普通规则路径一致。
- 实测确认：`geosite-set:` 的 `#`、`#4`、`#6` 三种写法修复前均放过上游应答，修复后均正确返回
  SOA / NXDOMAIN；direct 写法和非 flag 的 `geosite-set:` address 规则行为不变。该问题是 geosite
  基线遗留缺口，非本次上游合并引入。

### 文档修正

- `doc/geosite-config{,_en}.md`：geosite 文件列表的包含匹配示例由 `+example.com` 修正为
  `+.example.com`；实测裸 `+` 写法不命中，只有带点的 `+.` 前缀会按后缀匹配自身及所有子域名。

### 合并 `merge/upstream-fixes-20261217`

- 合入 14 个提交；相对前一 HEAD 的实际源码差异仅 `src/dns_client/client_https.c` 与
  `src/dns_server/context.c`，无冲突。
- DoH 客户端：限制包拷贝长度，修正 `inpacket_maxlen` 的 `sizeof` 误用。
- fast-ping：校验每主机 epoll 事件是否仍属于当前地址映射，避免陈旧事件被误处理。
- 其余 12 个提交已随此前的 `origin/master` 合并纳入，本次无新增差异。

## 2026-12-16：安装/升级文档 + 配置路径说明 + 上游安全加固 + WebUI 窄屏修复

### README 安装与升级章节

- 新增「二进制运行（Linux）」：GitHub Releases 的 UI / plain 两种 tar 包命名、`arch`（amd64/arm64）与
  `libc`（glibc/musl）区别（两者不可混用）、依赖静态链入情况，以及解压后 `conf/` 中需按本机修改的路径项。
- 新增「升级与安装方式」三小节：**原版覆盖升级**（直接用发布包二进制覆盖 `/usr/sbin/smartdns`，配置/数据
  沿用）、**Docker 升级**（卷内配置与订阅数据保留，`docker pull` 后用原参数重建容器）、**软件包安装**
  （deb/apk 的 CI/CD 尚未完成，先用官方包安装再覆盖）。
- 章节顺序调整：`特色功能` 提前到安装章节之前，先展示亮点、减轻首页阅读负担。中英文同步。

### 配置路径说明文档

- 新增 `doc/config-paths{,_en}.md`：系统梳理各配置项与命令行参数的路径解析基准（启动 cwd、主配置目录、
  运行期 cwd、插件目录搜索）与默认值。结论：**路径基准不统一**，部署建议一律写绝对路径。
- 两份 README 文档列表加入互链；`examples/conf` 中为需要改绝对路径的指令补注释。

### 合并上游 `origin/master`（12 个提交，安全 / 健壮性加固）

- DNS 解码：拒绝域名标签内的 NUL 字节；SVCB/HTTPS 记录解码校验返回值与边界。
- DNS 服务器：`ip6.arpa` PTR 十六进制位校验；HTTPS 应答预留头部空间、校验 ALPN/PORT svcparam 长度；
  EDNS TCP_KEEPALIVE 超时钳制到 `tcp_idle_time`。
- HTTP/2 与 HPACK：SETTINGS 帧限速、跳过无效窗口更新、解码头部列表大小/数量限制、Huffman 解码优化与
  拒绝流洪泛限制、待发送/接收缓冲上限与停顿超时。
- TLS：启用 session cache、限制 in-flight 握手。
- 插件：修复 rustls `ServerConfig::builder` 弃用警告。
- ort 策略自动合并，无冲突。

### WebUI 前端（`smartdns-webui` 仓库）

- 规则检查器 / Geosite 维护页窄屏布局：搜索栏、文件工具栏改为响应式换行，避免窄屏下
  「清除缓存」「查询所有服务器」「数据更新」控件被挤出视口。
- 远程 / 本地标签可点击复制原始地址，提示文案改为「原始地址已复制」（新增独立 i18n key，不复用全局
  `Copied!`）；窄屏隐藏长链接文字。

## 2026-12-10：设计文档英译 + DAG 截图 + 首页特性重排

- 设计文档补齐英文版（`doc/*_en.md`），新增规则链 DAG 截图。
- README 首页特性重排，中英文互链与措辞同步。

## 2026-12-09：规则检查器统一走真实查询管线 + 追踪 DAG

- **重构**：`--check-domain-rule` 删除手写 UDP 探测分支（约 590 行），改为与 WebUI 共用
  `dns_server_trace_domain()` 真实查询管线——规则匹配、缓存、fallback、speed-check、response-mode 与所有
  上游协议（UDP/TCP/TLS/HTTPS/QUIC/HTTP3）行为与守护进程一致。CLI 的 `--check-domain-rule` 与
  `--trace-domain-rule` 合并为一条命令。
- 逐服务器结果不再携带 `ms`（异步管线不提供逐服务器 RTT）；缓存命中显示 `[cache]`，全超时显示
  `[无上游应答]`；trace 链补充 `speed_check_enabled` / `cache_ttl`。
- **追踪 DAG**：按显式 role/parent/state 构建有向图；并发分叉保留迟到应答、post 事件按集合合并、match
  summary 去重、SOA 节点按配置指令命名、展示 speed-check/response-mode 值、DOT 保留完整标签、并发上游
  改用垂直布局。
- QUIC / HTTP3 验证：UDP/TCP/TLS/HTTPS/QUIC/HTTP3 各配一个上游逐一实测，均返回逐服务器结果；记录
  DoQ（`quic://94.140.14.14 -host-name dns.adguard-dns.com`）与 H3
  （`server-h3 https://223.5.5.5/dns-query -host-name dns.alidns.com`）依赖 QUIC-capable OpenSSL 的要点。
- 追踪查询禁用 dualstack 选路、退出 SIGSEGV 修复、完整字段集返回；新增主定时器与周期调度分析文档。

## 2026-12-05：追踪查询能力补齐

- traced queries 恢复逐服务器查询结果、非 IP 记录类型捕获 rdata、上报缓存命中状态。
- `clear_cache` / `query_all_servers` 在追踪查询中生效；`--trace-domain-rule` 不再绑定监听端口。
- 移除 WebUI API 中失效的静态解析路径。

## 2026-12-03：GHCR 包名改为 `smartdns-pro-max`

- Docker 镜像发布路径从 `ghcr.io/onion83/smartdns` 改为
  `ghcr.io/onion83/smartdns-pro-max`，与仓库名一致。workflow 镜像名拼接处
  （`docker-image` / `docker-publish` 两个 job 的 "Lowercase image name" 步骤）、
  文件头注释与 `ReadMe{,_en}.md` 快速体验章节同步更新。
- **编译环境镜像入 GHCR**：CI 的 `docker-image` job 改为先尝试拉取
  `ghcr.io/<owner>/smartdns-pro-max-builder-base:<arch>`（首次自动构建并推送，
  推送失败不阻塞本次发布），命中后每次 run 省约 5 分钟的 OpenSSL/curl 编译；
  外部用户也可直接 pull 预构建工具链镜像，无需本地安装任何编译依赖。
  `Dockerfile.builder-base` 头注释与 `ReadMe{,_en}.md` 构建章节补充 pull 方法。
- **文档精简**：`ReadMe{,_en}.md` 从约 210 行精简到约 130 行——「特色功能」五个小节
  压缩为每特性一两条要点（保留全部 4 张截图），完整 Docker 构建流程拆分到新文档
  `doc/build{,_en}.md`，README 内容零丢失、全部有落点。
- **配置持久化**：`/etc/smartdns` 加入 VOLUME 列表。首次运行自动灌入镜像内置的
  示例配置，之后 WebUI 中编辑保存的配置全部落在 `smartdns-conf` 卷，升级镜像 /
  重建容器不再丢失；新镜像的新示例不会覆盖已有卷内配置。示例配置的
  `cache-file` 从 `/tmp`（易失）移到 `/smartdns/db/`（随 db 卷持久化）。
  `ReadMe{,_en}.md` 快速体验命令补 `-v smartdns-conf:/etc/smartdns` 并说明
  升级语义。
- 旧包 `ghcr.io/onion83/smartdns`（`261203` 之前的历史 tag）保留在 GHCR，已拉取
  的用户不受影响；新包首次推送后默认 Private，需在 GitHub Packages 设置中手动
  改为 Public（`smartdns-pro-max-builder-base` 同理）。

## 2026-12-03：Docker 构建体系整合 + 发布镜像

### Dockerfile 双架构合一

6 个按架构拆分的 Dockerfile（builder-base/dynamic × amd64/arm64，外加 release-amd64）
合并为 3 个双架构文件，差异点（Rust musl target）用 `TARGETARCH` + `case` 处理：

| 新文件 | 取代 | 用途 |
| --- | --- | --- |
| `Dockerfile.builder-base` | `builder-base-{amd64,arm64}` | 预置编译环境（每架构一次） |
| `Dockerfile.builder` | `dynamic-{amd,arm}64` | 动态链接开发/运行镜像 |
| `Dockerfile.release` | `release-amd64` | 全静态发布镜像 |

- **TARGETARCH 踩坑**：`ARG TARGETARCH=amd64` 带默认值时，buildx 的自动架构注入会失效
  （arm64 构建会去解析 amd64 base 镜像）。修正为不带默认值声明：buildx 按 `--platform`
  自动注入；legacy builder（`DOCKER_BUILDKIT=0`）不会自动设置，必须显式传
  `--build-arg TARGETARCH=amd64|arm64`。全局 ARG 需在 stage 内不带值重新声明才能在
  RUN 中使用。

### 发布镜像（`Dockerfile.release`）

- 全静态编译（`STATIC_DEPS=1 WITH_UI=1 OPTIMIZE_SIZE=1`），单架构 **32.7MB**
- 内置 `examples/conf` 示例配置：主配置装到 `/etc/smartdns/smartdns.conf`，其余装到
  `/etc/smartdns/conf/`（`conf-file conf/*.conf` 基于主配置目录解析）
- 内置 WebUI 静态文件：smartdns-webui `npm run build` 的 `out/` 同步到构建上下文
  `www-out/`（已 gitignore），COPY 到 `/smartdns/www`
- 数据目录 `/smartdns/{data,db,www}` 声明为 VOLUME；EXPOSE 53/udp 53/tcp 6080/tcp；
  ENTRYPOINT `-f -c /etc/smartdns/smartdns.conf`
- 运行层最小化：仅 `ca-certificates`（geosite HTTPS 订阅下载需要 CA 库）+ `libgcc`
  （二进制与插件的 DT_NEEDED）；去掉 `bind-tools`；chmod 移到 builder 阶段避免
  二进制重复进层（55.3MB → 32.7MB）
- 容器实测：WebUI 200、`/api/server/version` 正常、DNS 解析正常、广告域名 NXDOMAIN、
  11 个 geosite 订阅文件首启动全部下载成功

### examples/conf 示例配置

- 新增 `examples/conf/{smartdns.conf,dns-upstream.conf,geosite.conf}`：geosite 分流
  完整示例（11 个订阅源 + geosite-set 分组 + domain-rules），路径适配容器
  （`/smartdns/data`、`/smartdns/db`、`/smartdns/www`）
- CI `build-packages.yml` 两个平台的 UI 包 staging 加入 `examples/conf`（安装为包内
  `smartdns/conf/`）；plain 包不含（配置引用 UI 插件，无插件环境会启动报错）

### 其他

- `ReadMe.md` / `ReadMe_en.md` / `CODEBUDDY.md` / `doc/design-and-history{,_en}.md`
  构建章节同步更新（移除 `Dockerfile.arm64`、`smartdns-dev` 等过时引用）
- **CI 自动发布 GHCR**：`build-packages.yml` 新增 `docker-image`（amd64/arm64 各在
  原生 runner 上构建 base + release 镜像并推送）与 `docker-publish`（合并 multi-arch
  manifest）两个 job，发布 `ghcr.io/onion83/smartdns:{<YYMMDD>,latest}`，凭证用自带
  `GITHUB_TOKEN`（`packages: write`），`publish_ghcr` 输入可跳过发布

## 2026-12-02：geosite 热重载时效修复 + WebUI 保存即生效

### 修复

- **`--check-domain-rule` + 远程 URL 数据源段错误（SIGSEGV）**：CLI 检查模式 DNS 缓存未初始化，
  而 URL 源注册时没有快照旧域名列表，reload 的 diff 恒判「全部新增」→ `dns_cache_flush()`
  解引用未初始化的缓存头导致崩溃。两处修复：`dns_cache_flush()` 增加缓存就绪守卫（与
  `dns_cache_remove_by_suffix` 一致）；URL 源注册时快照缓存文件域名列表（同时消除服务模式下
  WebUI 手动下载/同步下载对同内容文件误清整个 DNS 缓存的问题）。
- **URL 下载失败不重试**：后台下载线程失败时也置 `need_update=1`，reload 清标记并把
  `last_update` 设为当前时间，导致（典型场景：首启动网络/DNS 未就绪）下次重试要等满一个
  interval（最长数小时）。现失败只清 `downloading` 标记，下个周期（5 秒）自动重试直至成功。
- **CLI 检查结果与服务端不一致（全为 default）**：上述两个缺陷的组合——首启动下载失败后
  长时间不重试，CLI 检查时缓存文件缺失、geosite-set 在解析期展开为空集合，所有域名回落
  default 组；服务端因周期重试早已下载成功，故 WebUI 显示正常。
- **本地文件变更检测延迟**（根因）：本地文件的 `last_update` 同时充当「interval 门控
  时间戳」和「mtime/hash 变更检测基准」，`873b456` 在无变化时执行的
  `last_update = time(NULL)` 覆写导致文件修改后最长 5–10 分钟才被检测到，且每
  ~interval 秒出现一次虚假 reload。现拆分为独立字段 `last_check`（门控）与
  `last_update`（基准，本地文件恒为文件 mtime，永不写入墙钟时间）。
- **DNS 缓存掩盖新规则**：reload 此前只清除「被移除域名」的缓存，已缓存的其他域名
  会继续命中旧结果。现 reload 时对比新旧域名列表，内容真有增删时统一
  `dns_cache_flush()`；内容未变化的 reload 不清缓存。
- 日志修正：`reload complete, %d domains added, %d rules removed`（原为
  `domains active`，语义失真）。

### 新功能

- **WebUI 保存即生效**：新增 C 导出函数 `geosite_dat_mark_updated(name)`（置
  `need_update` 并立即 `geosite_reload_rules()`），`PUT /api/config/geosite/file`
  保存成功后直接调用。不经过 interval 门控——`interval=0` 的数据源保存后同样即时生效。
- `interval` 语义收敛：仅控制后台轮询频率（外部编辑检测、URL 订阅更新检查），
  想加快外部修改生效可调小对应 `geosite-dat` 的 `interval`。

### 构建

- builder 镜像（amd64/arm64）补装 `zstd-static`、`brotli-static`：`STATIC_DEPS=1`
  混合链接模式（自定义静态 curl/openssl + musl 动态 libc + dlopen 插件）需要它们的
  静态库，此前缺失导致链接失败。

**涉及文件**：`src/dns_conf/geosite.c`、`src/dns_conf/geosite.h`、
`plugin/smartdns-ui/{build.rs,src/smartdns.rs,src/http_server_api.rs}`、
`Dockerfile.builder-base`（通过 `TARGETARCH` 选择 amd64/arm64）。

## 2026-11-26：域名规则检查器全面升级

本次迭代围绕「域名规则检查器」（CLI `--check-domain-rule` / WebUI 设置页 / 插件 API 三端共用的
诊断工具）展开，涉及主程序（C）、UI 插件（Rust FFI）、WebUI（Next.js）三层。

### 新功能

- **记录类型选择**：检查器支持查询 smartdns 内置的全部记录类型
  （A / AAAA / CNAME / NS / MX / SRV / TXT / SOA / PTR / HTTPS）。
  - C 核心：`dns_conf_resolve_domain_ex()` 增加 `qtype` 参数，参数非法时回落 `DNS_T_A`；
  - 非 IP 类型跳过测速与 response_mode 选路，取第一个成功应答；空 NOERROR 应答报告为
    NODATA（NOERROR）而非「无应答」；
  - smartdns 解码库对非 IP 类型只存原始 wire 字节，新增 `_resolve_parse_wire_answers()`
    直接解析应答报文（含域名压缩解压），将 rdata 转为可读文本（如
    `10 mx.baidu.com`、`dns.baidu.com sa.baidu.com`）；
  - 缓存策略与主解析管线对齐：仅 A / AAAA / HTTPS 参与缓存读写；
  - 三端入口：CLI `--check-record-type`、API `&qtype=MX`（支持类型名与数字）、
    WebUI 搜索栏「记录类型」下拉框（默认 A，快照式联动不变）；
  - HTTPS 记录完整解析 SvcParams，输出与 dig 一致的格式
    （alpn / port / ipv4hint / ipv6hint / dohpath / ech / mandatory）。
- **查询所有服务器**：新增选项强制查询组内全部服务器（含 fallback），结果只读不写缓存。
  CLI `--query-all-servers`、API `&query_all_servers=1`、WebUI 复选框；
  勾选时联动强制勾选并锁定「清除缓存」。
- **清除缓存重查**：CLI `--clear-cache`、API `&clear_cache=1`，先按域名删除缓存条目
  再实时查询；检查器的成功应答会写回共享缓存（含原始响应包），后续检查可正常 HIT。

### 修复

- **缓存测速值溢出（显示近 4 亿 ms）**：测速失败的域名缓存值是 `-10`（0.1ms 单位），
  在 `unsigned int` / Rust `u32` 链路上回绕成 4294967286。整条链路改为有符号
  （`int cache_speed` → Rust `i32`），缓存命中路径对无效值钳位为 0。
- **CLI 清缓存段错误**：`dns_cache_remove_by_suffix()` 在缓存模块未初始化时
  （CLI 检查模式）访问零值链表，增加 `_dns_cache_is_ready()` 守卫。
- **wire 解析器两个 bug**：压缩指针指向问题区 QNAME（offset 12）被误判非法；
  指针跳转后读取位置未推进导致记录类型字段读错。
- **HTTPS 记录只显示优先级**（如 cloudflare.com 显示 "1"）：根目标 `.` 编码为空字符串
  被丢弃，SvcParams 未解析。已完整解析。
- **复制按钮在 HTTP 访问下失效**：`navigator.clipboard` 仅在安全上下文可用，
  非 HTTPS 时降级为 textarea + `document.execCommand("copy")`。

### WebUI 界面调整

- 规则匹配流程：NAMESERVER 动作显示 DNS 出口组，NONE（未命中规则）只显示
  「域名 → 未匹配规则 → 服务器组」，隐藏「动作： NONE」标签；
- 服务器组标签样式统一为 primary outlined，随主题变化；
- 缓存状态：MISS 显示黄色，移除 from group 展示；命中来源统一显示 `cache`；
- 文案：各服务器查询结果、清除缓存、服务器组详情等统一更新，中/德文翻译同步。

### 已知限制

- CAA / DNSKEY 等罕见类型暂未支持（qtype 传入时回落为 A）；
- MX / SRV / TXT 等 rdata 中的压缩指针依赖上游响应不压缩原始包（主流服务器均如此）。
