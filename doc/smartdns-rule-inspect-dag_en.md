# SmartDNS Rule Inspect DAG

> Scope: Inspect Pro Max (`rule_trace` + `check-domain-rule` + WebUI DAG) on the
> `feature/geosite` branch.
> Goal: pin down the semantics, execution timing, and dependencies of the 16 actions,
> as the basis for the event contract and DAG rendering.
> 中文版见 [smartdns-rule-inspect-dag.md](smartdns-rule-inspect-dag.md)。

---

## 1. Terminology and Scope

Upstream `enum domain_rule` has 18 slots in total. This document only covers the 16
**behavioural actions** among them:

```
ADDRESS_IPV4  ADDRESS_IPV6  NAMESERVER  CHECKSPEED  IPSET        NFTSET_IP
IPSET_IPV4    GROUP         NFTSET_IP6  IPSET_IPV6  HTTPS        SRV
RESPONSE_MODE CNAME         TTL         TXT
```

The two excluded slots:

- `DOMAIN_RULE_FLAGS`: a 24-bit behaviour mask. In the match summary, the trace expands
  it into pseudo-actions (`address` / `https-record` / `ignore` / `ipset-ignore` /
  `nftset-ignore` / `cname-ignore` / `nameserver-ignore` / `group-ignore` / `--no-cache` /
  `--enable-cache` / `--no-serve-expired` / `--no-ip-alias` /
  `--dualstack-ip-selection` / `--no-ignore-ip` / `smartdns-domain`,
  `src/dns_server/rule_trace.c:63-89`).
  These pseudo-actions change the DAG flow, so they must be included in the dependency analysis.
- `DOMAIN_RULE_NAME`: the rule signature, used only as the `rule=` attribution metadata
  of each event.

Two easily confused syntax points:

- `address /d/#`, `#4`, `#6` are **not** the ADDRESS slot but FLAGS bits
  (`src/dns_conf/address.c:62-81`): `#`=return SOA for all types, `#4`=return SOA for A
  only, `#6`=return SOA for AAAA only. The trace action reuses the config directive name
  `address`, with detail being the config value (`'#'`/`'#4'`/`'#6'`) or a single-family
  note (`no A (IPv6-only)`).
- A bare name in `ipset /d/name`, `nftset /d/name` means **dual-stack**; `#4:`/`#6:` means
  filtering by address family (`src/dns_conf/ipset.c:102,177`, `src/dns_conf/nftset.c:107,208`).

---

## 2. Actual Execution Order

The query entry `_dns_server_do_query()` (`src/dns_server/dns_server.c:341-459`) proceeds in
this order:

| Step | Code location | Possible event | Can terminate |
|---|---|---|---|
| 1. Rule-group context switch | `request.c:1275-1314` | none (GROUP rules themselves are not in the match summary) | no |
| 2. Rule walk + match summary | `dns_server.c:355-358` | `[match] match` | no |
| 3. Load group config, mdns pre-processing | `dns_server.c:362-369` | none | no |
| 4. CNAME pre-rewrite | `dns_server.c:371-373` | none (replaces `request->domain_rule`) | no |
| 5. Special-qtype local records | `request.c:1104-1147` | `[answer] srv/txt` | **yes** |
| 6. FLAGS: ignore / SOA | `rules.c:510-668` | `[action] ignore/--no-*`、`[query] address/https-record` | **yes** (SOA) |
| 7. Static address | `address.c:71-163` | `[query] address answer: ...` | **yes** |
| 8. HTTPS/SVCB local records | `request.c:965-1037` | `[answer] https` | **yes** |
| 9. hosts | `dns_server.c:403-406` | `[query] hosts` | **yes** |
| 10. qtype-related SOA | `dns_server.c:409-411` | `[query] address` | **yes** |
| 11. PTR, cache | `dns_server.c:420-430` | `[query] cache` | **yes** (cache) |
| 12. route + query modifiers | `dns_server.c:432-439` | `[route] nameserver`、`[query] speed-check-mode` / `response-mode` | no |
| 13. Main CNAME rewrite | `dns_server.c:441-448` | `[query] cname` | no (forks a sub-request) |
| 14. Concurrent upstream query | `dns_server.c:450+` | `[query] server ...`, one per server | merges into answer |
| 15. Post-processing | `context.c:580+`、`ipset_nftset.c` | `[post] ipset/nftset` (including per-family missed "skipped") | no |
| 16. Final reply | `dns_server.c:745-751` | `[done] answer` | terminates |

Key facts:

- **route and speed-check/response-mode are only recorded on a cache miss, once the query
  is certain to go to the network** (step 12). So they never appear in the trace of
  address / hosts / local-record / cache hits.
- CNAME works in two stages: the pre-rewrite (step 4) re-walks the rules for the target
  domain and replaces `request->domain_rule` (`src/dns_server/cname.c:130-178`); the
  subsequent SOA/address/HTTPS/hosts use the **target domain's** rules; only the main
  rewrite (step 13) creates a sub-request (`cname.c:180-286`, sub-request created at 211).
  A static address does not necessarily take priority over CNAME.
- Local records (HTTPS/SRV/TXT) are qtype-directed shortcuts: they only take effect when
  the query type equals the record type.

---

## 3. Dependency Matrix of the 16 Actions

Column meaning: **stage**=position in the DAG; **terminate**=whether it ends the main path;
**precondition**=conditions that must hold; **follow-up**=which actions it affects/allows.

| # | action | config directive | semantics | stage | precondition | terminate | qtype | follow-up |
|---|---|---|---|---|---|---|---|---|
| 1 | ADDRESS_IPV4 | `address /d/1.2.3.4` | static A answer | answer | match; qtype=A; not ignored by `-4`/`-` | **yes** | A | TTL can rewrite; ipset/nftset can add; must have no route/server |
| 2 | ADDRESS_IPV6 | `address /d/2001:db8::1` | static AAAA answer | answer | match; qtype=AAAA; not ignored by `-6`/`-` | **yes** | AAAA | same as above |
| 3 | NAMESERVER | `nameserver /d/group` | select upstream rule group | route | no earlier termination after match; still part of cache key on a cache hit | no | any | decides the upstream set |
| 4 | CHECKSPEED | `domain-rules -speed-check-mode` | upstream result selection method | query param | actually initiates an upstream query | no | any | affects which IP answer picks |
| 5 | IPSET | `ipset /d/name` | add answer IPs to ipset (dual-stack) | post | answer already produced IPs; not suppressed by `-` | no | A/AAAA | attached after answer |
| 6 | NFTSET_IP | `nftset /d/#4:...` | add A answer IPs to nftset | post | same as above, and address family=v4 | no | A | same as above |
| 7 | IPSET_IPV4 | `ipset /d/#4:name` | add A answer IPs to ipset | post | same as above, and address family=v4 | no | A | same as above |
| 8 | GROUP | `domain-rules -g group` | switch rule-group context | pre-match | the domain hits a GROUP rule in the source group | no | any | changes the match set itself; subsequent actions all come from the new group |
| 9 | NFTSET_IP6 | `nftset /d/#6:...` | add AAAA answer IPs to nftset | post | answer has v6 IPs | no | AAAA | attached after answer |
| 10 | IPSET_IPV6 | `ipset /d/#6:name` | add AAAA answer IPs to ipset | post | answer has v6 IPs | no | AAAA | same as above |
| 11 | HTTPS | `https-record /d/...` | local HTTPS/SVCB record | answer | qtype=HTTPS; record enabled | **yes** | HTTPS | may carry ipv4/ipv6 hint, still a local answer |
| 12 | SRV | `srv-record /d/...` | local SRV record | answer | qtype=SRV | **yes** | SRV | no upstream query |
| 13 | RESPONSE_MODE | `domain-rules -r` | upstream result selection strategy | query param | actually initiates an upstream query | no | any | affects answer selection |
| 14 | CNAME | `cname /d/target` | rewrite the domain and fork a sub-query | rewrite | non-terminating path; `cname-ignore` not set | no | any | generates a new sub-request root node |
| 15 | TTL | `domain-rules -rr-ttl` | rewrite the final answer's TTL | after answer | a final answer has been produced (local/cache/upstream all fine) | no | any | a transformation of answer, not a separate branch |
| 16 | TXT | `txt-record /d/...` | local TXT record | answer | qtype=TXT | **yes** | TXT | no upstream query |

### 3.1 Short-circuit Priority (mutually exclusive terminating actions)

First hit returns first, the rest are not executed:

```
special-qtype local records (SRV/TXT/SOA/SVCB)
  > FLAGS soa / ignore
    > ADDRESS (A/AAAA)
      > HTTPS local record
        > hosts
          > qtype SOA
            > cache
              > upstream query
```

Once any step terminates, nameserver routing, speed-check, response-mode, cache, upstream
query, and cname no longer appear; whether TTL and ipset/nftset take effect depends on
whether that terminating action produced answer data (SOA/TXT/SRV have no IPs, so adding to
sets is skipped automatically; ADDRESS/hosts/cache/upstream have IPs and can add to sets).

### 3.2 Dependency Graph

```
                     (GROUP: switch rule-group context first)
                              │
domain ──► match(original rules) ─┼─────────────────────────────────────────────┐
                              │                                             │
                    cname pre-rewrite (optional, re-walks rules for the target domain) │
                              │                                             │
        ┌─────────────────────┴─────────────────────┐                       │
        │ terminating actions (first hit by priority) │                      │
        ├─ soa   (# / #4 / #6) ───────────────► answer(SOA)   [terminate]     │
        ├─ srv   (qtype=SRV) ─────────────────► answer(SRV)   [terminate]     │
        ├─ txt   (qtype=TXT) ─────────────────► answer(TXT)   [terminate]     │
        ├─ address-ipv4/ipv6 ─────────────────► answer(IP)    [terminate]     │
        ├─ https (qtype=HTTPS) ───────────────► answer(SVCB)  [terminate]     │
        ├─ hosts ─────────────────────────────► answer        [terminate]     │
        └─ cache ─────────────────────────────► answer        [terminate]     │
                              │                                             │
                              ▼ no termination                               │
                         nameserver(select group) ──► check-speed / response-mode │
                              │                (only effective while querying)   │
                              ▼                                             │
                   upstream concurrent server×N ──► answer ◄──────────────────────┘
                                          │
                                          ├─ ttl      (transformation of answer)
                                          └─ ipset/nftset (add to sets after answer)
```

1. Except for GROUP, all actions depend on `match` (the rule-walk result).
2. GROUP is the pre-context of `match`; it does not itself appear in the new group's match summary.
3. Terminating actions are mutually exclusive and short-circuit by the priority in 3.1.
4. `nameserver` / `check-speed` / `response-mode` only appear when the query path is actually entered.
5. `cname` only appears on non-terminating paths; after rewriting it forks a new `match` subgraph.
6. `ttl` is a transformation of answer; `ipset`/`nftset` are side effects after answer,
   and produce no set-insertion node when SOA/TXT/SRV have no IPs.

---

## 4. Target DAG Model

### 4.1 Nodes

| Node | Source | Description |
|---|---|---|
| `origin` | domain | root |
| `context` | GROUP | group switch, annotated from→to; optional |
| `match` | rule walk | summarizes actions; not a clickable branch |
| `action` | decision-type action | nameserver / speed-check-mode / response-mode / cname |
| `answer` | terminating answer or aggregated result | annotated source: address / soa / local-record / hosts / cache / upstream |
| `server` | actual upstream query | attributes: role=primary/fallback, state=answered/error/timeout/cancelled |
| `post` | ttl / ipset / nftset | must be a child of answer |

### 4.2 Edges and Order

```
origin → context? → match → [cname → match]* → nameserver? → server* → answer → post*
                              └→ terminating action → answer(source) → post* (only when there are IPs)
```

### 4.3 Server Node States

- `answered`: has a reply (including rcode).
- `error`: send/parse error.
- `timeout`: sent, no reply within the window.
- `cancelled`: the group already answered, this round was cancelled (not drawn as timeout).
- `not-queried`: fallback never entered the round (no node generated, or folded into a summary).

### 4.4 Event Contract

Each event explicitly carries:

```
phase      : match | action | route | query | answer | response | post | done
action     : one of 16 actions + pseudo-actions
role       : match | terminal | decision | modifier | server | answer | post
qtype      : the query type this event applies to (0=any)
parent     : the index of the event it depends on (the DAG builds edges directly, no frontend heuristics)
state      : server events only (answered/error/timeout/cancelled)
terminate  : set to 1 only by role=terminal events
```

`role` is determined centrally by the core from stage/action (`rule_trace.c:133-162`): `match`→match,
`post`/`response`→post (`ttl`'s stage is written as `response`), `done`→answer,
action=`server`→server, terminating actions→terminal, `nameserver`/`cname`→decision,
the rest (flags, speed-check, response-mode) are modifier.

`qtype` is currently carried uniformly at the chain level via `query_qtype`, and is not yet
delivered per event.

---

## 5. Expected DAG per Action (Acceptance Criteria)

| action | expected graph | must not appear |
|---|---|---|
| ADDRESS_IPV4/IPV6 | `match → address → answer → (post)` | route, server, cname, cache |
| NAMESERVER | `match → route → server... → answer` | appear when a terminating answer hits |
| CHECKSPEED | `match → ... → speed-check-mode → server...` | appear on address/cache/hosts answers |
| RESPONSE_MODE | `match → ... → response-mode → server...` | appear when there is no upstream query |
| IPSET / IPSET_IPV4 / IPSET_IPV6 | `answer → post ipset` (filtered by family) | appear after a SOA/TXT/SRV answer; appear before answer |
| NFTSET_IP / NFTSET_IP6 | `answer → post nftset` (filtered by family) | same as above |
| GROUP | `context(from→to)` before match | appear inside the match summary |
| HTTPS | `match → https → answer` (qtype=HTTPS) | appear on A/AAAA requests |
| SRV | `match → srv → answer` (qtype=SRV) | appear on other qtypes |
| TXT | `match → txt → answer` (qtype=TXT) | appear on other qtypes |
| CNAME | `cname → (re-walk for target domain) → ... → answer` | appear after being short-circuited by address/SOA; target domain rules not reflected |
| TTL | `answer → ttl` (transformation edge) | appear when there is no answer |
| address (#/#4/#6) | `match → address → answer(SOA)` | route, server, ipset/nftset |

---

## 6. Appendix: Minimal Verification Matrix for the 16 Rule Types

| Category | Sample config | Expected main chain |
|---|---|---|
| ADDRESS v4 | `address /r-addr4.test/1.2.3.4` | match → address → answer |
| ADDRESS v6 | `address /r-addr6.test/2001:db8::1` | match → address → answer |
| NAMESERVER | `nameserver /r-ns.test/g8` | match → route(g8) → server → answer |
| CHECKSPEED | `domain-rules /cdn.jsdelivr.net/ -speed-check-mode none` | match → speed-check-mode(none) → server → answer |
| IPSET dual | `ipset /www.qq.com/set-dual,set-dual6` | ... → answer → ipset×2 |
| IPSET v4/v6 | `ipset /d/#4:set-v4`、`#6:set-v6` | answer → corresponding-family ipset |
| NFTSET v4/v6 | `nftset /d/#4:inet#filter#nft-v4` | answer → nftset |
| GROUP | `domain-rules /r-group.test/ -g g8` | context → match(g8) → route(g8) |
| HTTPS | `https-record /r-https.test/ ...` | match → https → answer |
| SRV | `srv-record /r-srv.test/ ...` | match → srv → answer |
| RESPONSE_MODE | `domain-rules /www.jd.com/ -r fastest-response` | match → response-mode → server |
| CNAME | `cname /r-cname.test/target` | match → cname → subgraph → answer |
| TTL | `domain-rules /www.bing.com/ -rr-ttl 123` | ... → answer → ttl |
| TXT | `txt-record /r-txt.test/hello-smartdns` | match → txt → answer |
| SOA #/#4/#6 | `address /r-soa.test/#4` | match → address → answer(SOA) |
| fallback | `server 223.5.5.5 -fallback` (main server healthy) | main server answers; fallback gets no node |
