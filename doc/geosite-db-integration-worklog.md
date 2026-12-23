# GeoSite DB 集成工作记录

分支：feature/geosite-db-integration。以本地 7697f69 为基础，保留原有提交和设计备忘。本轮按用户要求推送该分支。

## 已确认边界

- 用户已授权自行确定实现细节，无需逐项确认。
- keyword:/regexp: 由 SmartDNS 核心实现，不依赖 libgeosite、DAT 文件或外部插件；正则在配置阶段编译。
- geosite-db:tag / tag@attribute 仅表示数据库分类成员关系，全部 dat 类型参与匹配；独立库负责解码和匹配。
- 原生 *-a.example.com、*.example.com、-.example.com、+.example.com 语义保持。
- 异常配置 /regexp:^https?://example/ 直接语法错误，不扩展分隔符转义。

## Web 已完成，测试结束

www/ 的 Rust 服务为启动时加载本地 DAT、运行期只读；HTML/CSS/JS 编译进二进制。无上传/下载/切换/重载 HTTP API。make web / web-run / web-test 可用。libloading 动态加载：--lib 优先，否则 GEOSITE_LIB、命令目录、开发 build 兜底。

44 项 API 检查、49 项 CLI 检查、Rust FFI 测试、Clippy -D warnings、C ASan/UBSan、126 组参考差分和桌面/320/390px 浏览器检查完成。已补 prefers-color-scheme 暗黑，自适应明暗目检完成；按用户要求，不再继续扩充 Web 测试。截图在独立库 build/web-screenshots/。

## 集成实现方向（工作中）

1. 独立库增加绑定快照的预编译分类选择器，避免 DNS 热路径解析 tag 或构造分类字符串数组。
2. 核心保存每个选择器的策略对象，不展开 dat 全量规则；使用隔离的内部键，复用现有策略动作与组继承/COW 所有权。
3. 手工关键词为 ASCII 不区分大小写子串；核心正则采用 libc POSIX ERE 的 regcomp/regexec（REG_ICASE|REG_NOSUB），无需扩展库。它与 dat 中 PCRE2 正则分开记录语法范围。
4. 规则优先级选择：原生域名规则优先；扩展层按 geosite-db、keyword、regexp 逐层覆盖同类动作；同类按选择器首次声明顺序后者优先。不让匹配索引偶然返回顺序决定策略。
5. 数据库采用延迟 dlopen，只有 geosite-db 配置才需要扩展库；不影响仅使用核心 keyword/regexp 的启动。
6. geosite-updater 传输新增 binary 格式标识，复用调度/HTTP/重试/ETag/候选文件，绕开文本解析、域名展开和 ART 重放。
7. 工作线程构建和验证候选快照（含全部配置分类/属性），先原子发布文件，再短锁切换内存。DNS 请求固定持有一个运行时，结束后释放；限制滞留版本，出错保留旧版本。

上述为实现中的安排，完成后按实际代码和测试结果修订；不代表集成已完成。

## 本轮完成结果

实现已落在工作分支；原有本地提交和设计备忘保留。

- 核心 keyword/regexp 独立工作，GeoSite 仅用于分类/属性成员判断；动态库延迟加载。
- 每个选择器一个隔离策略键，复用 ART 策略动作、组继承、COW，不展开 DAT。原生 > regexp > keyword > geosite-db 的逐动作覆盖已落地。
- 预编译分类指针索引、请求和子请求固定代际、4 代上限、后台验证与先文件后内存发布、失败保留旧版本。
- 复用 HTTP/ETag/超时/重试和安全文件发布；二进制限制独立为128 MiB，旧文本更新流程保留。新源不进入旧文本编辑 API。
- 补上合并 flags 在 CNAME、双栈、ipset/nftset 后处理中的读取；修复 -g 目标组重复继承覆盖既有规则、自动名落入错误组及删除时组栈未恢复的问题。
- 发布协调答案缓存：切换时旁路、清理旧缓存，旧代请求不能再写缓存；子请求沿用父代；启动不复用旧持久化答案缓存。更新线程先于缓存/SSL/日志模块停止并 join，阻塞传输可取消。
- 编译启用 .d 依赖跟踪。首次旧测试对象混用请求布局导致的崩溃已通过完整重编译消除，之后回归通过。

验证结果：

1. 原有及新增 GoogleTest：70 项通过，含 DomainMatch 快照并发发布/版本上限、规则/通配、地址/SOA、组继承、CNAME、文本 GeoSite、缓存、退出。
2. 追加 NameServer、DualStack 等 7 项通过；NftSet 11 项因环境没有 CAP_NET_ADMIN 跳过，不算通过。
3. 集成脚本最终56项通过：真实本地 UDP DNS/HTTP、无扩展的手工规则、全/后缀/关键词/正则、属性、IPv6、CNAME目标、TTL、覆盖和组隔离、120并发查询、有效/无效本地变更、ETag和远程候选保留/切换。
4. 独立库 ASan/UBSan 核心测试、49项CLI测试通过；Alpine musl 库与CLI49项通过。
5. 真实DAT 1570分类共10746次预编译选择器与既有gs_search分类匹配比较通过。
6. Web验证按用户要求已经结束，之后只进行了C库和SmartDNS集成验证，没有加入上传接口。

限制：本轮没有声称原生Windows/macOS验证，也没有生成新的SmartDNS静态发行包。CNAME指向静态地址时的现有A回答形式沿用核心原行为，本轮验证其目标解析，不额外改变该既有报文行为。具体配置、优先级、内存和更新说明见 geosite-db.md。

证据日志放在 /workspace/cloud-maintenance/geosite-integration-evidence/；完整日志包含退出测试刻意制造的请求超时，不能把其中的“DIG FAILED”行单独当作回归失败，最终GoogleTest统计为准。

## 按配置分类加载（后续优化）

`libgeosite` 新增 `gs_open_selected`。SmartDNS 在配置组完成后收集实际活跃的 `geosite-db:tag[@attribute]`，每次启动/刷新只解码这些分类的规则并构建索引。独立 CLI/Web 仍用 `gs_open` 浏览整个数据库。候选缺少引用的分类或属性时，原有快照与已发布的 URL 缓存保留。

现有 11,886,736 字节 DAT 的单次进程测量，引用 `google` 时 970 条规则、常驻约 9.0 MiB、峰值约 20.3 MiB、加载 0.014 秒；全量 549,058 条规则、常驻约 58.5 MiB、峰值约 78.0 MiB、加载 0.561 秒。测量用同一环境中的 `/proc/self/status`，每种模式各运行一次，属于示例，不是跨平台基准。DAT 全文件字节仍会短暂读入内存，未选分类的规则载荷不会解码。无活跃分类选择器时只检查顶层结构与分类名称，不构建规则索引。未选分类内部的规则语义不逐条校验，详情见 geosite-db.md。
