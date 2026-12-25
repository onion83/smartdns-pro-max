# GeoSite 数据库与核心域名选择器

> English version: [geosite-db_en.md](geosite-db_en.md)

已合入 `feature/geosite` 分支。库项目为 [geosite-inspector](https://github.com/onion83/geosite-inspector)，动态库为 `libgeosite`，CLI 为 `geosite-inspector`；设计阶段的原始语义记录见 [geosite-db 与域名匹配设计备忘](geosite-db-design-memo.md)。

## 构建与部署

```sh
make WITH_GEOSITE_DB=1
# 保留运行时动态加载模式：
make WITH_GEOSITE_DB=1 GEOSITE_LINK=dynamic
# 仅使用手工规则：
make WITH_GEOSITE_DB=0
```

默认 `WITH_GEOSITE_DB=auto`：pkg-config 找到 PCRE2 >= 10.42 时构建库，默认 `GEOSITE_LINK=static` 将 `libgeosite.a` 和 `libpcre2-8.a` 链入主程序，运行时无需这两个共享库。静态 PCRE2 归档缺失时构建失败，不会退回动态链接。`make geosite-lib` 可单独生成所选模式的库。`GEOSITE_LINK=dynamic` 构建并在运行时加载 `libgeosite.so`，但 PCRE2 仍静态编入该共享库。动态查找顺序为 Linux 可执行文件旁的 `libgeosite.so`，随后系统动态库搜索路径；不会从当前工作目录任意加载。旧版缺少 selector ABI 的库会明确报不兼容。

`third_party/build_geosite.sh` 从独立的 [geosite-inspector](https://github.com/onion83/geosite-inspector) 仓库获取固定提交 `674a325624d7f83f0f25ce70442f15439db284e7`，在忽略的 `third_party/geosite/` 缓存中构建，然后只将库、公共头文件和 MIT 许可证安装到 `third_party/geosite/install/`。SmartDNS 仓库只保留构建脚本和供核心编译使用的公开 API 头文件，不提交独立项目的实现源码。脚本会校验头文件与固定版本一致，并按编译器目标区分构建产物。可用 `LOCAL_GEOSITE_INSTALL` 指定安装前缀、`GEOSITE_SOURCE_DIR` 指定本地干净检出；更新固定提交时须同步更新公开头文件。

`make install WITH_GEOSITE_DB=1 GEOSITE_LINK=dynamic` 将共享库装到 SLIBDIR。动态模式手工部署可将库放在 smartdns 旁边。静态模式不安装独立库。PCRE2 静态库须匹配目标架构和 libc。现有 OpenSSL/libcurl 静态构建选项保持不变；本机回归用系统动态 OpenSSL/libcurl，不是交付静态发行包。当前 SmartDNS 集成目标是 Linux；独立库的 macOS/Windows 构建支持见独立项目文档。

## 配置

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

也支持 `geosite-db /absolute/path/geosite.dat 300`。相对文件名以 geosite-updater 的 data-dir 为基准，默认 `./data`（SmartDNS 的工作目录按其原有启动逻辑确定）。只允许一个数据库声明；省略间隔时沿用 geosite-updater 默认间隔，0 表示只在启动时加载。现有主循环每 5 秒触发调度，因此检查粒度至少约 5 秒。

`geosite-updater` 可以出现多次：后面的声明更新它明确给出的全局选项，未写的选项保留此前值；默认间隔也只在该次声明给出时更新。建议只声明一次，并放在相关 `geosite-dat` 与 `geosite-db` 之前，避免路径和间隔依赖声明顺序。`geosite-db` 只能声明一次；第二次会使配置加载失败，不会合并或加载另一份 DAT。Web UI 保存配置时先调用 C 主程序校验候选，失败则显示错误并保留原文件；直接修改磁盘文件不会自动校验，可运行 `smartdns -t -c 配置文件` 检查。

分类选择器接受 `tag`、`tag@attribute`，也接受逗号分隔的多个选择器。多分类为 OR：任意一个命中即执行同一条规则的动作，规则优先级仍按整条配置计算。分类名 ASCII 转小写，属性名保持原样；空项属于语法错误。数据库内 full/domain/keyword/regexp 全部参与成员判断。任一分类或属性不存在都会使启动/候选更新失败，不会静默忽略。Web UI 保存配置时调用 C 主程序校验候选；缺失分类会在页面报出名称，原文件保留。可先用独立 CLI 查看分类。二进制源与旧 `geosite-dat/geosite-set` 文本源分开保存，不进入旧文本编辑/替换接口。

手工 keyword 是 ASCII 不区分大小写子串。手工 regexp 使用核心 libc POSIX ERE，配置时编译，查询时 regexec；不加载 libgeosite、不需要 DAT。它不是 PCRE2/Go regexp，不能使用 `(?:...)`、前后向断言或反向引用；支持分组 `(...)`、转义点 `\.` 和 `{2}` 重复，但 `\d` **不是**数字类，数字应写成 `[0-9]`。实测 `^bar\d{2}\.example\.com$` 不匹配 `bar42.example.com`，却匹配 `bardd.example.com`；`^foo[0-9]{2}\.example\.com$` 可匹配 `foo42.example.com`。GeoSite DAT 内的 regexp 则由 libgeosite 的 PCRE2 处理，支持 `\d`，实测 `^img\d{2}\.example\.com$` 匹配 `img42.example.com`。输入为 DNS 域名，支持原有 IDNA 转换后的 ASCII 域名。选择器最长 1024 字节，最多 4096 个不同表达式。

`/` 仍是配置分隔符，不新增转义约定。`/regexp:^https?://example/`、空表达式、协议/端口形式直接报配置语法错误。正则自身的元字符合法；普通关键词只接受 ASCII 字母、数字、点、连字符和下划线。

## 与旧版 geosite-dat 共存

旧版 `geosite-dat/geosite-set` 可与新版 `geosite-db` 同时配置，两个更新流程分别构建和发布规则。旧版列表会展开为原生 ART 域名规则，因此域名重叠时具有原生规则的优先级。优先级按**动作**合并：例如旧版规则设置 `-n isp`、新版规则设置 `-a 192.0.2.43 -rule-name BINARY-APPLE`，`apple.com` 可以显示旧版的自动规则名 `drn-...`，同时返回新版的静态地址。若希望规则名与动作来自同一套策略，应避免两个规则集覆盖同一域名，或停用旧版对应的 `geosite-set` 规则。

## 优先级与动作

优先级从低到高：`geosite-db`、`keyword`、`regexp`、原生域名规则。同一组中的 GeoSite 规则按首次声明顺序匹配，首条命中的规则决定该层的规则名和动作；后续 GeoSite 规则不再参与本次匹配。`keyword` 和 `regexp` 层仍按选择器首次出现顺序处理，后出现的匹配选择器覆盖相同动作；同一选择器多次声明复用现有动作存储方式。未覆盖的其他动作继续继承。原生 ART 内部的匹配顺序和四种通配语义不变：

- `*-a.example.com`：原有前缀通配。
- `*.example.com`：仅子域名。
- `-.example.com`：仅主域名。
- `+.example.com`：主域名及子域名。

每个选择器在策略树中只保存一个隔离键，复用地址、CNAME、nameserver、TTL、SOA、测速和其他现有动作；不把 DAT 所有域名展开为 ART 节点。继承组仍通过原有引用计数与写时复制持有动作。`-g` 修改已有组时不重新继承覆盖该组，自生成规则名也保存在目标组中。表达式不生成无意义的自动 PTR 记录。

跨层覆盖时，显式地址可以覆盖较低层的相应地址族 SOA/ignore；只允许 IPv4 的例外仍保留较低层 IPv6 阻断。匹配运行错误返回 SERVFAIL，不当成未命中放行。诊断查询共用实际查询的匹配路径；debug 日志显示命中的原始表达式。

## 更新、内存与退出

启动时先验证完整 DAT 和所有活跃分类/属性，再接受查询。URL 无缓存时启动会同步下载；有缓存时直接加载。后台复用原有 HTTP 超时、重试、User-Agent、ETag、大小限制和安全文件发布实现；二进制上限单独为 128 MiB，不套用文本列表 64 MiB 限制。下载、复制、解析、索引和正则编译都在独立工作线程执行，DNS 主循环只提交任务。

每次候选完整构建快照与分类选择器，验证成功后先将候选原子重命名到 `data-dir/geosite-db.dat` 并同步，再短锁切换运行时。文件发布失败不会切换；目录 fsync 在重命名后失败时准确报告持久性警告。无变化的候选不重新构建，ETag 只在接受候选后推进；坏文件、缺分类/属性、内存不足保留旧版本。

一次请求在组选择、规则匹配、CNAME 目标复查之间固定持有同一个运行时。新查询取新快照，CNAME/DNS64 子请求继承父请求的同一运行时引用；旧快照最后一个引用释放后回收。最多同时保留 4 个运行时（含候选），超过限制拒绝本轮更新，稍后重试。发布期间新请求暂时绕过答案缓存，旧运行时请求禁止重新写缓存；短读锁只覆盖缓存插入/替换，使发布后旧响应不会污染新代。缓存清理在运行时锁外执行。启用 geosite-db 的启动会丢弃此前持久化的答案缓存，避免沿用旧分类策略的回答。

选择器只增加规则指针索引，不复制域名字符串或 PCRE2 编译对象；更新仍需要新旧版本短暂共存，内存不是固定双槽覆盖。

本地文件先复制到私有候选并检查复制前后元数据，再构建；用户外部覆盖了坏的本地输入时，仅保留旧内存，不声称恢复了该外部输入文件。建议以临时文件加 rename 更新本地 DAT。

候选文件的私有临时目录使用进程的 `TMPDIR`；未设置时使用 `/tmp`。启动和后台刷新完成后会清理候选目录。运行账户须能在所选目录中创建文件。

工作线程在 daemon fork 之后才启动。退出会取消正在进行的 libcurl 传输、唤醒重试等待、join 工作线程，然后释放数据库；二进制 URL 源要求 libcurl 构建，不走 shell 下载兜底。

## 验证

```sh
make WITH_GEOSITE_DB=1
python3 test/integration/geosite_db.py
# 项目原有 GoogleTest，需 gtest、dig、libcurl 和测试依赖：
make -C test
LD_LIBRARY_PATH="$PWD/src${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  ./test/test.bin --gtest_filter='DomainMatch.*:Rule.*:Address.*:Cname.*:Group.*:DomainRule*.*:DomainSet.*:Geosite.*'
```

独立库包含 ASan/UBSan、CLI、差分测试；集成测试使用真实本地 UDP DNS 与本地 HTTP 服务，覆盖无扩展的核心规则、通配、优先级、动作、并发读取、本地变更、ETag、远程切换和失败保留。`DomainMatch` 测试持有旧代并发发布、验证 4 代上限和代际一致性。

## WebUI 维护入口与统计

配置 `geosite-db` 后，WebUI 的 Geosite 文件下拉框末尾固定追加 `geosite.dat*`：

- 切换后右侧显示「远程」标签与「更新」按钮，不进入文本编辑器；二进制源不进入旧的文本列表编辑/替换接口。
- 「更新」调用 `POST /api/config/geosite/download?tag=geosite.dat*`，按 `geosite-updater` 的 diff 算法（mtime / crc32 / md5）检查变化，仅内容变化时重建并热更新；URL 源的 `force` 只清 ETag 强制重新下载，不绕过 diff。
- `GET /api/config/geosite/list` 的 `geosite_db` 字段提供统计信息：
  - 最后更新时间（`modified`，文件 mtime 的 UTC 时间）、文件大小（`size`）；
  - 原始记录 / 原始分组（`total_rules` / `total_groups`）：顶层 protobuf 分组边界轻量扫描，只计数不解码规则内容；
  - 加载记录 / 加载分组（`rule_count` / `group_count`）：来自当前活跃 selective runtime 的 `gs_rule_count()` / `gs_group_count()`；
  - 占用内存（`memory_rss`）：进程 `/proc/self/status` 的 `VmRSS`，包含 DNS 缓存及其他模块，并非数据库独占内存。

## 按需加载分类

启动和每次刷新时，SmartDNS 先收集所有活跃规则中的 `geosite-db:tag[@attribute]` 选择器，多分类规则拆成各个分类后传给 `gs_open_selected`。库读取 DAT 的 protobuf 边界与各分类名称，只为命中的分类解码规则、编译正则和建立索引。多个配置组引用同一分类时仅保留一份分类规则。带属性的选择器目前仍保留该分类的完整规则，以便准确验证属性及后续组合查询。独立 inspector CLI 和 Web 沿用全量加载，以支持浏览整个数据库。

过滤降低常驻规则内存与索引构建量。读取 DAT 的原始字节时仍有与文件大小相当的临时内存。未引用分类的规则内容不会逐条校验，因此 DAT 整体损坏但损坏位置只在未引用分类内部时，加载可能成功。引用分类、顶层 protobuf 边界和分类名称仍受校验。需要完整内容检查时可使用独立 CLI 的 `check` 命令。
