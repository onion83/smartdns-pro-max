# SmartDNS Rule Inspect DAG

> 状态：v2（2026-12-09）。§1-§8 是最初的代码分析与模型设计；§9 起记录已落地的实现与回归结果。
> 范围：`feature/geosite` 分支上的 Inspect Pro Max（`rule_trace` + `check-domain-rule` + WebUI DAG）。
> 目标：确认 16 个 action 的语义、执行时机与依赖关系，并据此实现 DAG 的渲染与生产端事件。

---

## 1. 术语与范围

上游 `enum domain_rule` 共 18 个槽位。本文只讨论其中 16 个**行为型 action**：

```
ADDRESS_IPV4  ADDRESS_IPV6  NAMESERVER  CHECKSPEED  IPSET       NFTSET_IP
IPSET_IPV4    GROUP         NFTSET_IP6  IPSET_IPV6  HTTPS       SRV
RESPONSE_MODE CNAME         TTL         TXT
```

排除的两个槽位：

- `DOMAIN_RULE_FLAGS`：24 位行为掩码，不是单一动作。trace 在 match 汇总里把它展开成
  `address`（`#`/`#4`/`#6`） / `https-record`（`#`） / `ignore` / `ipset-ignore` /
  `nftset-ignore` / `cname-ignore` / `nameserver-ignore` /
  `--no-cache` / `--enable-cache` / `--no-serve-expired` / `--no-ip-alias` /
  `--dualstack-ip-selection` / `--no-ignore-ip` / `smartdns-domain` 等伪 action
  （`src/dns_server/rule_trace.c:60-88`）。这些伪 action 会改变 DAG 走向，必须纳入依赖分析。
- `DOMAIN_RULE_NAME`：规则署名，仅是每条事件的 `rule=` 归属元数据。

注意两个容易混淆的语法点：

- `address /d/#`、`#4`、`#6` **不是** ADDRESS 槽位，而是 FLAGS 位
  （`src/dns_conf/address.c:62-81`）：`#`=所有类型返回 SOA，`#4`=仅 A 请求返回 SOA，
  `#6`=仅 AAAA 请求返回 SOA。trace 的 action 沿用配置指令名 `address`，
  detail 为配置值（`'#'`/`'#4'`/`'#6'`，或 `no A (IPv6-only)` 这类单族说明）；
  `https-record /d/#` 的 action 为 `https-record`。
- `ipset /d/name`、`nftset /d/#4:...` 中的裸名表示**双栈**，`#4:`/`#6:` 表示按地址族过滤
  （`src/dns_conf/ipset.c:102,177`，`src/dns_conf/nftset.c:107,208`）。

---

## 2. 实际执行时序（代码事实）

查询入口 `_dns_server_do_query()`（`src/dns_server/dns_server.c:340-460`）的真实顺序：

| 步骤 | 代码位置 | 可能产生的事件 | 是否可终止 |
|---|---|---|---|
| 1. 规则组上下文切换 | `request.c:1275-1314` | 无（GROUP 规则本身不进 match 汇总） | 否 |
| 2. 规则 walk + match 汇总 | `dns_server.c:355-357` | `[match] match` | 否 |
| 3. 记录路由目标 | `dns_server.c:361-364` | `[route] nameserver group=...` | 否 |
| 4. 装载组配置、mdns 预处理 | `dns_server.c:366-373` | 无 | 否 |
| 5. CNAME 预改写 | `dns_server.c:375-377` | `[query] cname rewrite to ...` | 否 |
| 6. 特殊 qtype 本地记录 | `request.c:1104-1147` | `[answer] srv/txt` | **是** |
| 7. FLAGS：ignore / SOA | `rules.c:510-669` | `[action] ignore/--no-*`、`[query] address/https-record` | **是**（SOA） |
| 8. 静态地址 | `address.c:71-163` | `[query] address answer: ...` | **是** |
| 9. HTTPS/SVCB 本地记录 | `request.c:965-1037` | `[answer] https` | **是** |
| 10. hosts | `dns_server.c:407-410` | `[query] hosts` | **是** |
| 11. qtype 相关 SOA | `dns_server.c:413-415` | `[query] address`（单族地址规则） | **是** |
| 12. speed-check / response-mode | `rules.c:661-757` | `[query] speed-check-mode` / `response-mode` | 否 |
| 13. PTR、cache | `dns_server.c:424-435` | `[query] cache` | **是**（cache） |
| 14. 主 CNAME 改写 | `dns_server.c:442-444` | `[query] cname` | 否（fork 子请求） |
| 15. 上游并发查询 | `dns_server.c:447+` | `[query] server ...` 每台一条 | 汇入 answer |
| 16. 后置处理 | `context.c:595+`、`ipset_nftset.c` | `[post] ipset/nftset`（含未命中的按族 skipped） | 否 |
| 17. 最终答复 | `dns_server.c:740-750` | `[done] answer` | 终止 |

关键事实：

- **第 3 步的 route 事件是无条件记录的**，发生在 address/cache/hosts 等短路之前。
  因此 ADDRESS 命中的 trace 里也会出现 `route nameserver default`。
- **第 12 步的 speed-check/response-mode 同样无条件记录**，发生在 cache 判断之前。
  cache 命中的 trace 里也会出现这两个 action，尽管没有任何测速/上游选择发生。
- CNAME 分两阶段执行：
  - 第 5 步的**预改写**会为目标域名重新 walk 规则并替换 `request->domain_rule`
    （`src/dns_server/cname.c:130-173`），因此其后的 SOA/address/HTTPS/hosts 判断
    实际使用的是 **CNAME 目标域名**的规则；
  - 第 14 步才创建子请求去解析目标域名（`cname.c:175-214`）。
  - 由此，静态地址并不必然优先于 CNAME：若目标域名有 address 规则，
    会由目标域名的 address 规则短路。
- 本地记录（HTTPS/SRV/TXT）是 qtype 定向的短路：只有请求类型等于记录类型才生效。

---

## 3. 16 个 action 的依赖矩阵

列说明：**阶段**=动作在 DAG 中的位置；**终止**=是否结束主路径；**前置**=必须满足的条件；
**后继**=它会影响/允许哪些动作。

| # | action | 配置指令 | 语义 | 阶段 | 前置依赖 | 终止 | qtype | 后续影响 |
|---|---|---|---|---|---|---|---|---|
| 1 | ADDRESS_IPV4 | `address /d/1.2.3.4` | 静态 A 应答 | answer | match；qtype=A；未被 `-4`/`-` 忽略 | **是** | A | TTL 可改写；ipset/nftset 可入集；**不得有 route/server/query** |
| 2 | ADDRESS_IPV6 | `address /d/2001:db8::1` | 静态 AAAA 应答 | answer | match；qtype=AAAA；未被 `-6`/`-` 忽略 | **是** | AAAA | 同上 |
| 3 | NAMESERVER | `nameserver /d/group` | 选择上游规则组 | route | match 后无更早终止；cache 命中时仍参与缓存键 | 否 | 任意 | 决定 upstream 集合；无查询时不应产生 server 节点 |
| 4 | CHECKSPEED | `domain-rules -speed-check-mode` | 上游结果优选方式 | query 参数 | 仅当真正发起上游查询才有意义 | 否 | 任意 | 影响 answer 选 IP；address/local 应答时无效 |
| 5 | IPSET | `ipset /d/name` | 应答 IP 入 ipset（双栈集合） | post | answer 已产生 IP；未被 `-` 抑制 | 否 | A/AAAA | 必须挂在 answer 节点之后 |
| 6 | NFTSET_IP | `nftset /d/#4:...` | A 应答 IP 入 nftset | post | 同上，且地址族=v4 | 否 | A | 同上 |
| 7 | IPSET_IPV4 | `ipset /d/#4:name` | A 应答 IP 入 ipset | post | 同上，且地址族=v4 | 否 | A | 同上 |
| 8 | GROUP | `domain-rules -g group` | 切换规则组上下文 | pre-match | 源组中该域名命中 GROUP 规则 | 否 | 任意 | **改变匹配集合本身**：其后所有 action 都来自新组 |
| 9 | NFTSET_IP6 | `nftset /d/#6:...` | AAAA 应答 IP 入 nftset | post | answer 有 v6 IP | 否 | AAAA | 挂在 answer 之后 |
| 10 | IPSET_IPV6 | `ipset /d/#6:name` | AAAA 应答 IP 入 ipset | post | answer 有 v6 IP | 否 | AAAA | 挂在 answer 之后 |
| 11 | HTTPS | `https-record /d/...` | 本地 HTTPS/SVCB 记录 | answer | qtype=HTTPS；记录 enable | **是** | HTTPS | 可带 ipv4/ipv6 hint，但仍属本地应答 |
| 12 | SRV | `srv-record /d/...` | 本地 SRV 记录 | answer | qtype=SRV | **是** | SRV | 无上游查询 |
| 13 | RESPONSE_MODE | `domain-rules -r` | 上游结果选择策略 | query 参数 | 仅当真正发起上游查询 | 否 | 任意 | 影响 answer 选择 |
| 14 | CNAME | `cname /d/target` | 改写域名并 fork 子查询 | rewrite | 非终止路径；`cname-ignore` 未置位 | 否 | 任意 | 生成新的子请求根节点 |
| 15 | TTL | `domain-rules -rr-ttl` | 改写最终应答 TTL | answer 后置 | 已产生最终应答（本地/缓存/上游均可） | 否 | 任意 | 是对 answer 的变换，不是独立分支 |
| 16 | TXT | `txt-record /d/...` | 本地 TXT 记录 | answer | qtype=TXT | **是** | TXT | 无上游查询 |

### 3.1 短路优先级（互斥的终止动作）

实际判断顺序（先命中先返回，后者不再执行）：

```
特殊 qtype 本地记录 (SRV/TXT/SOA/SVCB)
  > FLAGS 的 soa / ignore
    > ADDRESS (A/AAAA)
      > HTTPS 本地记录
        > hosts
          > qtype SOA
            > cache
              > 上游查询
```

任何一步终止后，**nameserver 路由、speed-check、response-mode、cache、上游客询、
cname 改写都不应再出现**；而 TTL 与 ipset/nftset 是否仍生效取决于该终止动作是否产出了
应答数据（SOA/TXT/SRV 无 IP，ipset/nftset 自动跳过；ADDRESS/hosts/cache/上游有 IP 则可入集）。

### 3.2 依赖关系图（目标模型）

```
                     (GROUP: 先切换规则组上下文)
                              │
domain ──► match(原始规则) ────┼─────────────────────────────────────────────┐
                              │                                             │
                    cname 预改写（可选，按目标域名重新 walk 规则）            │
                              │                                             │
        ┌─────────────────────┴─────────────────────┐                       │
        │ 终止型 action（按优先级取第一个命中）        │                       │
        ├─ soa   (# / #4 / #6) ───────────────► answer(SOA)   [终止]         │
        ├─ srv   (qtype=SRV) ─────────────────► answer(SRV)   [终止]         │
        ├─ txt   (qtype=TXT) ─────────────────► answer(TXT)   [终止]         │
        ├─ address-ipv4/ipv6 ─────────────────► answer(IP)    [终止]         │
        ├─ https (qtype=HTTPS) ───────────────► answer(SVCB)  [终止]         │
        ├─ hosts ─────────────────────────────► answer        [终止]         │
        └─ cache ─────────────────────────────► answer        [终止]         │
                              │                                             │
                              ▼ 未终止                                      │
                         nameserver(选组) ──► check-speed / response-mode   │
                              │                （仅查询时生效）              │
                              ▼                                             │
                   上游并发 server×N ──► answer ◄───────────────────────────┘
                                          │
                                          ├─ ttl      （对 answer 的变换）
                                          └─ ipset/nftset（answer 之后入集）
```

依赖公理：

1. 除 GROUP 外，所有 action 依赖 `match`（规则 walk 结果）。
2. GROUP 是 `match` 的前置上下文，自身不出现在新组的 match 汇总里。
3. 终止型 action 之间互斥，按 3.1 的优先级短路。
4. `nameserver` / `check-speed` / `response-mode` 依赖"确实进入查询路径"，
   在终止型 action 命中时不得出现在 DAG 主链。
5. `cname` 依赖非终止路径，改写后 fork 一个新的 `match` 子图。
6. `ttl` 依赖 answer 存在，位于 answer 节点之后（变换边，不是独立分支）。
7. `ipset`/`nftset` 依赖 answer 含 IP，且必须画在 answer 节点**之后**。
   SOA/TXT/SRV 无 IP，不产生入集节点。
8. `address #4`/`#6` 是 SOA 行为（FLAGS），不是 ADDRESS 应答；
   不得渲染成"address 之后又拿到地址"。

---

## 4. 当前实现与目标模型的差距

### 4.1 未选用的 fallback 服务器被画成 timeout（用户问题 1）

**现象**：只配置了主服务器、fallback 未被使用，DAG 却出现 fallback 服务器的
`no answer (timeout)` 节点。

**根因链**：

1. `chain->servers` 来自静态规则汇总 `dns_conf_check_domain_rule()`，包含组内**全部**
   服务器；fallback 以 `*` 后缀标记（`src/dns_conf/domain_rule.c:1626-1632,1667-1668`）。
2. 运行时的首轮查询会**跳过 fallback**（`src/dns_client/dns_client.c:408-413`），
   主服务器应答后不再进入 fallback 轮次。
3. `dns_server_trace_domain()` 的 copy_out 阶段遍历 `chain->servers`，
   对没有对应 server 事件的服务器**一律追加 `no answer (timeout)` 标记**
   （`src/dns_server/dns_server.c:866-937`）。
4. 该标记被当作 `[query] server` 事件交给前端，DAG 便把它画成上游超时节点。

**结论**：`chain->servers` 是"静态可能的服务器清单"，`trace events` 是"实际发生的查询"，
两者被混为一谈。fallback 未查询 ≠ timeout。

**附带缺陷**：标记匹配用 IP 字符串 `strstr`；IPv6 事件详情是 `::1:53`，
而标记提取出的 IP 带方括号 `[::1]`（`dns_server.c:898-913`），永远匹配不上，
IPv6 服务器会被误标为 timeout。

**期望语义**：服务器节点只画实际被查询的服务器；fallback 未进入轮次时，
可在结果卡片以"未查询（主服务器已应答）"汇总一行，或直接省略，不进 DAG。

### 4.2 ADDRESS 命中后仍显示 nameserver / 路由到上游（用户问题 2）

**现象**：`address /d/1.2.3.4` 命中，DAG 仍显示 `nameserver default`，
看起来像"先去查了 DNS 服务器"。

**根因**：`[route] nameserver` 在 `_dns_server_do_query()` 的早期被无条件记录
（`src/dns_server/dns_server.c:361-364`），而 address 短路发生在其后
（`dns_server.c:395-397`）。前端只对 cache 命中做了特判隐藏
（`trace-graph.tsx:44-53`），没有覆盖 address/hosts/local-record。

另外，静态汇总里的 `server_num/servers` 也会在结果卡片里列出服务器，
即使本次请求根本没有发包。

**期望语义**：`route` 表示"计划路由"，应标记 `planned`；只有真正进入 cache/上游阶段
才升级为 `used`。终止型应答命中时，DAG 不出现 route/server 节点。

### 4.3 后置动作与 answer 的相对位置（用户问题 3）

**现象**：`ipset`/`nftset` 出现在"拿到地址"之前；`address #4/#6` 被误解为
"address 动作后又拿到地址"。

**根因**：

1. `#4`/`#6` 实际上是 FLAGS 的 SOA 行为（`src/dns_conf/address.c:62-81`），
   trace 里是 `[action] soa`，不是 `[query] address`。但 match 汇总只显示 `soa`，
   不显示来源写法，用户容易把它当成 address 动作。
2. `[post] ipset/nftset` 事件在 `_dns_request_post()` 中记录，早于 `[done] answer`
   事件；copy_out 只把 `done` 移到末尾，post 仍排在它前面
   （`dns_server.c:980-1007`）。前端把 post 挂到 `lastMain`（此时是 address 节点），
   于是 ipset 画在 address 与 answer 之间。

**期望语义**：answer 节点先出现，ttl/ipset/nftset 作为 answer 的下游副作用；
无 IP 的终止应答（SOA/TXT/SRV）不产生入集节点。

### 4.4 其他问题（本次分析新增）

| # | 问题 | 证据 | 影响 |
|---|---|---|---|
| 1 | speed-check / response-mode 在 cache 判断前无条件记录 | `rules.c:661-733`，调用点 `dns_server.c:418` | cache 命中的 DAG 出现测速/优选动作，实际未发生 |
| 2 | `terminate` 标记不一致 | address=1、soa=1、hosts/cache=1；https/srv/txt=0 | DAG 无法只靠该字段判断主链终点 |
| 3 | stage 命名不统一 | `query` 同时用于 address/hosts/cache/server；本地记录用 `answer`；TTL 用 `response` | 前端靠启发式猜结构，顺序变化易画错 |
| 4 | 本地应答的 TTL 规则不可见 | `_dns_server_get_local_ttl()`（`ptr.c:310-323`）不记事件；`_dns_server_get_conf_ttl()` 才记 | `-rr-ttl` 对 address/srv/txt 生效但 DAG 无 TTL 节点 |
| 5 | 服务器结果表与 DAG 不一致 | `query_results` 只收录实际应答（`dns_server.c:944-958`），DAG 另有补 marker | 同一页面两处信息互相矛盾 |
| 6 | 同名服务器多次应答只留第一条 | `rule_trace.c:184-197` | 重试/并发换路不可见 |
| 7 | `ipset-no-speed` 等全局配置可无对应规则入集 | `context.c:638-662` | DAG 出现没有 match 来源的 ipset 节点 |
| 8 | fallback 有两套机制 | flag `-fallback`（`*` 标记）与组名 `fallback`（`dns_client.c:395-401`） | `chain->servers` 只标注前者，后者在 DAG 中无身份信息 |
| 9 | `server` 事件按字符串包含匹配 IP | `dns_server.c:916-926` | IPv6 方括号、同 IP 不同端口会误判 |
| 10 | 上游并发被取消的服务器与真正超时无法区分 | 只有 `QUERY_RESULT`/`QUERY_ERR` 两种事件 | "被首个应答取消"也画成 timeout |
| 11 | match 汇总不反映 CNAME 预改写后的目标规则 | `cname.c:159-165` 替换 `domain_rule`，但 `rule_trace_match_summary` 只在原始 walk 后调用一次（`dns_server.c:357`） | DAG 的 actions 与后续实际生效的 address/SOA 规则不一致 |
| 12 | CNAME 子请求的 answer 与父请求 answer 容易混淆 | 子请求继承 trace（`cname.c` 子请求创建） | 图中可能出现多个 answer 节点 |

---

## 5. 目标 DAG 模型（建议）

### 5.1 节点

| 节点 | 来源 | 说明 |
|---|---|---|
| `origin` | domain | 根 |
| `context` | GROUP | 组切换，标注 from→to；可选 |
| `match` | 规则 walk | 汇总 actions；不作为可点击分支 |
| `action` | 决策类 action | nameserver / speed-check-mode / response-mode / cname |
| `answer` | 终止型应答或聚合结果 | 标注来源：address / soa / local-record / hosts / cache / upstream |
| `server` | 实际上游查询 | 属性：role=primary/fallback、state=answered/error/timeout/cancelled |
| `post` | ttl / ipset / nftset | 必须是 answer 的子节点 |

### 5.2 边与顺序

```
origin → context? → match → [cname → match]* → nameserver? → server* → answer → post*
                              └→ 终止型 action → answer(来源) → post*（仅当有 IP）
```

### 5.3 服务器节点状态

- `answered`：有应答（含 rcode）。
- `error`：发送/解析错误。
- `timeout`：已发送、窗口内无应答。
- `cancelled`：同组已有应答，本轮被取消（不画 timeout）。
- `not-queried`：fallback 未进入轮次（不生成节点，或折叠为汇总）。

### 5.4 事件契约（建议）

每条事件显式携带：

```
phase      : match | route | rewrite | answer | query | post
action     : 16 actions + 伪 action
role       : terminal | decision | modifier | side-effect | server
qtype      : 该事件适用的查询类型（0=任意）
parent     : 依赖的事件序号（DAG 直接建边，不再靠前端启发式）
state      : 仅 server 事件（answered/error/timeout/cancelled）
terminate  : 只由 role=terminal 事件置 1
```

---

## 6. 逐 action 的期望 DAG（验收标准）

| action | 期望图形 | 禁止出现 |
|---|---|---|
| ADDRESS_IPV4/IPV6 | `match → address → answer → (post)` | route、server、cname、cache |
| NAMESERVER | `match → route → server... → answer` | 终止型应答命中时出现 |
| CHECKSPEED | `match → ... → speed-check-mode → server...` | address/cache/hosts 应答时出现 |
| RESPONSE_MODE | `match → ... → response-mode → server...` | 无上游查询时出现 |
| IPSET / IPSET_IPV4 / IPSET_IPV6 | `answer → post ipset`（按族过滤） | SOA/TXT/SRV 应答后出现；出现在 answer 之前 |
| NFTSET_IP / NFTSET_IP6 | `answer → post nftset`（按族过滤） | 同上 |
| GROUP | `context(from→to)` 位于 match 之前 | 出现在 match 汇总内 |
| HTTPS | `match → https → answer`（qtype=HTTPS） | A/AAAA 请求时出现 |
| SRV | `match → srv → answer`（qtype=SRV） | 其他 qtype 出现 |
| TXT | `match → txt → answer`（qtype=TXT） | 其他 qtype 出现 |
| CNAME | `cname → (按目标域名重 walk) → ... → answer` | 被 address/SOA 短路后出现；目标域名规则未体现 |
| TTL | `answer → ttl`（变换边） | 无应答时出现；本地应答却缺失（当前缺陷） |
| address (#/#4/#6) | `match → address → answer(SOA)` | route、server、ipset/nftset |

---

## 7. 建议的实施顺序（待确认，不改代码）

1. **先修语义**：copy_out 不再为未查询的 fallback 补 timeout；server 事件增加
   `role/state`，IPv6 匹配改为结构化比较。
2. **再修时序**：route 事件延迟到确定要进入 cache/上游时记录，或加 `planned/used` 状态；
   speed-check/response-mode 同理。
3. **后修位置**：post 事件显式声明 `parent=answer`，answer 先于 post 输出。
4. **最后统一事件契约**：phase/role/parent 字段落地，前端删除
   `pending/lastMain` 启发式，直接按 parent 建边。
5. 每步用 16 类规则矩阵回归（现有测试配置）验证 DAG 形状。

---

## 8. 附：16 类规则的最小验证矩阵

| 类别 | 配置样例 | 期望主链 |
|---|---|---|
| ADDRESS v4 | `address /r-addr4.test/1.2.3.4` | match → address → answer |
| ADDRESS v6 | `address /r-addr6.test/2001:db8::1` | match → address → answer |
| NAMESERVER | `nameserver /r-ns.test/g8` | match → route(g8) → server → answer |
| CHECKSPEED | `domain-rules /cdn.jsdelivr.net/ -speed-check-mode none` | match → speed-check-mode(none) → server → answer |
| IPSET dual | `ipset /www.qq.com/set-dual,set-dual6` | ... → answer → ipset×2 |
| IPSET v4/v6 | `ipset /d/#4:set-v4`、`#6:set-v6` | answer → 对应族 ipset |
| NFTSET v4/v6 | `nftset /d/#4:inet#filter#nft-v4` | answer → nftset |
| GROUP | `domain-rules /r-group.test/ -g g8` | context → match(g8) → route(g8) |
| HTTPS | `https-record /r-https.test/ ...` | match → https → answer |
| SRV | `srv-record /r-srv.test/ ...` | match → srv → answer |
| RESPONSE_MODE | `domain-rules /www.jd.com/ -r fastest-response` | match → response-mode → server |
| CNAME | `cname /r-cname.test/target` | match → cname → 子图 → answer |
| TTL | `domain-rules /www.bing.com/ -rr-ttl 123` | ... → answer → ttl |
| TXT | `txt-record /r-txt.test/hello-smartdns` | match → txt → answer |
| SOA #/#4/#6 | `address /r-soa.test/#4` | match → address → answer(SOA) |
| fallback | `server 223.5.5.5 -fallback`（主服务器正常） | 主服务器 answer；fallback 不出现节点 |

---

## 9. 实施结果（2026-12-09）

核心侧已按 §5 的事件契约落地，渲染侧只依赖 `role`/`parent`/`state`：

- 事件新增 `role`（match/decision/modifier/terminal/server/answer/post）、`parent`（DAG 边）、`state`（server 的 answered/error），由 `rule_trace.c` 集中分类与建边；首个 match 作为图根，CNAME 预改写后的 match 挂在改写节点上。
- route 与 speed-check/response-mode 只在确认进入网络查询后记录（cache miss 之后），终止型应答不再出现 route/server/modifier。
- 删除 copy_out 对未查询 fallback 的 "no answer (timeout)" 合成；server 节点只来自真实回调。
- post（ttl/ipset/nftset）在 copy_out 中移到 answer 之后并重定向 parent；本地应答（address/hosts/本地记录）命中 `-rr-ttl` 时也产生 ttl 变换事件。
- cache 终止事件改为在回复前记录，修复 cache 命中时 answer 先于 cache 的问题。
- SRV/TXT/HTTPS 本地应答的 terminate 统一为 1。

运行时回归（16 类规则矩阵，见 §8）全部符合期望：本地应答无 route/server；cache 命中为 match → cache → answer；fallback 未查询时无节点；`www.qq.com` 为 answer → 3 个 post；`r-cname.test` 出现目标域名规则的新 match 汇总。

仍存在的已知限制（本次未改）：

1. server 只有 answered/error 两种状态；被首个应答取消的服务器不产生事件（无 cancelled/timeout 节点），需要客户端暴露每台服务器的发送/取消状态。
2. 同名服务器多次应答只保留第一条（`rule_trace_server_result_add`）。
3. 全局 `ipset-no-speed`/`nftset-no-speed` 入集节点没有对应的 match action，只有 answer 下的 post 节点。

### 9.1 ipset/nftset 事件合并（2026-12-09 补充）

每个应答 IP 单独发一条 post 事件过于啰嗦：`www.qq.com` 两个 A 记录 × 三个集合会产生 6 条。
`rule_trace_add_set()` 按 action + 集合名合并，同一集合只保留一条事件，
detail 写成 `集合 += ip1, ip2, ...`（重复 IP 自动忽略，缓冲区满时以 ` ...` 截断）。
CLI 事件列表、WebUI 执行事件和 DAG 节点同步精简：该用例从 6 条变为 3 条。

### 9.2 match 汇总去重与 rule-name 归属（2026-12-09 补充）

- `rule-name` 只是规则命名（归属元数据），不是 action。match 汇总跳过 `DOMAIN_RULE_NAME`，
  它只出现在每条事件的 `rule=` 字段；`_rule_trace_action_names` 中已无 `"name"` 映射。
- CNAME 预改写会对同一域名二次 walk，原先产生两条同域名的 match 汇总
  （后者只是把目标域名规则又报一遍）。现在同 `matched` 域名只保留第一条汇总，
  子请求的目标域名仍单独产生一条；`r-cname.test` 从 3 条 match 降为 2 条。
- 不再合并的重复项：`server`（每次实际上游查询/重试都保留）、`answer`（不同来源/子请求）、
  各 `ignore` flag（语义不同）；它们都带有独立信息，合并会丢失诊断价值。

### 9.3 action 命名与节点取值（2026-12-09 补充）

- SOA 分支的 action 从 `soa` 改为产生它的配置指令：`address`（`#`/`#4`/`#6`）或
  `https-record`（`https-record /d/#`）。match 汇总同步：FLAGS 的 SOA 位展开为
  `address` / `https-record`，不再出现 `soa` 伪 action。
- 节点第二行（detail）统一承载"实际取值/结果"，CLI 与 WebUI 使用同一字段：
  - `address` → `1.2.3.4` / `2001:db8::1` / `'#4'` / `no A (IPv6-only)` / `no AAAA (IPv4-only)`
  - `speed-check-mode` → `none` / `ping,tcp:80`（与配置写法一致）
  - `response-mode` → `fastest-response` / `fastest-ip` / `first-ping`
  - `https` / `srv` / `txt` → 记录内容（`target=...`、`host:port prio=...`、TXT 文本）
  - `cache` / `hosts` → `answered from cache` / `answered from hosts file`
  - 上述 `answer: ` 前缀在渲染层剥离，事件列表保留原文。
- 单族地址规则导致的反向 qtype（如只配 AAAA 时的 A 查询）仍返回 SOA，
  但 detail 明确写成 `no A (IPv6-only)`，而不是伪造的 `address '#'`。
- CLI 终端图：节点第二行上限 48 字符（`_tg_textw`），画布宽度 116；
  超出时按最宽泳道收缩并裁剪文字，不再把整块节点挤出画布。
- CLI 的 `graph (dot)` 标签使用完整 detail（`struct trace_gnode` 的 `l1`/`l2` 各 256 字节），
  `ipset/nftset` 的多 IPv6 列表不再在 64 字节处被截断；终端图仍按框宽裁剪，
  WebUI 仍按 44 字符 + `…` 渲染，三者折叠规则一致。

### 9.4 按地址族配置的 set 未命中也要可见（2026-12-09 补充）

`ipset /d/#4:set-v4`、`nftset /d/#6:inet6#filter#nft-v6` 只在对应地址族有应答 IP 时才入集。
此前 DAG 只显示真正入集的 post 节点，用户会以为少画了规则。现在
`_dns_server_setup_ipset_nftset_packet()` 在地址族未命中时为每个按族配置补一条 post 事件：

```
ipset-ipv4   set-v4 skipped: no A address
ipset-ipv6   set-v6 skipped: no AAAA address
nftset-ip      inet6 filter nft-v6 skipped: no AAAA address
nftset-ip6     inet6 filter nft-v6 skipped: no AAAA address
```

`www.baidu.com` 因此从 2 个 post 节点变为 4 个（ttl + 入集 + 另一族 skipped ×2），
A/AAAA 两个方向对称。双栈集合（裸名 ipset/nftset）不产生 skipped 节点。

### 9.5 查询所有服务器时的并发 fan-out（2026-12-09 补充）

`--query-all-servers` / `query_all_servers=1` 会在 `answer` 事件之后继续收集后到
的上游应答。此前后到的 server 事件仍按 `last_main` 取父节点，而 `last_main` 已指向
answer，图上就出现了 `answer → server` 的倒挂边（fallback 服务器像是由应答派生的）。

修复分两处，都在核心侧，CLI 与 WebUI 只消费 `role/parent`：

- `rule_trace.c`：`RULE_TRACE_ROLE_SERVER` 的 `parent` 若指向 `ANSWER` 角色，则上溯到
  该 answer 的 `parent`，即"发起查询的那个节点"（`nameserver` / `speed-check-mode` 等）。
- `smartdns.c` `_trace_graph_build()`：记录 `last_answer`，事件循环结束后把仍未
  汇合的 pending upstream 全部 `join` 到该 answer。

`www.baidu.com`（default 组 = 223.5.5.5 + fallback 1.2.3.4）现在的事件链为：

```
0 match        p=-1
1 nameserver   p=0    group=default
2 server       p=1    1.2.3.4:53 rcode=0
3 answer       p=1    rcode=0 ips=...
4 server       p=1    223.5.5.5:53 rcode=0    # 后到，上溯到 nameserver
5 post ttl     p=3
...
```

两台 server 与 answer 是同一节点的下游兄弟，post 仍挂在 answer 下。

WebUI 的 `trace-graph.tsx` 保持竖式布局：并发 upstream 各占一行、在同一列内向下堆叠，
两条 server 边都从同一父节点发出，因此读起来是同一节点的并行分支；画布宽度固定为
主路径 / 分支 / side 三列，不随服务器数量增长（横向并排会让多服务器场景过宽）。
post 仍按顺序挂在 answer 下各自成行。

竖排时，join 线不能从 server 底部直接下穿——那会穿过下方兄弟节点的盒子，看起来像
`server → server`。因此同一父节点下有多台上游时，join 从各自盒子的左侧引出，汇到
分支泳道左侧 gap 里的一条共用竖线，再在 answer 上方横向并入；只有一台上游时仍走
底边直接汇入。CLI 终端图仍是上下堆叠的泳道（join 走盒子中心，箭头覆盖连线）。
