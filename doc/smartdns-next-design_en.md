# SmartDNS NexT (working title) Phase 2 Plan: Parse / Match / Action Engines

> Phase 1 (Inspect Pro Max) proved one thing with dynamic tracing: the full behaviour of a
> request after going through the domain rules can be faithfully recorded as a series of
> phase-triggered actions — 16 actions (of which group is a context switch) + name (metadata
> signature, not an action). The task of phase 2 is to turn this "truth observed after the
> fact" into a "structure compiled in advance": rules are no longer polled slot by slot from
> 20 consumption points, but first compiled into an execution plan and then executed by a
> single executor. This document only concerns the decision layer; packet codec, cache, and
> upstream clients are not the problem and stay untouched.
> 中文版见 [smartdns-next-design.md](smartdns-next-design.md)。

## Overview

```
config files / domain-set / geosite.dat
        │
        ▼
┌──────────────┐   immutable rule snapshot   ┌──────────────┐   execution plan   ┌──────────────┐
│  parse engine │ ───────────────▶ │  match engine │ ───────────▶ │  action engine │
│ parse+compile │   (snapshot)     │ match once   │  (plan)     │ execute      │
└──────────────┘                  └──────────────┘               └──────────────┘
                                                                      │
                                                              execution event stream (= phase-1 trace)
```

The three engines communicate only through immutable data structures: snapshot, hit set,
execution plan. Any layer can be replaced and tested independently; the trace is not external
instrumentation but the action engine's own execution log.

## 1. Parse Engine: Semantic Normalization Done at the Boundary

Responsibility: compile every input source into one immutable **rule snapshot**, so that at
runtime the system no longer touches raw text or raw formats.

- **Inputs**: the existing config files (the dnsmasq-lineage directive syntax stays
  compatible), domain-set / ip-set files, geosite.dat (see section 5).
- **Semantic normalization**: upstream defines the same behaviour in three ways — slot
  structs, a 24-bit flag bitmask, and directive magic values (`address #/-`, `ipset -`,
  `https-record #`, etc.). All three are translated at parse time into explicit action
  descriptors; the rest of the system never sees a magic value and never needs to know a flag
  bit exists. "Same meaning, many encodings" dies at the parse boundary.
- **Rule identity**: each rule obtains a stable name at parse time (a user-supplied
  `--rule-name` takes precedence, otherwise an auto name `drn-N`), and records its source
  (file + line number). The phase-1 trace signature, error localization, and whole-batch
  rejection of duplicate names all build on this identity.
- **All-or-nothing**: a batch of rules either compiles successfully into the snapshot as a
  whole, or is rejected as a whole with an error carrying the rule name and position — there
  is no half-loaded state.
- **Snapshot and hot reload**: the snapshot is immutable and carries a version number. Hot
  reload = compile a new snapshot from new inputs + atomically swap the table, while in-flight
  requests finish with the old snapshot — reusing exactly the approach already proven for
  geosite in the fork (build a new ART tree on the side + atomic switch). The main config and
  dynamic rule files take the same path, so "changing rules requires a restart" ends here.

## 2. Match Engine: One Traversal, the Full Hit Set

Responsibility: evaluate once for (domain, qtype) and return **all** matched rules and their
priority order, not a fragment of some slot.

- **Unified matchers**: exact, suffix (domain tree), keyword, **full regex**, and geosite
  category references are all the same kind of pluggable matcher in the engine's eyes,
  registered into one index. The actions list in the phase-1 trace's match event is the
  projection of this hit set.
- **Layered index**: the vast majority of rules are suffix matches going through the domain
  tree (ART) at O(label count); regex rules are not scanned linearly one by one — at parse
  time a mandatory literal (prefix/substring/suffix) is extracted from the regex, the literal
  index first narrows down a candidate set, and only candidates run full regex evaluation.
- **Explicit priority definition**: the order when multiple rules hit is defined in one place:
  exact > longest suffix > regex > keyword, with ties broken by declaration order. The order
  is a rule written into the engine, no longer an emergent result of 20 consumption points
  racing each other.

### Full Regex Engine

- **Selection principle: linear-time guarantee over syntactic sugar.** Use an automaton-based
  engine (RE2 / Rust regex class), where patterns are compiled into automata at parse time,
  worst-case cost is linear in input length, and **there is no backtracking blow-up**;
  PCRE's full syntax with backtracking (backreferences, etc.) does not enter the hot path —
  DNS is a per-packet hot path, and one malicious or fat-fingered pattern must not take down
  the whole service.
- **Compile-time validation**: an invalid pattern errors at parse time (with the rule name),
  not left to runtime; the automaton size is capped, rejecting over-limit patterns with a
  stated reason.
- **Cost observability**: each regex rule keeps hit counts and evaluation-time statistics,
  surfaced in the trace and admin panel — which pattern is expensive is visible at a glance
  instead of guessed.
- **Same origin as geosite regex**: regex entries in geosite categories are expanded into the
  same automaton pool (see section 5); hand-written and data-file regexes are the same kind of
  object downstream, with the same statistics and the same trace presentation.

## 3. Action Engine: Plan First, Single Executor

Responsibility: compile the hit set into an **execution plan** (an ordered action list), then
have a single executor run it by phase.

- **Action is a first-class citizen**: each action type declares, in the registry, its phase
  (pre / route / query / answer / post), parameter structure, whether it terminates, and what
  side effects it has. The 16 behavioural actions measured in phase 1 form the initial
  registry; group is a context-switch descriptor and name is metadata — neither is an action.
- **Phases are the phase-1 stage vocabulary**: match → action (pre-processing) → route →
  query (upstream fan-out) → answer → post (side effects) → done. The plan is finalized before
  execution starts, and no longer reads rules mid-execution — completely separated from
  "poll slot by slot, decide on the spot at each consumption point".
- **Side effects are part of the plan**: post actions such as ipset/nftset insertion and
  address-list sync are explicitly listed as branches in the plan, separate from the main
  answer path — the "dashed branch" drawing in the phase-1 DAG is the direct projection of the
  plan structure.
- **Native trace**: the executor emits the phase-1-defined event (stage/action/rule/detail)
  every time it executes an action. The inspector no longer needs instrumentation; it reads
  the execution log, and "plan vs actual" can be reconciled item by item — this is the natural
  form of the phase-1 inspector in phase 2.
- **Extension model**: adding a capability = adding one action descriptor + one handler to the
  registry; no new slot, no scattering consumption points across 5 files. External
  capabilities (RouterOS address-list sync, etc.) plug in as post-phase actions over the
  existing plugin ABI — DNS only makes decisions and hands execution to external systems, in
  line with the layered blueprint.

## 4. Interpretation of geosite: a Compile-time Data Source, Not a Runtime Format

geosite.dat is the v2ray-family domain category data: a protobuf container holding several
categories (`cn`, `geolocation-!cn`, `category-ads-all`, etc.), where each entry has a type —
plain (suffix domain), keyword, regex, or full (exact) — and may carry attribute tags (such as
`@cn`).

In NexT, geosite's role is **an input adapter for the parse engine**:

- When the config references a category, the parse phase **expands** that category into
  ordinary matchers entering the match engine's index: plain → domain tree, full → exact table,
  keyword → keyword matcher, regex → regex automaton pool; attribute tags act as filters during
  expansion. The expanded output is indistinguishable from hand-written rules.
- The query path **never touches protobuf** and is unaware of the existence of categories — it
  only faces the unified index.
- Category update = re-expand + atomic swap to a new snapshot, the same channel as rule hot
  reload; the dat file is judged changed by hash, and is not recompiled when unchanged.
- Only referenced categories are expanded, never a full load — the full geosite set is on the
  order of a hundred thousand entries, and a full expansion costs both memory and startup time;
  the cost of expansion is honestly present, mitigated by "expand on reference + share
  automata", not by pretending it does not exist.

The benefit of doing it this way is a clean boundary: geosite is only a **data-supply format**,
not an architectural concept. Upstream rejected it back then ("will not support specific-format
data") — what it rejected was the format; NexT accepts it precisely because the parse engine
keeps the format outside the boundary.

## 5. Comparison with the Slot Model

| Dimension | Upstream slot model | NexT three engines |
|---|---|---|
| Behaviour definition | slot structs / flag bitmask / magic values, three coexisting | normalized into action descriptors at parse time, one |
| Rule consumption | ~20 consumption points scattered across 5 files, polling slot by slot | a single executor runs the compiled plan |
| Hit semantics | each traversal only early-returns one "main action" | one traversal gets the full hit set, priority defined in one place |
| Observability | after-the-fact instrumentation, invisible if incomplete | execution log is the trace, plan reconcilable with actual |
| Regex | unsupported (issue open for years) | first-class, linear-time guarantee, cost observable |
| geosite | explicitly rejected | expanded into ordinary matchers at parse time, invisible at runtime |
| Applying rule changes | restart (~740ms interruption) | atomic swap to a new snapshot, in-flight requests unaffected |
| Adding a capability | add a slot + modify multiple consumption points | register one action + one handler |

## 6. Rollout Phases (strangler pattern, each step independently deliverable and reversible)

1. **Compile only, don't switch**: the parse engine goes first, generating an execution-plan
   table in parallel alongside the existing slots; the phase-1 inspector switches to reading
   the plan table, doing "plan vs trace" differential reconciliation with real traffic to prove
   the plan is equivalent to current behaviour.
2. **Switch phase by phase**: the action engine takes over execution phase by phase — post
   actions are the most isolated, so switch them first; route next; pre-processing last. Each
   phase switched lets you delete a batch of corresponding consumption points in the slots.
3. **Delete slots**: once no consumption point reads slots anymore, remove the 18-slot
   structure and the flag bitmask, and the parse engine's normalization layer changes from
   "translating old encodings" to "constructing directly".

## 7. Non-goals

- Not rewriting the DNS protocol machine: packet codec, cache, upstream clients, and
  speed-test logic stay as they are.
- Not doing all-in-one: the forwarding plane and firewall sync remain in external systems;
  NexT only outputs decisions and action events.
- Not pursuing a merge with upstream: both the data structures and the execution model are
  incompatible, merging would be self-defeating, and this project evolves independently.

---

*The project name SmartDNS NexT is provisional. The phase-2 scope is limited to the decision
layer, estimated from phase-1 measurements at about a quarter to a third of the code volume,
but covering about 80% of the behavioural complexity — which is exactly why phase 1 trace came
first: truth of execution first, then execution structure.*
