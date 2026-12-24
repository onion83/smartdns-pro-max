# geosite-db 与域名匹配设计备忘

状态：设计备忘（保留设计阶段的原始记录与语义约定）。核心功能已实现并以按需加载方式集成到 SmartDNS；实际配置、构建、优先级与热更新行为以 [Geosite 配置说明](geosite-config.md) 和 [GeoSite 数据库与核心域名选择器](geosite-db.md) 为准。

正则引擎已确定：DAT 内使用 PCRE2，手写 `/regexp:/` 使用 libc POSIX ERE；`\d` 在两者中的行为不同。

独立库项目：[geosite-inspector / libgeosite](https://github.com/onion83/geosite-inspector)。

## 1. 目标和边界

新增独立 `libgeosite.so` 及 `geosite-inspector` CLI。库加载 V2Ray 风格二进制 `geosite.dat`，输入实际 DNS 查询域名，输出命中的分类（tag，可有多个）。不依赖 SmartDNS 的 ART；SmartDNS 通过稳定 C ABI 调用。

第一阶段不实现 GeoIP/IP 匹配，也不把 GeoSite 所有规则展开复制到 SmartDNS 活跃规则树。为 GeoIP 预留独立的数据库类型和接口，未来使用 IP 前缀索引。

参考项目（仅作解码、格式和测试样例参考，复用前核对许可证及实现）：

- https://github.com/sbwml/geo2txt
- https://github.com/DanielLavrushin/GeodatExplorer

## 2. 已确认的配置语义

### 数据库声明

```conf
geosite-db https://cdn.jsdelivr.net/gh/Loyalsoldier/v2ray-rules-dat@release/geosite.dat 86400
```

复用 geosite-updater 的调度、HTTP 超时、重试、条件请求和候选下载机制；二进制 dat 不能进入现有文本列表规范化流程。首版按单数据库设计，多数据库命名和本地路径监听作为接口预留，语法另行确认。

### 引用数据库分类

```conf
domain-rules /geosite-db:google/ -n free -speed-check-mode none
domain-rules /geosite-db:category-ads-all/ -a #
domain-rules /geosite-db:steam@cn/ -n domestic
```

`geosite-db:` 后面是 tag 或 tag 的属性筛选，不是 full/domain/keyword/regexp 类型限定。判断域名是否命中分类时，库必须处理该分类包含的全部受支持规则类型。`steam@cn` 只考虑 steam 中满足 cn 属性筛选的规则，而非匹配 steam 的全部条目后附加一个属性标签。

不采用 `/geosite-db:full:example.com/` 等把手工规则混入数据库分类命名空间的设计。

### 独立的手工规则

```conf
domain-rules /keyword:apple/ -n free
domain-rules /regexp:^facebook/ -n free
```

这两类规则与任何数据库无关；即使没有 geosite-db 配置也应可用。可以共享底层匹配组件，但不共享分类语义和数据库生命周期。

### 原生语法兼容

| 形式 | 语义 |
|---|---|
| `*-a.example.com` | 保留当前原生通配行为，不擅自简化成后缀匹配 |
| `*.example.com` | 仅子域名，排除 example.com |
| `-.example.com` | 仅主域名 example.com |
| `+.example.com` | 主域名及其子域名 |

普通无前缀域名及其他已有原生形式保持现有语义；改造前以当前实现建立兼容测试，不隐式重新定义。

## 3. 输入和语法错误

查询输入是 DNS 域名，不接受 URL、协议、端口或路径。统一处理大小写、末尾根点和 IDN 的具体规范化规则，需要与参考实现及现有 SmartDNS 行为对齐。

用户已确认如下输入属于异常配置：

```conf
domain-rules /regexp:^https?://example/ -n free
```

不为这种包含 `/` 分隔符、协议/路径形态的表达式扩展 `\/` 转义方案。配置加载/校验时直接返回语法错误，不能静默跳过该行后报告成功，也不提供自动修复或交互提示。错误应带文件和行号；热更新失败保留旧配置及快照。

“域名不应包含特殊字符”针对查询输入及配置边界，不意味着禁止正则语法本身的 `^`、`$`、`.`、`*`、`?`、分组、字符类和反斜杠等必要元字符。先识别选择器类型，再做对应语法校验，不能用普通域名字符白名单校验整个正则文本。

不得把正则前缀去掉后当普通域名存入索引。未知分类、属性筛选错误、未知数据库规则类型和正则编译失败均明确报错，不声称完整兼容后静默丢规则。

## 4. 匹配模型与结构

加载后生成不可变 Snapshot：

- 分类表：group_id 与分类名称；ID 仅在对应 generation 内有效。
- 属性和来源关系：保留每条规则在各分类中的属性，不因内容去重而丢失来源。
- 共享字符串区、规则表、分类成员表。
- full：精确哈希索引。
- domain：反向域名标签 Trie，保留标签边界并收集沿途所有分类命中。
- keyword：AC 自动机或等价多模式匹配器。
- regexp：预编译正则集合。

哈希、Trie、关键词、正则可以按成本顺序执行，但顺序不代表动作优先级。分类发现模式收集全部命中；指定分类存在性判断可在获得该分类的任意有效命中后结束。

匹配组件负责返回选择器/分类命中，SmartDNS 策略层负责分流、地址、SOA、测速等动作。普通规则、数据库规则和多个动作的冲突优先级必须单独明确，不由索引先返回的结果决定。

按来源保留贡献关系，禁止从某个分类删除域名时连带删除其静态规则或其他分类的贡献。

## 5. C ABI 方向

提供不透明句柄及如下能力，具体函数签名实现前冻结：

- open/load：文件校验、解码和索引构建，失败不产生半成品数据库。
- search(snapshot, type, query_domain)：返回全部匹配分类及匹配类型，未命中是成功的空结果，不与加载/查询错误混同。
- matches_group(snapshot, compiled_selector, query_domain)：SmartDNS 热路径，避免逐请求解析 tag、分配结果字符串。
- acquire/release snapshot：一次 DNS 请求固定使用同一 generation。
- reload：后台构建并发布新快照。
- result_free/close：库创建的对象由库释放，明确 C/Rust FFI 内存归属。

为符合最初入口约定，search 省略 type 时可默认 keyword；这仅查询关键词规则。另提供 ALL 模式，SmartDNS 的 geosite-db 分类匹配使用 ALL，不受这个默认值影响。

结果需要分类发现用途时可返回命中类型和可选规则证据；热路径只返回分类 ID/位集合。结果若借用快照字符串，必须持有快照引用；不能返回 reload 后失效的裸指针。输出上限或截断必须明确标识，不能把被截断的结果当成完整结果。

## 6. 线程安全与更新

不采用固定两个内存槽来回覆盖。采用不可变快照、引用计数和短读写锁：

1. 查询加读锁，取得 current 并增加引用，解锁后匹配。
2. 后台完整读取候选，检查边界与资源限制，解码、去重、构建索引和编译正则。
3. 单写者串行发布，短暂加写锁交换 current。
4. 旧快照最后一个引用释放后回收。

不能先原子读指针再无保护地增加引用，避免回收窗口。分类选择器必须绑定 generation 或按名称重绑定，不能跨快照复用裸 group_id。

连续 reload 可能同时存在多个在途旧快照，需要明确内存预算、最大滞留版本和超限时的延后/拒绝机制；查询不强制中断。动态库卸载前必须结束其工作线程并释放全部对象。

下载在私有候选文件中进行。候选完整解析和构建成功后，先发布持久化文件，再在协调提交区切换内存快照；文件发布失败不切换。进程崩溃重启按已发布文件恢复。目录同步失败发生在发布之后时，应准确报告持久化警告，不能声称旧文件仍保留。不得在 DNS 主线程执行 dat 解码和索引构建。

错误绑定到具体加载/查询任务，不使用会被其他请求清空的全局错误字符串。

## 7. 格式兼容与资源限制

首版二进制目标需选定参考实现、schema 版本和样本集合，覆盖 full/domain/keyword/regexp 与属性。GeoSite 文本源 include 的展开不属于首版二进制 loader；未来如支持源格式，再处理引用图和循环引用。

设计阶段曾评估 RE2 加 C ABI 包装（内部可依赖 C++）。实际独立库采用 PCRE2；不能把 DAT 正则语法等同于手写 `/regexp:/` 的 POSIX ERE，也不能直接宣称与 Go regexp 完全等价。

对文件大小、解码字段长度、规则数量、嵌套、分类/属性数量、正则编译内存与时间设置上限。具体默认值待代表性数据实测后确定，不照搬文本列表的限制。

## 8. CLI 与验收

建议 geosite-inspector 提供 inspect、validate、search、bench、reload-test，支持 JSON 输出、generation、分类、匹配类型、耗时和内存统计。

验收包括：

- 与选定参考实现对同一 dat、域名和分类/属性选择器进行差分测试。
- 原生通配四种语法、主域/子域边界、同一域名命中多个分类。
- keyword/regexp 无数据库可用；包含协议分隔符的异常配置直接报语法错误。
- 无前缀原生规则回归，动作优先级和多来源移除不丢失其他规则。
- 损坏/截断 dat、未知字段/类型处理、资源耗尽、正则失败。
- 并发查询、连续 reload、持有旧结果、失败保留旧版本及关闭回收。
- 完整加载后再测性能，不把缺失分类、解析失败或只加载部分数据算成低内存收益。

## 9. 实施前仍需确定

1. 普通域名、keyword、regexp、数据库分类同时命中时的动作优先级与合并规则。
2. 正则兼容的参考实现/版本、引擎和可接受依赖。
3. 属性筛选表达式首版支持范围（先保证 steam@cn，不擅自增加复杂表达式）。
4. 规范化细则与 IDN 的输入形态。
5. 库 ABI 细节、限制默认值及后续多数据库命名语法。

以上待决策项不改变本备忘已确认的配置命名空间与原生匹配语义。
