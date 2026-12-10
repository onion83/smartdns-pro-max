# SmartDNS 域名规则的一点观察：从分槽模型到 action 抽象

> English version: [inspect-pro-max-design_en.md](inspect-pro-max-design_en.md)

## 起因：一个不好回答的问题

我在自己的 fork 里做规则检查器时，遇到一个听起来简单的问题：

**"这个域名，最终到底会怎样？"**——走哪个上游组？会不会被 address 规则短路？测速还做不做？A 记录是不是被禁了？解析完 IP 进不进 ipset？

为了回答它，我需要把散落在请求处理各阶段的判断汇总起来，顺着代码读了一遍之后发现：这件事在现有结构里不太容易做到。原因不复杂——SmartDNS 的规则系统里没有一个叫"动作"（action）的统一概念。这篇文章把我看到的现状、成因和在 fork 里的一些尝试记录下来，供讨论。

## 现状：18 个槽位

SmartDNS 的域名规则存在一个按类型分槽的数组里，一共 18 个槽（`enum domain_rule`）：FLAGS、ADDRESS_IPV4、ADDRESS_IPV6、NAMESERVER、CHECKSPEED、IPSET、NFTSET_IP、IPSET_IPV4、GROUP、NFTSET_IP6、IPSET_IPV6、HTTPS、SRV、RESPONSE_MODE、CNAME、TTL、NAME、TXT。

槽位的顺序带有明显的演进痕迹——NFTSET 在 IPSET 中间、GROUP 楔在集合类规则之间、HTTPS/SRV 是新记录类型普及后补上的。这在长生命周期项目里很常见：功能随需求逐个加入，每个类型有自己独立的数据结构和处理逻辑。

请求处理时，核心会先做一次 ART 树遍历，按类型各自取最近命中、一次填满匹配结果（这一步是表驱动的，效率和结构都很好）。之后各处理阶段再分别取用自己关心的槽：仅直接下标取用就有 20 处，分布在 rules.c、soa.c、cname.c、request.c、address.c 等文件里，测速、入集等还有各自的取用点。每个阶段独立判断、独立执行——这正是问题所在：**没有任何一处能汇总出一个域名的全部行为**。

## 一个视角：名词与动词

我自己的体会是，这套模型是按"名词"组织的：address 是地址字段，nameserver 是服务器字段，ipset 是集合字段，各自对应一类配置数据。

但系统运行时真正发生的是"动词"：address 的实际效果是"直接应答"，nameserver 是"转给某组去查"，`#4` 是"取消 A 解析"，ipset 是"把结果入集"，测速模式是"换一种优选方式"。一个域名命中的往往不是一条规则，而是**一组可以叠加的动作**。按名词组织的配置，要回答动词层面的问题，就需要有人把各阶段的判断重新汇总一遍——检查器难做，根源在这里。

值得一提的是，`domain-rules /域名/ -a … -n …` 这个统一指令在语法上已经朝"一条规则、多个参数"的方向走了一步，只是参数解析后仍被拆分到各个槽位存储和执行。如果把这一步走完，规则就可以建模为"匹配 + 动作列表"，很多事情会顺理成章。

## dnsmasq 的渊源

这套指令风格有其历史来源。SmartDNS 的域名指令与 dnsmasq 有明显的对应关系：

| dnsmasq | SmartDNS |
|---|---|
| `server=/域名/上游` | `nameserver /域名/组` |
| `address=/域名/IP` | `address /域名/IP`（并扩展了 `#`、`-`、`#4`、`#6` 等语义） |
| `ipset=/域名/集合` | `ipset /域名/集合` |
| `cname=别名,目标` | cname 规则 |
| `srv-host` / `txt-record` | SRV / TXT 规则 |

SmartDNS 诞生时主要面向 dnsmasq 的用户群，沿用其配置习惯、降低迁移成本，是很自然的选择，它的查询引擎（并发查询、测速优选）也确实是自己的创新。这里想指出的只是：指令风格被沿用的同时，"一个功能一条指令、一条指令独立处理"的组织方式也被一并继承了下来，并且至今仍是扩展新功能的方式——新记录类型出现，就新增一个槽位和一条指令。这保持了配置习惯的一致性，对用户是友好的；代价是规则始终没有被收编成一个统一模型。

本地解析是一个能说明这种继承影响的例子。dnsmasq 能解析本地主机名，是因为它本身就是 DHCP 服务器，租约数据是自有的。SmartDNS 没有 DHCP 组件，要实现同样的功能，就只能去读取 dnsmasq、odhcpd 的 lease 文件——功能形态相同，数据来源却在外部，这是它在本地解析上需要额外适配、也相对脆弱的原因。

## 带来的几个实际困难

这不是审美问题，它在几个地方变成了具体的工程困难：

- **可观测性**：没有统一的动作模型，就难以实现完整的规则检查——无法向用户完整说明一个域名会被如何处理。排障时更多依赖日志逐项对照，这也是社区里"为什么我的规则没生效"这类问题反复出现的原因之一。
- **热重载**：规则与各消费点的隐式约定较多，运行时整体换表不易落地，实践中多是改文件后重启服务来解决。
- **顺序靠约定**：槽位本身无序，ADDRESS 优先于 NAMESERVER 这类优先级只能体现在各处的判断顺序里，维护时需要多处保持一致。

这些困难在装机量大的项目里是可以理解的取舍：稳定性优先，任何结构调整都要让位于不影响现网。把它们记录下来，是希望后来做同类系统的人能在早期多一个参考。

## 我在 fork 里的尝试

SmartDNS Pro Max 没有改动上游的查询引擎，只在规则这一层做了些补充，供参考：

1. **诊断能力**：`check-domain-rule` 可以查一个域名的实际出口；resolve chain 能发起真实查询（可清缓存、可要求问全部上游），逐服务器回报结果。先让系统的行为变得可查。
2. **插件双向调用**：上游的插件接口以事件通知为主（查询完成、日志、审计）；fork 里插件可以反向调用核心能力，例如清缓存、执行规则诊断，方便 UI 与核心协同。
3. **下一步打算做 trace**：给被追踪的请求打一个 trace ID，各消费点在实际执行每条指令时叠加一条事件（阶段、动作、命中的规则名、参数），检查器输出这条域名真实跑完的动作链。这样得到的是执行事实而非推导结果，也能为将来把规则编译成执行表积累真实数据。规则名槽位已经预埋（有自动命名与唯一性校验），后续支持自定义命名后，每条事件都能对应到用户写的那条规则。

这些都还是探索，谈不上是标准答案。

## 结语

SmartDNS 在查询引擎和性能上是成熟的作品，这篇文章只针对域名规则这一层的组织方式，提出一个可供讨论的方向：**把规则从"按类型分槽的数据"，看作"匹配之后要执行的动作集合"**。有了这个抽象，可观测、热重载、规则可视化都会容易许多。

作者和社区如果有不同的看法，或者上游已有我没注意到的规划，欢迎指正。也希望这篇记录对其他在做 DNS 规则系统的人有一点参考价值。

> **后续与扩展**：本文所说的 trace 已在一期落地，实测记录见下方实现附记；动作链的语义、时序与依赖已整理成
> [规则检查 DAG 模型](smartdns-rule-inspect-dag.md)。以 trace 得到的执行真相为起点、把规则正式编译成执行表的
> 二期设计——解析 / 匹配 / 动作三引擎、全文正则与 geosite 的编译期展开——单独成文：
> [SmartDNS NexT 二期计划](smartdns-next-design.md)。

---

## 实现附记（feature/inspect-pro-max，第一期）

设计讨论收敛的方案已落地为第一期实现：给请求打 trace、消费点在实际执行时叠加事件、检查器输出完整动作链。

- **核心模块**：`src/dns_server/rule_trace.{h,c}`——引用计数的 trace 对象（trace ID + 有序事件缓冲，线程安全，相同事件去重，上限 48 条）；`dns_request` 新增 `trace` 字段，未标记请求在每个插桩点只有一次 NULL 判断；子请求（cname/dns64/dualstack）在创建时继承父请求的 trace。事件结构后续增加了 `role` / `parent` / `state`，由核心直接给出 DAG 结构，渲染层不再从线性顺序推断（见 [规则检查 DAG 模型](smartdns-rule-inspect-dag.md)）。
- **插桩点**：规则 walk 汇总（match）、flags（SOA 返回 / ignore 丢弃 / no-cache 等修饰位）、address 短路应答、cname 改写、speed-check 模式、response-mode、TTL 规则、ipset/nftset 响应后入集、hosts 文件应答、缓存应答、最终答复（done）。`route`（nameserver）与 speed-check / response-mode 只在 cache miss、确定要发上游查询时记录，终止型应答的 trace 里不会出现它们。
- **入口**：
  - C API：`dns_server_trace_domain(domain, qtype, chain, clear_cache, query_all_servers)`（服务器运行中调用，内部经查询管线注入真实请求，结果写入 chain）；
  - CLI：`smartdns -c <conf> --check-domain-rule <domain> [--check-record-type AAAA] [--clear-cache] [--query-all-servers]`（不绑定监听端口，可与运行中的实例并存）。`RESULT:` 段（规则、服务器组、逐服务器应答、最终结果）与 `TRACE:` 段出自同一次真实查询，和 WebUI 共用 `dns_server_trace_domain()`，因此支持 UDP / TCP / TLS / HTTPS / QUIC / HTTP3 全部上游类型，行为不会与运行时或 WebUI 分叉；异步管线不回报每台上游的往返时间，所以逐服务器结果不带 ms。
  - WebUI API：`GET /api/config/check-domain-rule?domain=<domain>&qtype=A&clear_cache=1&query_all_servers=1` 返回 `trace_events` 数组；`trace` 参数仅为兼容旧前端保留，已无作用。
- **验证**（本地，TCP 模拟上游）：address 短路、#4 SOA、ignore 丢弃、nameserver 分组路由、cname 改写全链、speed-check none、rr-ttl、ipset 入集均输出预期动作链；普通守护进程查询路径回归正常。
- **后续**：前端已改为按 `role`/`parent` 渲染 DAG；HTTPS/SRV/TXT 已补齐 `[answer]` 事件。把规则正式编译成执行表的二期设计见 [SmartDNS NexT 二期计划](smartdns-next-design.md)。

### 附记：一次查询只有一个响应包

「逐服务器真实查询」容易被读成每台上游都会回一个包给客户端，实际不是：一次被追踪的查询只向客户端发出**一个**响应包，`response-mode` 决定这个包由谁、在什么时刻产生；其余上游的应答只用于测速、写缓存或补全 trace。

- `first-ping`：`speed_check.c` 中第一台上游的首个 ping 成功即调用 `_dns_server_request_complete()`，其余 ping 不再回复；
- `fastest-ip`：测速完成后取 RTT 最小的 IP，达到阈值可提前结束，总上限为 `DNS_REQUEST_MAX_TIMEOUT`（950ms）；
- `fastest-response`：第一台上游应答即 `_dns_server_reply_passthrough()` 直接回包并清空 `ip_map`，之后继续测速，后续结果只进缓存。

`dns_request->notified` 原子门（`request.c`、`context.c`）保证应答不会被发送第二次。trace 中晚到的上游应答只汇入 fan-out（`DNS_TRACE_QUERY_GRACE_MS` = 300ms 宽限），所以检查器能列出「后来才回来的服务器」，而客户端实际只收到第一个包。

检查器的输入完全由配置与检查参数决定：`--check-record-type` 决定 qtype，`--clear-cache` 决定是否先把该域名从缓存清掉再查，`--query-all-servers` 决定是否连同 fallback 组一起问且不写缓存。CLI 与 WebUI 传入同一组参数、走同一个 `dns_server_trace_domain()`，因此看到的时序与最终答复与运行时一致。

### 附记：18 个规则槽位实测（2026-12-04）

对全部 18 个 `enum domain_rule` 槽位逐个构造配置实跑 trace：17 个有完整的
match + 触发事件；HTTPS / SRV / TXT 三个本地记录类型在第一期只有 match 汇总、
没有触发事件，本轮已在 `_dns_server_process_https_svcb` /
`_dns_server_process_srv` / `_dns_server_process_txt` 补齐 `[answer]` 事件。
GROUP 槽位为部分覆盖：它的语义是切换配置组语境，规则收集发生在切换之后，
汇总里列不出它自己，但其效果（组内规则应答、route 显示目标组）完整可见。

术语统一（2026-12-04 晚定）：18 个规则类型在本文与 trace 输出中统一称
**action**——它们本质上都是动作而非配置项。代码标识符（`enum domain_rule`）
与上游共享、不改名；旧检查器的 `enum domain_rule_action`（NONE/ADDRESS/
NAMESERVER）在行文中称"主动作"，以免与 18 个 action 混淆。trace 的 match
事件标签已由 `slots:` 改为 `actions:`。

### 附记：trace 里没有 flag（2026-12-04 晚）

继续追问 FLAGS 的来历时，把上游定义行为的方式数了一遍，共三种并存：
带数据的行为占一个槽位结构体；布尔行为塞进 `DOMAIN_RULE_FLAGS` 位掩码
（24 位，还要再配一个 `is_flag_set` 掩码区分"没设"与"设成 no"）；还有
一类行为藏在指令的特殊值里（`address` 的 `#` / `-`、`ipset` 的 `-`、
`https-record` 的 `#` / `-`）。同一语义多处编码：返回 SOA 有 `#`、
`#4`、`#6` 与 https-record 的 `#` 四种写法、三个 flag 位；ignore 散在
address、ipset、nftset、nameserver、cname 各自的 `-` 里，由不同文件
的代码分别消费。

根子是建模：模型里只有名词——挂在域名上的数据（一个地址、一个组名、
一个集合名），没有动词。行为从未被定义为一等对象，只能在各消费点临场
解释数据时涌现。新行为来了，带数据就开槽，不带数据就塞 flag 位，懒得
加语法就塞魔法值——flag 与魔法值都是模型缺位后长出的补丁。

Inspect 的处理：trace 输出不引入 flag 概念，一切行为皆 action。FLAGS
槽位在 match 汇总里被展开为它实际置位的每个 action：开关位按指令名
呈现（`--no-cache`、`--no-serve-expired`、`--enable-cache`、
`--no-ip-alias`、`--no-ignore-ip`、`--dualstack-ip-selection`），值编码
位按其产生的行为呈现（`soa`、`ignore`、`ipset-ignore` 等）；pre_process
阶段的事件阶段名由 `flags` 改为 `action`。输出里看到的只有 action，
且与配置文件里写的指令一一对应。`--name` 同理不算 action：它只是给
规则署名，已从 actions 列表移除（每条事件的 `rule=` 字段照旧）；并已
改名为 `--rule-name`，避免与 domain-set / ip-set / geosite /
proxy-server 四条指令的 `--name`（命名集合、数据源、代理）同名异义。

## 附记：插桩补全与 DAG 终端渲染（2026-12-04 深夜）

插桩补全（提交 fd24778a）：

- **上游 fan-out**：`dns_server_resolve_callback` 每个上游应答记一条 `[query] server` 事件（地址:端口 + rcode），查询出错记 error——组内并发第一次在 trace 里可见；
- **`--dualstack-ip-selection`**：规则启用时记事件；显式写 no 关闭时也记（走 is_flag_set 路径——只记"启用"会漏掉一半语义）；
- **`--no-ignore-ip`**：覆盖 ignore-ip 规则时记事件（对照实验：同配置下带此 flag 的域名保住应答 IP、不带的被忽略）；
- **`cname-ignore`**：cname.c 两处 CNAME_IGN 早退点都记；
- **`ipset-ignore` / `nftset-ignore`**：post 上下文里 `-` 抑制入集时记 `[post]` 事件。

有意不插桩的（附理由）：规则收集阶段的过滤（其效果已在 match 的 actions 清单里点名，且收集发生在 match 事件之前，插了会打乱叙事顺序）；`DOMAIN_FLAG_SMARTDNS_DOMAIN`（内部标记，不是用户动作）；cache 事件一期已有，但只在常驻进程里可达（CLI 单次进程缓存必空），属"已插桩、待 WebUI 场景验证"。

呈现定版为 DAG（用户否决线性调用链：链会把 ipset 这类副作用画成主链一环，语义错误）。CLI 与 WebUI 共用一份图模型（提交 ad7deda8 的 DOT 派生规则扩展为节点/边模型）：主路径游标顺序推进；post 动作是旁支不推进游标；上游应答是分叉、汇入 answer；cname 分叉出子请求新根；由某个上游应答引发的处理（如 --no-ignore-ip）挂在该应答下面，不占主路径。

CLI 终端渲染（字符串画图）：自上而下的分层盒子图，Unicode 线框。主路径居 lane 0 并按车道轴线居中对齐（保证竖线精确落在盒子中心）；分支节点在 lane 1 逐个堆叠、经肘形连接从父节点引出、上游应答再汇入 answer；盒子遮挡其后经过的线。实测样本：set（旁支+汇入）、alias（cname 链）、tcprouted 双上游 fan-out、noign 的二层旁支（--no-ignore-ip 挂在 server 应答下）、soa 终止链、flags 多动作主路径，全部渲染正确。

（后来定版：`role`/`parent`/`state` 由核心直接给出，渲染层不再维护主路径游标；并发上游晚到的应答也由父指针汇入同一个 answer。见 [规则检查 DAG 模型](smartdns-rule-inspect-dag.md)。）

另记：ASan 复查发现 `_new_dns_rule_ext` 272 字节泄漏（dns_conf/domain_rule.c:508），是配置解析在 CLI 单次进程退出时未释放，与本次改动无关（改动前配置同样复现），不在本次处理范围。
