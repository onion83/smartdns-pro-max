# Geosite 配置说明

> English version: [geosite-config_en.md](geosite-config_en.md)

Geosite 模块提供基于域名列表的分组规则管理，支持本地文件和远程 URL 数据源，
以及运行时热更新（自动下载、diff 比较、增量删除/添加规则、清除对应 DNS 缓存）。

目前有两套并行的规则来源：`geosite-dat` / `geosite-set` 文本列表体系，以及基于
`geosite-db` 二进制分类数据库的分类选择器（可配合 `keyword:` / `regexp:` 手工选择器）。
两者可同时配置，本文一并说明；构建、内部实现与优先级细节见 [geosite-db.md](geosite-db.md)。

---

## 指令一览

| 指令 | 说明 |
|------|------|
| `geosite-updater` | 全局更新配置（间隔、算法、HTTP 参数、data-dir 等），两套体系共用 |
| `geosite-dat` | 注册一个文本域名列表数据源（本地文件或远程 URL） |
| `geosite-set` | 将多个 geosite-dat 组合为一个集合 |
| `geosite-db` | 注册一个二进制分类数据库（本地 DAT 或远程 URL） |
| `domain-rules` | 引用 geosite-set、geosite-db 分类或手工选择器，对匹配域名应用 DNS 规则 |

---

## geosite-updater

全局更新参数，影响 `geosite-dat` 与 `geosite-db` 的下载和变更检测行为；`-data-dir`
也是两套体系默认的数据目录。

```
geosite-updater [interval] [options...]
```

### 位置参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `interval` | 所有 geosite-dat 的默认**后台检查间隔**（秒），覆盖单条 `geosite-dat` 未指定时的值 | `300`（5 分钟） |

### 选项

| 选项 | 说明 | 默认值 |
|------|------|--------|
| `-data-dir DIR` | URL 数据源的本地缓存目录 | `{工作目录}/data` |
| `-diff-algo ALGO` | 文件变更检测算法：`mtime`、`crc32`、`md5` | `mtime` |
| `-http-use-etag yes/no` | 是否使用 HTTP ETag 条件请求（需编译启用 libcurl） | `no` |
| `-user-agent UA` | HTTP 下载的 User-Agent | `smartdns/{version}` |
| `-http-timeout SEC` | 单次 HTTP 下载超时（秒），范围 1-3600 | `300` |
| `-http-retry N` | 下载失败重试次数，范围 0-5 | `2` |
| `-http-retry-intval SEC` | 重试间隔（秒），范围 1-60 | `3` |

### 示例

```conf
geosite-updater 300 -data-dir /smartdns/geosite -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 \
                  -http-retry 3 -http-retry-intval 3
```

首次省略 `interval` 时为默认 300 秒；如果此前已有 `geosite-updater` 声明，则保留它设置的间隔。重复声明只覆盖本次明确给出的选项，其他选项保留原值；建议只配置一次。`geosite-db` 未单独指定间隔时沿用解析到该指令时的全局默认间隔。
主循环每 5 秒触发一次调度，因此任何间隔的实际检查粒度至少约 5 秒。

---

## geosite-dat

注册一个域名列表数据源。可以是本地文件路径或远程 URL。

```
geosite-dat <name> <file-or-url> [interval] [options...]
```

### 参数

| 参数 | 说明 |
|------|------|
| `name` | 数据源名称（唯一标识），如 `google`、`gfw` |
| `file-or-url` | 本地文件路径或 HTTP(S) URL |
| `interval` | 后台检查间隔（秒），覆盖全局默认值。`0` 表示关闭后台自动检查（**不影响** WebUI 保存触发的即时重载） |

### 选项

| 选项 | 说明 |
|------|------|
| `-name NAME` | 数据源名称（同位置参数） |
| `-file FILE` | 文件路径或 URL（同位置参数） |
| `-interval SEC` | 更新间隔（同位置参数） |

### 文件路径规则

| 路径格式 | 解析方式 | 示例 |
|----------|----------|------|
| 绝对路径 | 直接使用 | `/etc/smartdns/google.list` |
| `./xxx` 或 `../xxx` | 相对于 data-dir | `./google.list` → `{data-dir}/google.list` |
| 纯文件名 | data-dir + 文件名 | `google.list` → `{data-dir}/google.list` |
| `http://...` 或 `https://...` | 远程 URL，自动下载到 data-dir | `https://example.com/domains.list` |

### URL 缓存文件命名

URL 源的本地缓存文件自动存放在 data-dir 下，命名格式为 `{域名}-{文件名}`：
- `https://example.com/path/gfw.list` → `{data-dir}/example.com-gfw.list`
- `https://raw.githubusercontent.com/xxx/domains` → `{data-dir}/raw.githubusercontent.com-domains`

### 与 `--check-domain-rule` 的关系

`smartdns --check-domain-rule` 在匹配规则前会同步准备 URL 源，但只下载**本地还没有缓存文件**的源；
已有缓存的源直接使用，不再发起网络请求（避免每次检查都等一次 HTTP）。需要强制刷新时用 WebUI
的「下载」按钮，或调用内部的 `geosite_download_url_files_sync_force()`，它会忽略缓存重新下载。

缓存命中时检查命令打印：

```
  cn-services: cached, skip download (/var/lib/smartdns/example.com-cn.list)
```

真正发生下载时会逐源打印进度，避免长时间无输出被误认为卡死：

```
  cn-services: downloading https://example.com/cn.list ...
  cn-services: downloaded
```

### 域名列表格式

每行一个域名，支持以下格式：

```
# 注释行
*.google.com          # 通配符匹配
.example.com          # 后缀匹配（等价于 *.example.com + example.com）
+.example.com         # 包含匹配（匹配自身及所有子域名）
google.com            # 精确匹配
xn--nxasmq6b.com      # Punycode 域名（自动从 UTF-8 转换）
```

### 示例

```conf
# 本地文件，30 秒检测一次变更
geosite-dat tencent /smartdns/geosite/tencent.list 30

# 纯文件名，自动在 data-dir 下查找
geosite-dat google google.list

# 远程 URL，使用全局默认间隔
geosite-dat gfw https://raw.githubusercontent.com/.../gfw.list

# 远程 URL，60 秒更新间隔
geosite-dat openai https://raw.githubusercontent.com/.../openai.list 60

# 禁用自动更新
geosite-dat custom /etc/smartdns/custom.list 0
```

---

## geosite-set

将多个 geosite-dat 组合为一个集合，便于在 `domain-rules` 中一次性引用。

```
geosite-set <set-name> <dat1> [dat2] [dat3] ...
```

### 参数

| 参数 | 说明 |
|------|------|
| `set-name` | 集合名称 |
| `dat1, dat2, ...` | 引用的 geosite-dat 名称（必须已注册） |

### 示例

```conf
# 定义数据源
geosite-dat tencent /smartdns/geosite/tencent.list
geosite-dat sina /smartdns/geosite/sina.list
geosite-dat google google.list

# 组合集合
geosite-set cn-services tencent sina
geosite-set search-services google
```

---

## geosite-db

注册一个二进制分类数据库（GeoSite DAT），供 `domain-rules` 的分类选择器使用。
需以 `WITH_GEOSITE_DB=1` 编译（默认 `auto`：检测到 PCRE2 >= 10.42 时自动启用），
底层解码与分类匹配由独立项目 [libgeosite](https://github.com/onion83/geosite-inspector) 提供，
构建与部署细节见 [geosite-db.md](geosite-db.md)。

```
geosite-db <file-or-url> [interval]
```

| 参数 | 说明 |
|------|------|
| `file-or-url` | 本地 DAT 文件或 HTTP(S) URL |
| `interval` | 后台检查间隔（秒），省略时沿用 `geosite-updater` 的默认间隔；`0` 表示只在启动时加载 |

- 只允许一条 `geosite-db` 声明；相对文件名以 `geosite-updater -data-dir` 为基准（默认 `./data`）。
- 第二条 `geosite-db` 会使配置加载失败，不会合并或加载第二份 DAT。Web UI 保存配置时会先用 C 主程序校验候选，失败则显示错误且不替换原文件；直接编辑磁盘文件后可运行 `smartdns -t -c 配置文件` 检查。
- URL 源的本地缓存固定为 `{data-dir}/geosite-db.dat`；无缓存时启动会同步下载，之后复用
  `geosite-updater` 的 HTTP 超时、重试、ETag、User-Agent 参数。URL 源要求编译启用 libcurl。
- 二进制源大小上限 128 MiB（文本列表为 64 MiB）；它与旧 `geosite-dat` 文本源分开保存，
  不进入 WebUI 的文本编辑/替换接口。
- 启动时先验证完整 DAT 和所有活跃分类/属性，再接受查询；任一分类或属性不存在都会使
  启动或候选更新失败，不会静默忽略。
- 下载、复制、解析、索引和正则编译在独立工作线程完成；候选验证成功后先原子发布并同步
  （URL 源发布到 `{data-dir}/geosite-db.dat`，本地源文件只读取不改写），再短锁切换运行时。
  文件发布失败、坏文件、缺分类、内存不足或达到 4 代运行时上限时保留旧版本。
- 启用 `geosite-db` 的启动会丢弃此前持久化的答案缓存，避免沿用旧分类策略的回答。
- WebUI 在文件列表末尾固定提供 `geosite.dat*` 入口，右侧「更新」按 `geosite-updater` 的
  diff 算法（mtime / crc32 / md5）检查内容变化并按需热更新，同时展示最后更新时间、原始/
  加载记录与分组、文件大小和进程 RSS；统计字段说明见 [geosite-db.md](geosite-db.md#webui-维护入口与统计)。

### 示例

```conf
geosite-updater 21600 -data-dir /smartdns/geosite -http-use-etag yes -http-timeout 10
geosite-db https://cdn.jsdelivr.net/gh/Loyalsoldier/v2ray-rules-dat@release/geosite.dat 86400

# 本地 DAT 文件，300 秒检查一次
# geosite-db /smartdns/geosite/geosite.dat 300
```

---

## domain-rules（引用选择器）

`domain-rules` 可引用 geosite-set 集合、`geosite-db` 分类以及手工 keyword / regexp 选择器。

```
domain-rules /<selector>/ [options...]
```

| 选择器 | 说明 |
|--------|------|
| `/geosite-set:NAME/` | 引用文本列表集合；集合内任一数据源变更时自动热更新 |
| `/geosite-db:TAG/` | 引用二进制数据库的分类，分类名 ASCII 转小写 |
| `/geosite-db:TAG@ATTR/` | 按分类属性筛选，属性名保持原样 |
| `/geosite-db:TAG1,TAG2,.../` | 逗号分隔多分类，OR 关系：任一命中即应用同一条规则的动作 |
| `/keyword:TEXT/` | ASCII 不区分大小写的子串匹配；只接受 ASCII 字母、数字、点、连字符和下划线 |
| `/regexp:EXPR/` | libc POSIX ERE 正则（`REG_ICASE\|REG_NOSUB`），配置时编译、查询时匹配 |

`/` 仍是配置分隔符，不新增转义约定。`/regexp:^https?://example/`、空表达式、协议/端口形式
以及多分类中的空项都属于语法错误。选择器最长 1024 字节，最多 4096 个不同表达式。
`keyword` / `regexp` 不依赖 libgeosite 或 DAT 文件，只有 `geosite-db` 选择器才需要数据库。

当 geosite-set 中的任何数据源发生变更时，对应的 domain-rules 会自动热更新：
- 删除已移除域名的规则和 DNS 缓存
- 新增域名自动添加规则

### 优先级

优先级从低到高：`geosite-db`、`keyword`、`regexp`、原生域名规则。同一组中的 GeoSite 规则
按首次声明顺序匹配，首条命中的规则决定该层的规则名和动作；`keyword` / `regexp` 层仍按
选择器首次出现顺序处理，后出现的匹配选择器覆盖相同动作，未覆盖的动作继续继承。

旧版 `geosite-dat/geosite-set` 会展开为原生 ART 域名规则，因此域名重叠时具有原生规则的
优先级；两套体系可同时配置，但按**动作**合并，例如旧版 `-n isp` 与新版 `-a 192.0.2.43`
可同时生效。若希望规则名与动作来自同一套策略，应避免两套规则集覆盖同一域名。

### 选项与动作

所有选择器都复用现有 `domain-rules` 动作（`-n`、`-a`、`-cname`、`-rr-ttl` 等），
不把 DAT 中的域名展开为 ART 节点；`-address` 是 `--address` 的合法长选项写法。

WebUI 编辑保存配置文件时，后端会调用 C 主程序校验候选配置；引用了 DAT 中不存在的分类时，
页面会报出具体分类名并保留原文件，不会写入无效配置。

### 示例

```conf
# 文本列表集合
domain-rules /geosite-set:cn-services/ -n cn
domain-rules /geosite-set:gfw-services/ -n free
domain-rules /geosite-set:ad-services/ -n cn -address 127.0.0.1

# 二进制数据库分类
domain-rules /geosite-db:google/ -n free -speed-check-mode none
domain-rules /geosite-db:google,microsoft,baidu/ -n free
domain-rules /geosite-db:category-ads-all/ -a #
domain-rules /geosite-db:steam@cn/ -n domestic

# 手工选择器
domain-rules /keyword:apple/ -n free
domain-rules /regexp:^facebook[0-9]+[.]com$/ -n free
```

---

## 完整配置示例（文本列表体系）

```conf
# 上游 DNS 服务器分组
server 223.5.5.5 -g cn -e
server 8.8.8.8   -g free -e
server 119.29.29.29 -g default

# 全局更新配置
geosite-updater 300 -data-dir /smartdns/geosite -diff-algo crc32 \
                  -http-use-etag yes -http-timeout 10 -http-retry 3

# 数据源定义
geosite-dat tencent /smartdns/geosite/tencent.list 30
geosite-dat sina    ./sina.list 30
geosite-dat gfw     https://raw.githubusercontent.com/.../gfw.list 60
geosite-dat openai  https://raw.githubusercontent.com/.../openai.list
geosite-dat ad      https://raw.githubusercontent.com/.../category-ads-all.list

# 集合定义
geosite-set cn-services tencent sina
geosite-set ai-services openai
geosite-set gfw-services gfw
geosite-set ad-services ad

# 规则引用
domain-rules /geosite-set:cn-services/ -n cn
domain-rules /geosite-set:ai-services/ -n free -address #6
domain-rules /geosite-set:gfw-services/ -n free
domain-rules /geosite-set:ad-services/ -n cn -address 127.0.0.1
```

---

## geosite-db 配置示例

以下对应 `examples/conf/geosite-db.conf`，主配置用 `conf-file conf/geosite-db.conf` 引入：

```conf
geosite-updater 21600 -data-dir /smartdns/geosite -diff-algo crc32 \
               -http-use-etag yes -http-timeout 10 -http-retry 3 -http-retry-intval 3
geosite-db https://cdn.jsdelivr.net/gh/Loyalsoldier/v2ray-rules-dat@release/geosite.dat 86400

domain-rules /geosite-db:category-ads-all/ -n block -a #
domain-rules /geosite-db:microsoft/ -n isp
domain-rules /geosite-db:apple/ -n isp
domain-rules /geosite-db:gfw/ -n free -speed-check-mode none
domain-rules /geosite-db:openai/ -n free -speed-check-mode none

domain-rules /regexp:^test1/ -address 127.0.0.1
domain-rules /keyword:test2/ -address 127.0.0.2
```

> `keyword:` / `regexp:` 是选择器前缀，不要写成 `keyworkd:` / `regex:`；后者会被当作
> 普通域名字符串，不会报错但规则不生效。

手写 `/regexp:/` 使用 POSIX ERE：支持 `(...)`、`\.`、`{2}`，但 `\d` 按字面 `d` 匹配，数字请用 `[0-9]`。GeoSite DAT 内的正则由 PCRE2 处理，支持 `\d`；两种正则不能直接互换。实测结果与示例见 [geosite-db.md](geosite-db.md)。

---

## 运行时行为说明

### 启动阶段

1. 解析 `geosite-updater` 全局配置
2. 解析 `geosite-dat`，注册数据源：
   - **本地文件**：验证存在，记录初始状态（mtime/crc32/md5），缓存域名列表
   - **远程 URL**：本地缓存存在时直接使用并快照域名列表（供 diff）；不存在时不阻塞启动，
     在首个周期检查（启动约 5 秒后）异步提交下载，失败会在下个周期自动重试（每 5 秒）直至成功
3. 解析 `geosite-set`，建立集合引用关系
4. 解析 `geosite-db`（若配置）：URL 缓存不存在时同步下载，先验证完整 DAT 与所有活跃
   分类/属性，再构建分类索引；任一分类或属性缺失则启动失败，不会静默忽略
5. 解析 `domain-rules`：文本集合展开为 ART 规则；`geosite-db` / `keyword` / `regexp`
   选择器只登记策略键，不展开 DAT 中的域名

### 运行时更新（Linux）

1. 主循环每 5 秒做一次周期检查；每个数据源按自身 `interval` 门控（门控时间戳与文件
   mtime/hash 检测基准相互独立）
2. **URL 数据源**：到期的源提交后台线程异步下载（不阻塞主循环）；下载完成后经 eventfd
   通知主线程执行 `geosite_reload_rules()`
3. **本地文件**：到期的源用 stat/hash 做廉价变更检测；检测到变化后在主循环内同步执行
   `geosite_reload_rules()`
4. `geosite_reload_rules()` 的行为：
   - 比较新旧域名列表（纯内存 diff），删除已移除域名的 ART 规则
   - 重放保存的规则 argv，按新文件内容重新展开全部域名规则
   - 内容真有增删时执行 `dns_cache_flush()` 清空 DNS 缓存（内容未变化的 reload 不清缓存）
5. 更新完成后交换域名缓存，等待下次变更检测

### 二进制数据库更新（geosite-db）

与文本列表的 `geosite_reload_rules()` 不同，`geosite-db` 在独立工作线程构建完整候选快照：

1. 主循环每 5 秒触发调度并按 `interval` 门控；URL 源复用 HTTP 超时/重试/ETag，本地源
   先复制到私有候选并核对复制前后元数据。
2. 工作线程完成复制、解析、按需分类索引和正则编译；候选须包含所有活跃分类/属性，
   任一缺失即拒绝该候选。
3. URL 源的候选验证通过后，先原子发布到 `{data-dir}/geosite-db.dat` 并 fsync，再短锁切换
   内存运行时；本地源只读取不改写。文件发布失败不会切换。坏文件、缺分类、内存不足或达到
   4 代运行时上限时保留旧版本。
4. 一次请求在组选择、规则匹配、CNAME 目标复查之间固定持有同一运行时；CNAME/DNS64
   子请求继承父请求的代际，旧代最后一个引用释放后回收。
5. 发布期间新请求暂时绕过答案缓存，旧代请求不能再写缓存；切换后清理旧缓存。
6. 候选私有临时目录使用 `TMPDIR`（默认 `/tmp`），启动和刷新完成后清理；运行账户须能
   在其中创建文件。

推荐用临时文件 + rename 的方式更新本地 DAT；外部直接把文件覆盖成坏内容时仅保留旧内存，
程序不会声称恢复了该外部文件。

### 热重载范围与生效时效

> **重点：热重载只覆盖数据文件的内容**——`geosite-dat` 文本列表或 `geosite-db` 的 DAT，
> 两者机制不同：前者重放 ART 域名规则，后者切换分类运行时快照。
> 其他一切变更——包括 `geosite-dat` / `geosite-set` / `geosite-db` / `domain-rules`
> 定义行、server 配置、全局参数等任何配置文件内容——都**不在热重载范围内，必须重启服务才能生效**。

下图为文本列表体系的流程，`geosite-db` 的更新流程见上一节。

```
                      geosite 数据文件内容变化
                                │
           ┌────────────────────┴────────────────────┐
           │                                          │
   WebUI 编辑保存（主动）                    外部修改 / URL 订阅（被动）
           │                                          │
  PUT /api/config/geosite/file             周期检查（每 5 秒 tick，
           │                                按 interval 门控）
  geosite_dat_mark_updated()                        │
           │                              变更检测（mtime / crc32 / md5）
           └────────────────────┬─────────────────────────┘
                                │
                   geosite_reload_rules()（同步执行）
                                │
        ┌───────────────────────┼────────────────────────┐
        │                       │                        │
  diff 新旧域名列表         重放保存的规则 argv      内容有增删？
  删除已移除域名的规则     按新文件内容重新展开            │
                                                是 → dns_cache_flush()
                                                否 → 跳过（不清缓存）
                                │
                  后续查询立即使用新规则，无需重启
```

| 变更 | 生效方式 |
|------|----------|
| WebUI 中编辑保存 geosite 文件 | **立即生效**：写盘后调用 `geosite_dat_mark_updated()` 同步 reload，不经过 interval 门控 |
| 外部修改本地文件（scp/vim 等） | 按 `interval` 周期检测后自动 reload（延迟 ≤ interval + 5 秒） |
| URL 订阅更新 | 下载完成即 reload；等待时间取决于订阅轮询间隔（`interval`） |
| `geosite-db` 的 URL / 本地 DAT 更新 | 按 `interval` 检查，工作线程验证候选后原子发布并切换运行时；失败保留旧版本 |
| 修改 smartdns.conf（`geosite-dat` / `geosite-set` / `geosite-db` / `domain-rules` / server 等定义） | **需重启服务**，不在热重载范围内 |
| WebUI 保存配置文件 | 后端调用 C 主程序校验候选；引用 DAT 中不存在的分类会报出分类名并保留原文件，通过校验后仍需重启服务才生效 |

`interval` 只控制后台轮询频率（外部编辑检测、订阅更新检查、DAT 更新检查）。希望外部修改
更快生效时，把对应数据源的 `interval` 调小即可；`interval=0` 不影响 WebUI 保存 geosite
文本文件的即时生效，对 `geosite-db` 则表示只在启动时加载。

### 变更检测算法

| 算法 | 说明 | 适用场景 |
|------|------|----------|
| `mtime` | 比较文件修改时间（默认） | 本地文件，低开销 |
| `crc32` | 比较 CRC32 校验和 | URL 下载文件，需要准确检测内容变化 |
| `md5` | 比较 MD5 哈希 | 最高准确度，计算开销略大 |

`crc32` / `md5` 在文件 mtime 未变化时直接跳过哈希计算（mtime 快速路径），周期检查开销接近 `mtime` 算法。

### 启动日志

正常运行后，geosite 功能会输出 NOTICE 级别日志：
```
[2026-04-03 14:00:00,000][NOTICE] ... geosite feature geosite-mod-202604031400
[2026-04-03 14:00:00,000][NOTICE] ... geosite: 8 dat source(s) (3 local, 5 url), 5 set rule(s), interval=300, diff_algo=crc32
```

更新时会输出 INFO 级别日志：
```
[2026-04-03 14:05:00,000][ INFO] ... geosite: tencent changed (crc32), reloading domain rules
[2026-04-03 14:05:00,100][ INFO] ... geosite: reload complete, 15230 domains added, 12 rules removed
```

WebUI 保存 geosite 文件时立即触发 reload，输出：
```
[2026-04-03 14:05:00,000][ INFO] ... geosite-dat tencent: file updated, reloading domain rules
```

启用 `geosite-db` 时，候选验证并发布后输出（URL 源的发布路径）：
```
geosite-db: validated generation published from /smartdns/geosite/geosite-db.dat
```

> 主定时器与周期调度的实现分析见[设计意图与开发历史](design-and-history.md)。
