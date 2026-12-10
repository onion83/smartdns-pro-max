# SmartDNS Rule Inspect DAG

> English version: [smartdns-rule-inspect-dag_en.md](smartdns-rule-inspect-dag_en.md)

> 范围：`feature/geosite` 分支上的 Inspect Pro Max（`rule_trace` + `check-domain-rule` + WebUI DAG）。
> 目标：确认 16 个 action 的语义、执行时机与依赖关系，作为事件契约与 DAG 渲染的依据。

---

## 1. 术语与范围

上游 `enum domain_rule` 共 18 个槽位。本文只讨论其中 16 个**行为型 action**：

```
ADDRESS_IPV4  ADDRESS_IPV6  NAMESERVER  CHECKSPEED  IPSET        NFTSET_IP
IPSET_IPV4    GROUP         NFTSET_IP6  IPSET_IPV6  HTTPS        SRV
RESPONSE_MODE CNAME         TTL         TXT
```

排除的两个槽位：

- `DOMAIN_RULE_FLAGS`：24 位行为掩码。trace 在 match 汇总里把它展开成伪 action
  （`address` / `https-record` / `ignore` / `ipset-ignore` / `nftset-ignore` /
  `cname-ignore` / `nameserver-ignore` / `group-ignore` / `--no-cache` /
  `--enable-cache` / `--no-serve-expired` / `--no-ip-alias` /
  `--dualstack-ip-selection` / `--no-ignore-ip` / `smartdns-domain`，
  `src/dns_server/rule_trace.c:63-89`）。
  这些伪 action 会改变 DAG 走向，必须纳入依赖分析。
- `DOMAIN_RULE_NAME`：规则署名，仅作为每条事件的 `rule=` 归属元数据。

两个容易混淆的语法点：

- `address /d/#`、`#4`、`#6` **不是** ADDRESS 槽位，而是 FLAGS 位
  （`src/dns_conf/address.c:62-81`）：`#`=所有类型返回 SOA，`#4`=仅 A 请求返回 SOA，
  `#6`=仅 AAAA 请求返回 SOA。trace 的 action 沿用配置指令名 `address`，
  detail 为配置值（`'#'`/`'#4'`/`'#6'`）或单族说明（`no A (IPv6-only)`）。
- `ipset /d/name`、`nftset /d/name` 中的裸名表示**双栈**，`#4:`/`#6:` 表示按地址族过滤
  （`src/dns_conf/ipset.c:102,177`，`src/dns_conf/nftset.c:107,208`）。

---

## 2. 实际执行时序

查询入口 `_dns_server_do_query()`（`src/dns_server/dns_server.c:341-459`）的顺序：

| 步骤 | 代码位置 | 可能产生的事件 | 是否可终止 |
|---|---|---|---|
| 1. 规则组上下文切换 | `request.c:1275-1314` | 无（GROUP 规则本身不进 match 汇总） | 否 |
| 2. 规则 walk + match 汇总 | `dns_server.c:355-358` | `[match] match` | 否 |
| 3. 装载组配置、mdns 预处理 | `dns_server.c:362-369` | 无 | 否 |
| 4. CNAME 预改写 | `dns_server.c:371-373` | 无（替换 `request->domain_rule`） | 否 |
| 5. 特殊 qtype 本地记录 | `request.c:1104-1147` | `[answer] srv/txt` | **是** |
| 6. FLAGS：ignore / SOA | `rules.c:510-668` | `[action] ignore/--no-*`、`[query] address/https-record` | **是**（SOA） |
| 7. 静态地址 | `address.c:71-163` | `[query] address answer: ...` | **是** |
| 8. HTTPS/SVCB 本地记录 | `request.c:965-1037` | `[answer] https` | **是** |
| 9. hosts | `dns_server.c:403-406` | `[query] hosts` | **是** |
| 10. qtype 相关 SOA | `dns_server.c:409-411` | `[query] address` | **是** |
| 11. PTR、cache | `dns_server.c:420-430` | `[query] cache` | **是**（cache） |
| 12. route + 查询修饰 | `dns_server.c:432-439` | `[route] nameserver`、`[query] speed-check-mode` / `response-mode` | 否 |
| 13. 主 CNAME 改写 | `dns_server.c:441-448` | `[query] cname` | 否（fork 子请求） |
| 14. 上游并发查询 | `dns_server.c:450+` | `[query] server ...` 每台一条 | 汇入 answer |
| 15. 后置处理 | `context.c:580+`、`ipset_nftset.c` | `[post] ipset/nftset`（含按族未命中的 skipped） | 否 |
| 16. 最终答复 | `dns_server.c:745-751` | `[done] answer` | 终止 |

关键事实：

- **route 与 speed-check/response-mode 只在 cache miss、确定进入网络查询后记录**
  （步骤 12）。因此 address / hosts / 本地记录 / cache 命中的 trace 里不会出现它们。
- CNAME 分两阶段：预改写（步骤 4）为目标域名重新 walk 规则并替换 `request->domain_rule`
  （`src/dns_server/cname.c:130-178`），其后的 SOA/address/HTTPS/hosts 用的是
  **目标域名**的规则；主改写（步骤 13）才创建子请求（`cname.c:180-286`，子请求创建在 211）。
  静态地址并不必然优先于 CNAME。
- 本地记录（HTTPS/SRV/TXT）是 qtype 定向的短路：只有请求类型等于记录类型才生效。

---

## 3. 16 个 action 的依赖矩阵

列说明：**阶段**=动作在 DAG 中的位置；**终止**=是否结束主路径；**前置**=必须满足的条件；
**后继**=它会影响/允许哪些动作。

| # | action | 配置指令 | 语义 | 阶段 | 前置依赖 | 终止 | qtype | 后续影响 |
|---|---|---|---|---|---|---|---|---|
| 1 | ADDRESS_IPV4 | `address /d/1.2.3.4` | 静态 A 应答 | answer | match；qtype=A；未被 `-4`/`-` 忽略 | **是** | A | TTL 可改写；ipset/nftset 可入集；不得有 route/server |
| 2 | ADDRESS_IPV6 | `address /d/2001:db8::1` | 静态 AAAA 应答 | answer | match；qtype=AAAA；未被 `-6`/`-` 忽略 | **是** | AAAA | 同上 |
| 3 | NAMESERVER | `nameserver /d/group` | 选择上游规则组 | route | match 后无更早终止；cache 命中时仍参与缓存键 | 否 | 任意 | 决定 upstream 集合 |
| 4 | CHECKSPEED | `domain-rules -speed-check-mode` | 上游结果优选方式 | query 参数 | 真正发起上游查询 | 否 | 任意 | 影响 answer 选 IP |
| 5 | IPSET | `ipset /d/name` | 应答 IP 入 ipset（双栈） | post | answer 已产生 IP；未被 `-` 抑制 | 否 | A/AAAA | 挂在 answer 之后 |
| 6 | NFTSET_IP | `nftset /d/#4:...` | A 应答 IP 入 nftset | post | 同上，且地址族=v4 | 否 | A | 同上 |
| 7 | IPSET_IPV4 | `ipset /d/#4:name` | A 应答 IP 入 ipset | post | 同上，且地址族=v4 | 否 | A | 同上 |
| 8 | GROUP | `domain-rules -g group` | 切换规则组上下文 | pre-match | 源组中该域名命中 GROUP 规则 | 否 | 任意 | 改变匹配集合本身，其后 action 都来自新组 |
| 9 | NFTSET_IP6 | `nftset /d/#6:...` | AAAA 应答 IP 入 nftset | post | answer 有 v6 IP | 否 | AAAA | 挂在 answer 之后 |
| 10 | IPSET_IPV6 | `ipset /d/#6:name` | AAAA 应答 IP 入 ipset | post | answer 有 v6 IP | 否 | AAAA | 同上 |
| 11 | HTTPS | `https-record /d/...` | 本地 HTTPS/SVCB 记录 | answer | qtype=HTTPS；记录 enable | **是** | HTTPS | 可带 ipv4/ipv6 hint，仍属本地应答 |
| 12 | SRV | `srv-record /d/...` | 本地 SRV 记录 | answer | qtype=SRV | **是** | SRV | 无上游查询 |
| 13 | RESPONSE_MODE | `domain-rules -r` | 上游结果选择策略 | query 参数 | 真正发起上游查询 | 否 | 任意 | 影响 answer 选择 |
| 14 | CNAME | `cname /d/target` | 改写域名并 fork 子查询 | rewrite | 非终止路径；`cname-ignore` 未置位 | 否 | 任意 | 生成新的子请求根节点 |
| 15 | TTL | `domain-rules -rr-ttl` | 改写最终应答 TTL | answer 后置 | 已产生最终应答（本地/缓存/上游均可） | 否 | 任意 | 对 answer 的变换，不是独立分支 |
| 16 | TXT | `txt-record /d/...` | 本地 TXT 记录 | answer | qtype=TXT | **是** | TXT | 无上游查询 |

### 3.1 短路优先级（互斥的终止动作）

先命中先返回，后者不再执行：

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

任何一步终止后，nameserver 路由、speed-check、response-mode、cache、上游查询、cname
都不再出现；TTL 与 ipset/nftset 是否生效取决于该终止动作是否产出了应答数据
（SOA/TXT/SRV 无 IP，入集自动跳过；ADDRESS/hosts/cache/上游有 IP 则可入集）。

### 3.2 依赖关系图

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

1. 除 GROUP 外，所有 action 依赖 `match`（规则 walk 结果）。
2. GROUP 是 `match` 的前置上下文，自身不出现在新组的 match 汇总里。
3. 终止型 action 之间互斥，按 3.1 的优先级短路。
4. `nameserver` / `check-speed` / `response-mode` 只在确实进入查询路径时出现。
5. `cname` 只出现在非终止路径上，改写后 fork 一个新的 `match` 子图。
6. `ttl` 是对 answer 的变换；`ipset`/`nftset` 是 answer 之后的副作用，
   SOA/TXT/SRV 无 IP 时不产生入集节点。

---

## 4. 目标 DAG 模型

### 4.1 节点

| 节点 | 来源 | 说明 |
|---|---|---|
| `origin` | domain | 根 |
| `context` | GROUP | 组切换，标注 from→to；可选 |
| `match` | 规则 walk | 汇总 actions；不作为可点击分支 |
| `action` | 决策类 action | nameserver / speed-check-mode / response-mode / cname |
| `answer` | 终止型应答或聚合结果 | 标注来源：address / soa / local-record / hosts / cache / upstream |
| `server` | 实际上游查询 | 属性：role=primary/fallback、state=answered/error/timeout/cancelled |
| `post` | ttl / ipset / nftset | 必须是 answer 的子节点 |

### 4.2 边与顺序

```
origin → context? → match → [cname → match]* → nameserver? → server* → answer → post*
                              └→ 终止型 action → answer(来源) → post*（仅当有 IP）
```

### 4.3 服务器节点状态

- `answered`：有应答（含 rcode）。
- `error`：发送/解析错误。
- `timeout`：已发送、窗口内无应答。
- `cancelled`：同组已有应答，本轮被取消（不画 timeout）。
- `not-queried`：fallback 未进入轮次（不生成节点，或折叠为汇总）。

### 4.4 事件契约

每条事件显式携带：

```
phase      : match | action | route | query | answer | response | post | done
action     : 16 actions + 伪 action
role       : match | terminal | decision | modifier | server | answer | post
qtype      : 该事件适用的查询类型（0=任意）
parent     : 依赖的事件序号（DAG 直接建边，不再靠前端启发式）
state      : 仅 server 事件（answered/error/timeout/cancelled）
terminate  : 只由 role=terminal 事件置 1
```

`role` 由核心按 stage/action 统一判定（`rule_trace.c:133-162`）：`match`→match，
`post`/`response`→post（`ttl` 的 stage 写作 `response`），`done`→answer，
action=`server`→server，终止型 action→terminal，`nameserver`/`cname`→decision，
其余（flags、speed-check、response-mode）为 modifier。

`qtype` 目前由 chain 级的 `query_qtype` 统一携带，尚未逐事件下发。

---

## 5. 逐 action 的期望 DAG（验收标准）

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
| TTL | `answer → ttl`（变换边） | 无应答时出现 |
| address (#/#4/#6) | `match → address → answer(SOA)` | route、server、ipset/nftset |

---

## 6. 附：16 类规则的最小验证矩阵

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
