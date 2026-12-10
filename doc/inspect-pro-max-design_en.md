# An Observation on SmartDNS Domain Rules: From the Slot Model to Action Abstraction

## Origin: A Question Hard to Answer

While building a rule inspector in my own fork, I ran into a question that sounds simple:

**"What will actually happen to this domain in the end?"** — Which upstream group does it go
to? Will it be short-circuited by an address rule? Is speed-testing still done? Is the A
record disabled? Do the resolved IPs go into an ipset afterwards?

To answer it, I needed to gather the decisions scattered across the various stages of request
processing. After reading through the code, I found this is not easy to do in the current
structure. The reason is not complicated — there is no unified concept called an "action" in
the SmartDNS rule system. This article records the status quo I saw, its causes, and some
attempts in my fork, for discussion.
> 中文版见 [inspect-pro-max-design.md](inspect-pro-max-design.md)。

## Status Quo: 18 Slots

SmartDNS stores domain rules in an array split into slots by type, with 18 slots in total
(`enum domain_rule`): FLAGS, ADDRESS_IPV4, ADDRESS_IPV6, NAMESERVER, CHECKSPEED, IPSET,
NFTSET_IP, IPSET_IPV4, GROUP, NFTSET_IP6, IPSET_IPV6, HTTPS, SRV, RESPONSE_MODE, CNAME, TTL,
NAME, TXT.

The order of the slots clearly shows the marks of evolution — NFTSET sits in the middle of
IPSET, GROUP is wedged between the set-type rules, HTTPS/SRV were added after the new record
types became common. This is very common in long-lived projects: features are added one by one
with demand, and each type has its own independent data structure and handling logic.

During request processing, the core first does an ART tree traversal, taking the nearest match
per type and filling the match result in one pass (this step is table-driven, with good
efficiency and structure). After that, each processing stage takes the slots it cares about
separately: just the direct index accesses number 20, spread across files like rules.c, soa.c,
cname.c, request.c, and address.c, with speed-testing and set-insertion having their own access
points. Each stage decides and executes independently — and that is exactly the problem:
**no single place can summarize all the behaviour of one domain**.

## One Perspective: Nouns and Verbs

My own take is that this model is organized by "nouns": address is an address field, nameserver
is a server field, ipset is a set field — each mapping to a kind of config data.

But what actually happens at runtime is "verbs": the actual effect of address is "answer
directly", nameserver is "forward to a group to look up", `#4` is "cancel A resolution", ipset
is "add the result to a set", the speed-check mode is "use a different selection method". What
a domain hits is usually not one rule but **a set of stackable actions**. A config organized by
nouns, to answer questions at the verb level, requires someone to re-summarize the decisions of
each stage — that is where the difficulty of building an inspector comes from.

Worth noting, the unified directive `domain-rules /domain/ -a … -n …` has already taken a step
in syntax toward "one rule, multiple parameters", except that after parsing the parameters are
still split into the various slots for storage and execution. If this step were completed, a
rule could be modeled as "match + action list", and many things would fall into place.

## The dnsmasq Lineage

This directive style has a historical source. SmartDNS's domain directives clearly correspond
to dnsmasq:

| dnsmasq | SmartDNS |
|---|---|
| `server=/domain/upstream` | `nameserver /domain/group` |
| `address=/domain/IP` | `address /domain/IP` (with extended `#`, `-`, `#4`, `#6` semantics) |
| `ipset=/domain/set` | `ipset /domain/set` |
| `cname=alias,target` | cname rule |
| `srv-host` / `txt-record` | SRV / TXT rules |

SmartDNS was mainly aimed at dnsmasq's user base when it was born, so following its
configuration habits to lower migration cost was a natural choice, and its query engine
(concurrent queries, speed-based selection) is genuinely its own innovation. What I want to
point out here is only that: while the directive style was carried over, the organizing method
of "one feature, one directive; one directive, handled independently" was inherited along with
it, and to this day it is still how new features are extended — a new record type appears, and a
new slot and a new directive are added. This keeps configuration habits consistent, which is
friendly to users; the cost is that rules were never consolidated into a unified model.

Local resolution is an example that illustrates this inherited influence. dnsmasq can resolve
local hostnames because it is itself a DHCP server, and lease data is its own. SmartDNS has no
DHCP component, so to implement the same feature it can only read the lease files of dnsmasq or
odhcpd — the feature form is the same, but the data source is external, which is why it needs
extra adaptation on local resolution and is relatively fragile.

## Some Concrete Difficulties It Brings

This is not an aesthetic issue; it becomes concrete engineering difficulty in several places:

- **Observability**: without a unified action model, a complete rule check is hard to
  implement — there is no way to fully explain to the user how a domain will be handled. During
  troubleshooting one relies more on checking logs item by item, which is one reason why
  questions like "why didn't my rule take effect" recur in the community.
- **Hot reload**: there are many implicit agreements between rules and their consumption
  points, making a whole-table swap at runtime hard to land; in practice it is mostly solved by
  editing files and restarting the service.
- **Order by convention**: the slots themselves are unordered; priorities like ADDRESS before
  NAMESERVER can only be expressed in the decision order at each place, and multiple places
  need to be kept consistent during maintenance.

These difficulties are understandable trade-offs in a project with a large installed base:
stability first, and any structural adjustment must yield to not affecting production. I record
them in the hope that those building similar systems later will have one more reference early on.

## My Attempts in the Fork

SmartDNS Pro Max did not change upstream's query engine; it only added some supplements at the
rule layer, for reference:

1. **Diagnostics**: `check-domain-rule` can look up the actual exit of a domain; the resolve
   chain can issue real queries (optionally clearing the cache or asking all upstreams), and
   report per-server results. First make the system's behaviour inspectable.
2. **Two-way plugin calls**: upstream's plugin interface is mainly event notifications (query
   complete, log, audit); in the fork a plugin can call back into core capabilities, such as
   clearing the cache and running rule diagnostics, making it easy for the UI to cooperate with
   the core.
3. **Next step: trace**: tag a traced request with a trace ID, and each consumption point
   appends an event (stage, action, matched rule name, parameters) when it actually executes a
   directive; the inspector outputs the action chain of how this domain actually ran through.
   What you get this way is an execution fact rather than an inferred result, and it also
   accumulates real data for eventually compiling rules into an execution table. The rule-name
   slot is already reserved (with automatic naming and uniqueness validation); once custom
   naming is supported, each event can correspond to the exact rule the user wrote.

These are all still explorations, not a standard answer.

## Conclusion

SmartDNS is a mature work in query engine and performance; this article only targets how the
domain-rule layer is organized, proposing a direction for discussion: **view rules not as
"data slotted by type" but as "a set of actions to execute after a match"**. With this
abstraction, observability, hot reload, and rule visualization all become much easier.

If the author and community have different views, or upstream already has plans I have not
noticed, corrections are welcome. I also hope this record has some reference value for others
building DNS rule systems.

> **Follow-up and extensions**: the trace described in this article has landed in phase 1; the
> measured record is in the implementation notes below. The semantics, timing, and dependencies
> of the action chain have been organized into the
> [Rule Inspect DAG Model](smartdns-rule-inspect-dag_en.md). The phase-2 design — starting from
> the execution truth obtained by trace and formally compiling rules into an execution table —
> the three engines of parse / match / action, full-text regex, and compile-time expansion of
> geosite — is a separate document:
> [SmartDNS NexT Phase 2 Plan](smartdns-next-design_en.md).

---

## Implementation Notes (feature/inspect-pro-max, Phase 1)

The approach settled by the design discussion has landed as the phase-1 implementation: tag the
request with a trace, have consumption points append events when they actually execute, and let
the inspector output the complete action chain.

- **Core module**: `src/dns_server/rule_trace.{h,c}` — a reference-counted trace object (trace
  ID + ordered event buffer, thread-safe, de-duplicates identical events, capped at 48);
  `dns_request` gains a `trace` field, so an untraced request has only one NULL check at each
  instrumented point; sub-requests (cname/dns64/dualstack) inherit the parent request's trace
  when created. The event structure later gained `role` / `parent` / `state`, with the core
  directly providing the DAG structure, so the rendering layer no longer infers it from linear
  order (see the [Rule Inspect DAG Model](smartdns-rule-inspect-dag_en.md)).
- **Instrumented points**: rule walk summary (match), flags (SOA return / ignore drop / no-cache
  and other modifier bits), address short-circuit answer, cname rewrite, speed-check mode,
  response-mode, TTL rule, ipset/nftset insertion after response, hosts file answer, cache
  answer, final reply (done). `route` (nameserver) and speed-check / response-mode are only
  recorded on a cache miss when the query is certain to go upstream; they never appear in the
  trace of a terminating answer.
- **Entry points**:
  - C API: `dns_server_trace_domain(domain, qtype, chain, clear_cache, query_all_servers)`
    (called while the server is running; internally injects a real request through the query
    pipeline and writes results into chain);
  - CLI: `smartdns -c <conf> --check-domain-rule <domain> [--check-record-type AAAA] [--clear-cache] [--query-all-servers]`
    (does not bind a listening port, so it can coexist with a running instance). The `RESULT:`
    section (rules, server groups, per-server replies, final result) and the `TRACE:` section
    come from the same real query and share `dns_server_trace_domain()` with the WebUI, so they
    support all upstream types UDP / TCP / TLS / HTTPS / QUIC / HTTP3, and the behaviour never
    diverges from the runtime or WebUI; the async pipeline does not report per-upstream
    round-trip time, so per-server results carry no ms.
  - WebUI API: `GET /api/config/check-domain-rule?domain=<domain>&qtype=A&clear_cache=1&query_all_servers=1`
    returns a `trace_events` array; the `trace` parameter is retained only for compatibility
    with the old frontend and no longer has any effect.
- **Validation** (local, TCP-simulated upstream): address short-circuit, #4 SOA, ignore drop,
  nameserver group routing, full cname rewrite chain, speed-check none, rr-ttl, ipset insertion
  all output the expected action chain; the normal daemon query path regresses normally.
- **Follow-up**: the frontend now renders the DAG by `role`/`parent`; HTTPS/SRV/TXT have the
  `[answer]` event added. See the [SmartDNS NexT Phase 2 Plan](smartdns-next-design_en.md) for
  the phase-2 design of formally compiling rules into an execution table.

### Note: One Query Produces Only One Response Packet

"Per-server real query" is easily read as each upstream returning a packet to the client — that
is not the case: a traced query sends only **one** response packet to the client, and
`response-mode` decides who produces that packet and when; the replies from the other upstreams
are only used for speed-testing, writing the cache, or completing the trace.

- `first-ping`: in `speed_check.c`, once the first ping of the first upstream succeeds it calls
  `_dns_server_request_complete()`, and the remaining pings no longer reply;
- `fastest-ip`: after speed-testing completes, the IP with the smallest RTT is taken, may end
  early once a threshold is met, with an overall cap of `DNS_REQUEST_MAX_TIMEOUT` (950ms);
- `fastest-response`: as soon as the first upstream replies, `_dns_server_reply_passthrough()`
  replies directly and clears `ip_map`, then continues speed-testing, with later results only
  going into the cache.

The `dns_request->notified` atomic gate (`request.c`, `context.c`) guarantees the response is
not sent twice. In the trace, late upstream replies only merge into the fan-out (a
`DNS_TRACE_QUERY_GRACE_MS` = 300ms grace), so the inspector can list "servers that came back
later", while the client in fact receives only the first packet.

The inspector's input is entirely decided by the config and the check parameters:
`--check-record-type` decides qtype, `--clear-cache` decides whether to first clear the domain
from the cache and re-query, `--query-all-servers` decides whether to also ask the fallback
group and not write the cache. CLI and WebUI pass the same parameter set and go through the
same `dns_server_trace_domain()`, so the timing and final reply they see match the runtime.

### Note: Measuring All 18 Rule Slots (2026-12-04)

For all 18 `enum domain_rule` slots, a config was constructed and the trace actually run one by
one: 17 have a complete match + trigger event; the three local record types HTTPS / SRV / TXT
had only the match summary in phase 1 and no trigger event, and this round added the `[answer]`
event in `_dns_server_process_https_svcb` / `_dns_server_process_srv` /
`_dns_server_process_txt`. The GROUP slot is partially covered: its semantics are switching the
config-group context, and rule collection happens after the switch, so it cannot list itself in
the summary, but its effect (in-group rule answers, route showing the target group) is fully
visible.

Terminology unification (settled on the evening of 2026-12-04): the 18 rule types are
uniformly called **action** in this document and in trace output — they are essentially actions,
not config items. Code identifiers (`enum domain_rule`) are shared with upstream and are not
renamed; the old inspector's `enum domain_rule_action` (NONE/ADDRESS/NAMESERVER) is called the
"main action" in prose to avoid confusion with the 18 actions. The trace's match event label has
changed from `slots:` to `actions:`.

### Note: There Is No flag in the Trace (Evening of 2026-12-04)

Continuing to ask where FLAGS comes from, I counted how upstream defines behaviour: three
coexist. Behaviour with data occupies a slot struct; boolean behaviour is stuffed into the
`DOMAIN_RULE_FLAGS` bitmask (24 bits, plus an `is_flag_set` mask to distinguish "not set" from
"set to no"); and a class of behaviour hides in directive magic values (`address`'s `#` / `-`,
`ipset`'s `-`, `https-record`'s `#` / `-`). The same semantics is encoded in many places:
returning SOA has four spellings (`#`, `#4`, `#6` and https-record's `#`) and three flag bits;
ignore is scattered across the `-` of address, ipset, nftset, nameserver, and cname, consumed by
code in different files respectively.

The root is modeling: the model has only nouns — data attached to a domain (an address, a group
name, a set name) — and no verbs. Behaviour is never defined as a first-class object; it can
only emerge when each consumption point interprets the data on the spot. When a new behaviour
arrives, if it has data it opens a slot, if it has no data it stuffs a flag bit, and if it is
too lazy to add syntax it stuffs a magic value — both flags and magic values are patches that
grew after the model was missing.

Inspect's handling: the trace output introduces no flag concept; all behaviour is an action. The
FLAGS slot is expanded in the match summary into each action it actually sets: toggle bits are
presented by directive name (`--no-cache`, `--no-serve-expired`, `--enable-cache`,
`--no-ip-alias`, `--no-ignore-ip`, `--dualstack-ip-selection`), value-encoding bits are presented
by the behaviour they produce (`soa`, `ignore`, `ipset-ignore`, etc.); the event stage name in
the pre_process phase changes from `flags` to `action`. What you see in the output is only
actions, and they correspond one-to-one with the directives written in the config file. `--name`
similarly is not an action: it merely signs the rule, and has been removed from the actions list
(each event's `rule=` field stays); it has also been renamed to `--rule-name`, to avoid clashing
with the `--name` of the four directives domain-set / ip-set / geosite / proxy-server (which name
sets, data sources, and proxies) — same name, different meaning.

## Note: Instrumentation Completion and DAG Terminal Rendering (Late Night of 2026-12-04)

Instrumentation completion (commit fd24778a):

- **Upstream fan-out**: `dns_server_resolve_callback` records a `[query] server` event for each
  upstream reply (address:port + rcode), and an error on query failure — concurrent querying
  within a group is visible in the trace for the first time;
- **`--dualstack-ip-selection`**: records an event when the rule enables it; also records when
  explicitly written as no to disable it (going through the is_flag_set path — recording only
  "enabled" would miss half the semantics);
- **`--no-ignore-ip`**: records an event when overriding an ignore-ip rule (controlled
  experiment: with the same config, a domain with this flag keeps the answer IPs, one without it
  is ignored);
- **`cname-ignore`**: both CNAME_IGN early-exit points in cname.c record;
- **`ipset-ignore` / `nftset-ignore`**: records a `[post]` event when `-` suppresses insertion in
  the post context.

Deliberately not instrumented (with reasons): filtering in the rule-collection phase (its effect
is already named in the match's actions list, and collection happens before the match event, so
instrumenting it would disturb the narrative order); `DOMAIN_FLAG_SMARTDNS_DOMAIN` (an internal
marker, not a user action); the cache event already exists in phase 1, but is only reachable in
the resident process (a one-shot CLI process's cache is necessarily empty), belonging to
"instrumented, pending WebUI-scenario verification".

The presentation was finalized as a DAG (the user rejected a linear call chain: a chain would
draw side effects like ipset as a link in the main chain, which is semantically wrong). CLI and
WebUI share one graph model (the DOT derivation rules from commit ad7deda8 were extended into a
node/edge model): the main path advances by cursor order; post actions are branches that do not
advance the cursor; upstream replies are a fan-out that merges into answer; cname forks a new
root for a sub-request; processing triggered by a particular upstream reply (such as
--no-ignore-ip) hangs under that reply and does not occupy the main path.

CLI terminal rendering (string drawing): a top-down layered box diagram with Unicode line
frames. The main path sits in lane 0 and is centered on the lane axis (ensuring vertical lines
land exactly on box centers); branch nodes stack one by one in lane 1, drawn out from the parent
node via elbow connections, with upstream replies merging back into answer; boxes occlude lines
passing behind them. Measured samples: set (branch + merge), alias (cname chain), tcprouted
dual-upstream fan-out, noign's two-level branch (--no-ignore-ip hangs under the server reply),
soa terminating chain, flags multi-action main path — all render correctly.

(Later finalized: `role`/`parent`/`state` are provided directly by the core, and the rendering
layer no longer maintains a main-path cursor; late replies from concurrent upstreams also merge
into the same answer via the parent pointer. See the [Rule Inspect DAG Model](smartdns-rule-inspect-dag_en.md).)

Also noted: an ASan re-check found a 272-byte leak in `_new_dns_rule_ext`
(dns_conf/domain_rule.c:508), which is config parsing not being freed when the one-shot CLI
process exits, unrelated to this change (it reproduces with the pre-change config too), and out
of scope here.
