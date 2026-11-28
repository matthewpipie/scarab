# REPL_MLP

REPL_MLP (cache replacement policy 9) is LRU plus protection for lines whose misses stalled the core. When a line is filled, REPL_MLP decides once whether its miss stalled the core. If it did, the line is **marked** and gets a boost γ: one value for instruction lines, another for data lines. The replacement mode then decides how the boost protects the line from eviction. With both γ at 0 (the default), REPL_MLP is plain LRU.

This page lists every flag and its values, then the recommended settings and the runs behind them. The flags are defined in `src/memory/memory.param.def`.

## Recommended

```
--mlc_cache_repl_policy 9 --mlp_boost_in_fills 1 --mlp_lin_instr_lambda 64 --mlp_lin_data_lambda 16
```

This runs REPL_MLP at the L2. It protects each marked line for a set number of fills into its set after its last touch: 64 for instruction lines, 16 for data lines. Every other flag stays at its default. The runs behind it are under [Results](#results).

With the countdown (the default replacement mode, which now defaults to `no_revive`), use larger γ:

```
--mlc_cache_repl_policy 9 --mlp_lin_instr_lambda 96 --mlp_lin_data_lambda 24
```

At 64 / 16 the countdown with `no_revive` loses about a quarter of a point to reviving lapsed lines. 96 / 24 wins it back; see [Countdown: `no_revive` and γ](#countdown-no_revive-and-γ). The countdown and fill-counted γ have not yet been compared under the current marking defaults.

## How it works

1. **Marking.** Each fill into the L2 is classified once, when it is filled, whatever the L2's policy (only REPL_MLP, RRIP or SHiP++ with `mlp_rrip_boost`, or Mockingjay with `mlp_mj_boost` acts on the mark; under LRU it feeds the stats and [`mlp_oracle`](#bounds-mlp_oracle)). The LLC marks its fills only when it runs one of those itself.
   - A fill that a load waited on is a data fill. The [data rule](#data-marking) decides whether it is marked.
   - Otherwise, a fill that a demand fetch reached is an instruction fill. The [instruction rule](#instruction-marking) decides whether it is marked.
   - Nothing else is ever marked. That includes data prefetches no load waited on, instruction prefetches no demand fetch reached, store-only requests and writebacks.
2. **Boost.** A marked data line gets `mlp_lin_data_lambda`, a marked instruction line gets `mlp_lin_instr_lambda`, and every other line gets 0. The mark stays with the line until it is evicted. A hit renews the line's protection, but it does not re-decide the mark.
3. **Replacement.** The [replacement mode](#replacement-mode) decides what the boost means. By default it is a countdown measured in fills into the set.

Every input to marking is something the core can see, and none of it reads `off_path`. Wrong-path requests go through the same rules. The rules only check that a stall and an outstanding miss coincided, not that this miss caused the stall.

Under the default flags:

- **A data line is marked** if, between a load merging into its request and the fill, there were at least 16 cycles in which the ROB head was a load waiting on that request, nothing retired, and no op issued to the functional units. Hardware needs a 5-bit saturating counter per MSHR, bumped from the ROB head in cycles the issue stage sent nothing.
- **An instruction line is marked** if a demand fetch reached it, fetch was not resteered away from it while it waited (or a demand fetch reached it again before the fill), and in at least one cycle all of these held:
  - **Fetch was stuck on this line.** Its request was outstanding, fetch and the uop cache delivered no ops, and the icache stage stopped on the miss.
  - **The backend was starved.** Rename passed no ops to the ROB, the ROB was not full, and rename was not stalled on registers.
  - **The ROB head was not a load waiting on memory.**

## Flags

### Turning it on

| Flag | Default | Values |
|---|---|---|
| `mlc_cache_repl_policy` | `0` (LRU) | `9` runs REPL_MLP at the L2 (MLC). `16` to `19` (SRRIP, BRRIP, DRRIP, SHiP) take the boost only with [`mlp_rrip_boost`](#rrip-as-the-base), `26` (SHiP++) only with `mlp_rrip_boost 3`, and `22` (Mockingjay) only with [`mlp_mj_boost`](#mockingjay-as-the-base). |
| `l1_cache_repl_policy` | `0` (LRU) | The same values at the last-level cache, which Scarab calls L1. |

Each cache running REPL_MLP marks its own fills. Every result on this page has REPL_MLP at the L2 only.

### Boost size

| Flag | Type | Default | Values |
|---|---|---|---|
| `mlp_lin_instr_lambda` | float | `0` | γ for marked instruction lines. `0` means no instruction boost. 64 is recommended fill-counted, 96 with the countdown. |
| `mlp_lin_data_lambda` | float | `0` | γ for marked data lines. `0` means no data boost. 16 is recommended fill-counted, 24 with the countdown. 64 (fill-counted) is better on datacenter but worse on every other suite. |

Use values of 0 or more. The unit depends on the mode:

| Mode | Unit of γ | Precision |
|---|---|---|
| Countdown (default) | Fills into the set | Rounded to a tick of p = max(1, round(γ/3)) fills. Any γ below 4.5 protects for 3 fills. |
| Fill-counted (`mlp_boost_in_fills 1`) | Fills into the set | Exact. Fractions are compared as they are. |
| Stack position | LRU stack positions | γ at or above the associativity (16 on `golden_small`'s L2) means a marked line is never evicted while its set holds an unmarked line. |
| RRIP base | Ways (`mlp_rrip_boost 1`), aging steps (`mlp_rrip_boost 2`) or aging rounds (`mlp_rrip_boost 3`, also SHiP++) | Mode 2 truncates γ to an integer. Mode 3 is a countdown: a tick every max(1, round(γ/3)) aging rounds. |
| Mockingjay base (`mlp_mj_boost 1`) | Mockingjay aging steps (8 accesses to the set: hits, fills and bypasses, not writebacks) | As the countdown: a tick every max(1, round(γ/3)) aging steps. |

### Instruction marking

An instruction fill can be marked only if a demand fetch reached it: either a demand fetch created the request, or it merged into a prefetch of the line before the fill. With FDIP on, most marked lines are late prefetches. Four flags decide which of these fills are marked.

A **stuck cycle** is one in which the icache was pointed at the line while its request was outstanding, fetch and the uop cache delivered no ops, and the icache stage stopped on the miss.

**`mlp_instr_mark`** (default `2`) is the base rule.

| Value | Marks |
|---|---|
| `0` | Fills whose share of stuck cycles is above `mlp_lin_instr_thresh` |
| `1` | Every fill a demand fetch reached |
| `2` | The same, minus the ones fetch abandoned: it was resteered away while stuck on the line, and no demand fetch reached the line again before the fill |
| Other | Aborts |

**`mlp_instr_starve`** (default `2`) adds a second test on top of the base rule. It counts the stuck cycles in which the backend also had no useful work, and the fill must have at least `mlp_instr_starve_min` of them. The value sets what "no useful work" means:

| Value | A stuck cycle counts if |
|---|---|
| `0` | Off: no second test, so `mlp_instr_mark` alone decides |
| `1` | The backend was starved: rename passed no ops to the ROB, the ROB was not full, and rename was not stalled on registers |
| `2` | As 1, and the ROB head was not a load waiting on memory |
| `3` | The issue queue was empty |
| `4` | The ROB was empty |
| `5` | At most `topdown_fu_exec_few` functional units were busy (default 0, so none) |
| Other | Aborts |

With `mlp_instr_mark 0`, these counted cycles also replace the stuck cycles in the ratio.

**`mlp_instr_starve_min`** (unsigned, default `1`) is the fewest counted cycles a fill needs. `0` drops the minimum, so `mlp_instr_starve` then only changes the ratio of `mlp_instr_mark 0`. It is ignored when `mlp_instr_starve` is 0.

**`mlp_lin_instr_thresh`** (float, default `0.7`) is used only by `mlp_instr_mark 0`. The window is every cycle the icache was pointed at the line while its request was outstanding. The fill is marked if stuck cycles ÷ window cycles is above the threshold. `0` marks any fill with one stuck cycle, and `1` or more marks nothing.

### Data marking

A data fill is one that at least one load merged into. From the time a load merges into the request until the fill, REPL_MLP keeps these counts for it. An **fu_wait** cycle is one in which at most `topdown_fu_exec_few` functional units were busy and the ROB was not empty.

| Count | Adds, each cycle |
|---|---|
| ROB-head stall cycles | 1 if nothing retired because the ROB head was a load waiting on this request |
| No-issue ROB-head stall cycles | 1 if it is a ROB-head stall cycle and no op issued to the functional units either |
| fu_wait cycles | 1 if it is an fu_wait cycle and at least one load is waiting on this request |
| fu_wait load-cycles | 1 per load waiting on this request, in an fu_wait cycle |
| Window load-cycles | 1 per load waiting on this request |

**`mlp_data_bound`** (default `3`) picks the count that is checked against the minimum:

| Value | Count |
|---|---|
| `0` | fu_wait load-cycles. A request several loads merged into counts faster. |
| `1` | fu_wait cycles, once per request however many loads wait on it |
| `2` | ROB-head stall cycles. Each stall cycle is charged to one request, where fu_wait charges every miss in flight. The default before #42. |
| `3` | No-issue ROB-head stall cycles: the cycles of `2` in which no new work started either |
| Other | Aborts |

**`mlp_data_bound_min`** (unsigned, default `16`): the fill is marked if the count reached this. `0` drops the minimum.

**`mlp_lin_data_thresh`** (float, default `0`): `0` means no ratio test. Above 0, the fill must also have fu_wait load-cycles ÷ window load-cycles above the threshold. `1` or more marks nothing.

**`mlp_data_mark_share`** (flag, default `0`) shares the mark of the miss blocking retirement with every other load miss in flight past the L2. Each cycle that counts toward `mlp_data_bound`, the core checks the request the ROB-head load waits on. If that request has missed the L2, has not been filled into it yet, and its own counts already mark it, every request of the core that a load waits on and that is still waiting in the L2 MSHR file gets a sticky mark. A request with the sticky mark is marked data-bound at its fill, whatever its own counts. Only `mlp_data_bound` 2 and 3 can share; any other value aborts at startup. In hardware this is one broadcast set-bit across the L2 MSHRs that have a load waiting, triggered by the ROB head's MSHR counter.

Useful combinations:

| Flags | Marks |
|---|---|
| None (default) | Fills with at least 16 no-issue ROB-head stall cycles |
| `--mlp_data_bound 2` | Fills with at least 16 ROB-head stall cycles, the default before #42 |
| `--mlp_data_bound 0 --mlp_data_bound_min 0 --mlp_lin_data_thresh 0.7` | The old ratio marking, the default before #35 |
| `--mlp_data_bound_min 0` | Every fill a load waited on |

**`topdown_fu_exec_few`** (unsigned, default `0`, in `src/core.param.def`) sets how many busy functional units still count as "few". It affects `mlp_data_bound` 0 and 1, the data ratio, and `mlp_instr_starve 5`. It is shared with the top-down stats, so changing it also changes `TOPDOWN_EXEC_STALLS_CYCLES`.

### Replacement mode

Two flags pick one of three modes:

| `mlp_boost_in_fills` | `mlp_boost_countdown` | Mode |
|---|---|---|
| `1` | Either | Fill-counted |
| `0` (default) | `1` (default) | Countdown |
| `0` | `0` | Stack position |

How the three modes compare:

| | Countdown (default) | Fill-counted | Stack position |
|---|---|---|---|
| Victim | The least recently used unprotected line | The smallest stamp + γ, ties to the least recently used. The stamp is the set's fill count at the line's last touch. | The smallest LRU stack position (0 = LRU) + γ, ties to the lower way |
| How long a marked line is protected | 2p+1 to 3p fills after its last touch, about ⅔γ to γ | Exactly γ fills after its last touch | Until it is more than γ positions older than some unmarked line |
| If every line in the set is protected | The least recently used line, or with `tiered` the one with the fewest ticks left | The line closest to lapsing | Not applicable |
| A hit on a marked line | Restarts the countdown if it has not lapsed yet (with `no_revive 0`, even after it lapsed) | Restarts protection | Moves it to MRU and keeps γ |
| When protection lapses | The line moves to MRU | The line ranks as if touched at the lapse | Not applicable |
| State beyond LRU and the mark | A 2-bit countdown per line, a fill counter per set. With `no_revive 0` a line must also remember its mark after the countdown lapses. | A fill-count stamp per line, a fill counter per set | None |

In the countdown, a marked line's counter is set to 3 when it is filled, or hit before it lapses. Its set ticks every p fills, and each tick takes 1 off. A line's own fill does not tick it. p depends on the line's own γ, so instruction and data lines tick at different rates.

In stack position mode, a marked line is evicted ahead of an unmarked line only if it is more than γ positions older. If γ is at least the associativity, that never happens. Marked lines then pile up until the whole set is marked, and an instruction line at γi 64 always outranks a data line at γd 16.

**`mlp_boost_in_fills`** (default `0`): `1` selects the fill-counted mode and overrides `mlp_boost_countdown`.

**`mlp_boost_countdown`** (default `1`): `1` selects the countdown, unless `mlp_boost_in_fills` is 1. `0` selects stack position, as long as `mlp_boost_in_fills` is 0.

**`mlp_boost_countdown_tiered`** (default `1`) matters only in the countdown, and only when every line in the set is protected. `1` evicts the line with the fewest ticks left, with ties going to the least recently used. `0` evicts the least recently used line. Ticks are compared, not fills. At γi 64 and γd 16, one instruction tick is 21 fills and one data tick is 5, so tiered is only a rough version of the fill-counted mode's "closest to lapsing".

**`mlp_boost_countdown_no_revive`** (default `1`) matters only in the countdown. It does nothing in the other modes.

- `1` (default): a hit restarts the countdown only if it has not reached 0 yet. A lapsed line stays unprotected until it is evicted and filled again, since a fill always starts the countdown. A countdown of 0 then means "unprotected" for every line, which saves a bit per line. Use γ 96 / 24 with it.
- `0`: every hit on a marked line restarts its countdown, even after it lapsed. The line has to keep its mark after the countdown lapses.

### RRIP as the base

**`mlp_rrip_boost`** (default `0`) applies REPL_MLP's marking and γ to SRRIP, BRRIP, DRRIP or SHiP (replacement policies 16 to 19) instead of LRU, and in mode 3 to SHiP++ (26) too. The replacement mode flags above do nothing here.

| Value | Meaning |
|---|---|
| `0` | Off. The RRIP policies neither mark nor boost. |
| `1` | γ in ways, permanent. The victim is the line with the smallest place in the RRIP eviction order + γ, so marked lines can hold about γ ways of a set however stale they are. The set ages until an unmarked line reaches the distant RRPV. |
| `2` | γ in aging steps, lapsing. A marked line absorbs its first γ aging steps after a fill or hit without its RRPV rising, as if it had been inserted or promoted γ levels lower. |
| `3` | γ in aging rounds, as REPL_MLP's countdown (below). The only mode SHiP++ takes. |

Values above 3 are not checked. They mark lines and count the marking stats, but evict like plain RRIP. SHiP++ refuses modes 1 and 2.

**Mode 3, the countdown.** An aging round is one step of the RRIP victim search's "raise every RRPV in the set by one", which runs when no candidate is at the distant RRPV (3). Those rounds are the clock, instead of fills, and γ is the whole protection in aging rounds.

- **Countdown.** A marked line gets a 2-bit countdown of 3 at its fill, whatever RRPV the policy inserts it at. Every max(1, round(γ/3)) aging rounds of its set decrement it, so it is protected for 2/3 γ to γ aging rounds after its last touch. A hit sets it back to 3 while it is still nonzero (with `mlp_boost_countdown_no_revive 0`, on every hit). SHiP++ restarts it on any hit but a writeback's, as its own hit rules do.
- **Victim.** The policy's victim (the lowest way at RRPV 3, aging the set until there is one) among the lines whose countdown is 0. If every line is protected, among the lines with the lowest countdown, then 2, then 3 (with `mlp_boost_countdown_tiered 0`, among all lines). An aging round inside the search can itself tick a countdown to 0.
- **RRPV.** A protected line's RRPV keeps aging, so when its countdown runs out it is usually at 3 and goes next. **`mlp_rrip_boost_restore_rrpv 1`** instead gives it back the RRPV of its last fill or hit, as if touched then, so it lives a normal RRIP life on top of its protection (close to mode 2).
- **SHiP++.** Every set is boosted, the sampled sets included, so the SHCT learns reuse under the policy that runs. A marked fill the SHCT predicts dead is still protected; `MLC_SHIPPP_BOOST_DISTANT` counts those.

Aging rounds are rarer than fills, and how much rarer depends on the policy: a set with a line already at RRPV 3 evicts it without aging. `MLP_RRIP_AGE_ROUND` counts the rounds, so rounds ÷ fills converts γ to fills. γ 0 is the plain policy. `MLP_COUNTDOWN_*` count the countdowns, as under REPL_MLP.

### Mockingjay as the base

**`mlp_mj_boost`** (default `0`) runs REPL_MLP's countdown on Mockingjay (replacement policy 22, at the L2 or the LLC). The clock is Mockingjay's own aging step, every 8 accesses to the set, instead of a fill, and γ is the whole protection in aging steps, as the countdown's γ is in fills.

- **Countdown.** A marked line gets a 2-bit countdown of 3 at its fill. Every max(1, round(γ/3)) aging steps of its set decrement it, so it is protected for 2/3 γ to γ aging steps after its last touch. A hit sets it back to 3 while it is still nonzero (with `mlp_boost_countdown_no_revive 0`, on every hit).
- **Victim.** Mockingjay's victim (the largest |ETR|, ties to an overdue line) among the lines whose countdown is 0. If every line is protected, the lowest countdown first, then Mockingjay's victim among those (with `mlp_boost_countdown_tiered 0`, Mockingjay's victim among all lines).
- **Bypass.** A marked fill is never bypassed. An unmarked fill competes only with the unprotected lines, and is bypassed if every line in its set is protected (with `mockingjay_bypass` on).
- **ETR.** A protected line's ETR keeps aging, so when its countdown runs out it rejoins where plain Mockingjay would have it. **`mlp_mj_boost_restore_etr 1`** instead gives it back the ETR of its last fill or hit, as if touched then, as REPL_MLP's countdown moves an expired line to MRU.

The predictor trains on its sampled cache, which follows the access stream, so the boost does not change what it learns, except that a hit enters its signature. γ 0 is plain Mockingjay. `mlp_boost_countdown` and `mlp_boost_in_fills` do nothing here. `MLC_MJ_BOOST_KEEP` counts marked fills plain Mockingjay would have bypassed, `MLC_MJ_BOOST_BYPASS` unmarked fills bypassed because the whole set was protected, and `MLP_COUNTDOWN_*` the countdowns, as under REPL_MLP.

### Stats

All of these are in `memory.stat.<core>.out`.

| Stat | Counts |
|---|---|
| `MLP_MARKED_LOAD` | Marked data fills |
| `MLP_MARKED_FETCH` | Marked instruction fills |
| `MLP_MARKED_MERGE` | Marked fills that more than one memory op, or more than one request type, merged into |
| `MLP_MARKED_SHARED` | Marked data fills whose mark came only from `mlp_data_mark_share` |
| `MLP_SHARE_CYCLES`, `MLP_SHARE_SET` | `mlp_data_mark_share`: cycles the ROB-head miss shared its mark, and requests that got the shared mark |
| `MLP_FE_ABANDON` | Resteers away from a line fetch was stuck on, under every policy |
| `MLP_FE_ABANDON_REREACH` | Abandoned lines a demand fetch reached again before the fill |
| `MLP_COUNTDOWN_EXPIRE` | Countdowns that reached 0 (REPL_MLP, `mlp_mj_boost`, `mlp_rrip_boost 3`) |
| `MLP_COUNTDOWN_EVICT_PROTECTED` | Victims evicted while still protected, which happens only when the whole set is protected |
| `MLP_RRIP_AGE_ROUND` | `mlp_rrip_boost 3` only: aging rounds of the caches that run it, the countdown's clock |
| `MLP_LD_BOUND_LOG2_*`, `MLP_LD_BOUNDREQ_LOG2_*`, `MLP_LD_HEAD_LOG2_*`, `MLP_LD_HEADNI_LOG2_*` | Under every policy, at each L2 fill a load waited on: the request's count for `mlp_data_bound` 0, 1, 2 and 3 in log2 buckets. `_0` is 0, `_k` is 2^(k−1) to 2^k − 1, and `_15` is 2^14 and up. |
| `REQ_COST_ROB_{MLC,LLC,MEM}` | Cycles nothing retired because the ROB head was a load waiting on a request (the count `mlp_data_bound 2` uses), by the level that served it. Stats only. |
| `REQ_COST_FE_{MLC,LLC,MEM}` | Cycles the backend got no ops while the on-path icache waited on a request, by the level that served it. Stats only. |
| `REQ_BOUND_LD_*`, `REQ_BOUND_FE_*` | REPL_MLP's fu_wait load-cycles and instruction stuck cycles, split the same way, for comparison with the costs |
| `REQ_COST_ROB_NOISSUE_*` | The part of `REQ_COST_ROB_*` in which no op issued: the count the default `mlp_data_bound 3` marks by, split the same way |
| `REQ_BOUND_FE_STARVE_*` | The part of `REQ_BOUND_FE_*` in which the backend was idle as `mlp_instr_starve` defines it: the count the default instruction marking uses, split the same way. Always 0 with `--mlp_instr_starve 0`. |
| `MLP_MLC_ACC_*`, `MLP_MLC_HIT_{D,I}MARK_*` | L2 lookups by kind (load, store, fetch, prefetch, writeback), and those that hit a line marked at its fill |
| `MLP_MLC_HIT_{D,I}MARK_LAPSED` | Demand hits on a boosted line whose protection had already run out |
| `MLP_EVICT_{ALL,DMARK,IMARK}{,_UNUSED}` | L2 evictions, of marked lines, and those no demand hit since their fill |
| `MLP_RD1_*`, `MLP_RDN_*` | Reuse distances per line, in fills to its set, by the line's kind: data-marked, data unmarked (a load waited), instruction-marked, instruction unmarked (a demand fetch waited), `IPRF` (an instruction prefetch no demand fetch reached, e.g. a timely FDIP prefetch), and `OTHER` (a data prefetch, a store or a writeback). The kind is the first fill's; with `--mlp_rd_sticky 1` a marked refill moves the line to its marked kind for good. A reuse is a demand lookup, and with `--mlp_rd_iprf_reuse 1` an instruction prefetch's too. `RD1` is the first reuse, measured from the first fill; `RDN` is every later reuse, measured from the previous one. Same log2 buckets as above. |
| `MLP_RDMISS_{D,I}{ALL,MARK,CTRL}_LOG2_*` | `mlp_oracle` runs with a reference only: L2 misses that line up with a reference miss after the line's first, by their distance in fills from the line's last touch as `MLP_RD*` stamps it. `MARK` are those the reference marked, `CTRL` those in mode 3's random draw. In a run that forces nothing and replays its own configuration, these are the misses the bounds force. |
| `MLP_RDNEXT_{DMARK,IMARK,MARK}_{LOOKUPS,FILLS}_LOG2_*` | The gap from one demand lookup of a marked line to the next (data, instruction, either), in L2 demand lookups on the core and in fills to the set |
| `MLP_LINES_*`, `MLP_OCC_*` | Distinct lines over the measured region, and a census of the L2 every 4096 cycles: valid, marked, and boosted lines still protected |

The L2 marks every fill under any policy and whatever the λs. Marking just labels the line; only REPL_MLP, RRIP or SHiP++ with `mlp_rrip_boost`, or Mockingjay with `mlp_mj_boost` boosts it. So `MLP_MARKED_*` and every stat split by mark count what the rules decide, under LRU too, and with `mlp_lin_data_lambda 0` `MLP_MARKED_LOAD` still counts data marks. Only boosted lines are ever protected, so `_LAPSED` and `MLP_OCC_INWINDOW` count only those. The LLC marks, and counts its fills in `MLP_MARKED_*`, only when it runs REPL_MLP itself.

## Results

### Instruction marking

**Setup:** Google, 12 workloads, top 6 simpoints (63), 10M warmup + 50M measured instructions, `golden_small`. The policy is changed at the L2 only, with the instruction boost only and fill-counted γ. Each number is the geomean IPC gain over L2 LRU with the same FDIP setting. With FDIP off (`--fdip_enable 0`), LRU's IPC is 28.6% lower than with FDIP on.

| Marking | FDIP on, γ64 | FDIP on, γ128 | FDIP off, γ64 |
|---|---|---|---|
| **Default: `mlp_instr_mark 2`, `mlp_instr_starve 2`, min 1** | **+1.99** | **+1.95** | **+13.25** |
| `mlp_instr_mark 2` alone (`--mlp_instr_starve 0`) | +1.75 | +1.15 | +13.37 |
| `mlp_instr_starve 1`: starved, any ROB head | +1.93 | +1.53 | |
| `mlp_instr_starve 3`: issue queue empty | +1.72 | +1.88 | |
| `mlp_instr_starve 4`: ROB empty | +1.62 | +1.79 | |
| `mlp_instr_starve 5`: no FUs busy | +1.80 | +1.24 | |
| Starved, and no load waiting on memory anywhere (not merged) | +1.81 | +1.92 | +12.70 |
| `mlp_instr_starve_min` 4 / 16 / 64 | | | +13.09 / +12.31 / +10.38 |
| Old ratio (`--mlp_instr_mark 0 --mlp_instr_starve 0`) | | | +12.71 |
| Ratio over starved cycles (`--mlp_instr_mark 0`) | | | +9.80 |

γ 64 and 128 are about equally good with FDIP on. Only 64 has been run with FDIP off.

#### Why `mlp_instr_starve 2`

- **It adjusts to how much the frontend already hides.**
  - With FDIP on, most candidate lines are late prefetches. Fetch waits only for the tail of the miss, which buffered ops often cover. Starve 2 drops a third of those lines, and that frees L2 space for data: L2 instruction misses rise 9%, but stall cost on data falls more.
  - With FDIP off, almost every miss starves the backend. Starve 2 then marks nearly everything mark 2 does and ties it.
- **Fixed thresholds lose in at least one setting.** That includes a higher minimum, a ratio, and a stricter idleness test. With FDIP off, every step stricter loses more.
- **The resteer filter matters in both settings.** With FDIP off, the old ratio mode marks the most lines but trails mark 2 by 0.58%. The likely cause is that it protects wrong-path lines.
- **The ROB-head check is the right scope.** Requiring no outstanding load anywhere drops lines that still starved the backend, since a load miss behind the head does not block retirement.

### Data marking

**Setup:** `golden_small`, top 6 simpoints, the recommended instruction boost (γi 64) and fill-counted γ in every row, data marking changed at the L2 only, 0 simpoints dropped.

- Google: 12 workloads (63 simpoints), 10M warmup + 50M measured instructions.
- SPEC2006: 55 workloads (294 simpoints). SPEC2017: 36 (168). Geekbench: 13 (78). Datacenter: 7 (36). All at 10M warmup + 10M measured.

Each number is the geomean IPC gain over L2 LRU. The last column is the geomean of the five suite gains, suites weighted equally. The marked share of load fills for the default is 34% (Google), 37% (SPEC2006), 21% (SPEC2017), 62% (Geekbench) and 53% (Datacenter). "ROB head" rows count every cycle the ROB head was a load waiting on the request and nothing retired (`--mlp_data_bound 2`); "no-issue" rows count only those cycles in which no op issued either (`--mlp_data_bound 3`).

| Data marking, γd 16 | Google | SPEC2006 | SPEC2017 | Geekbench | Datacenter | 5 suites |
|---|---|---|---|---|---|---|
| **Default: no-issue ≥ 16** | **+2.57** | **+0.39** | **+0.12** | **−0.06** | **+6.19** | **+1.81** |
| No-issue ≥ 8 | +2.52 | +0.41 | +0.10 | −0.03 | +6.20 | +1.81 |
| No-issue ≥ 32 | +2.53 | +0.27 | +0.12 | −0.07 | +6.15 | +1.77 |
| ROB head ≥ 16 (previous default) | +2.64 | +0.36 | +0.12 | −0.04 | +6.19 | +1.83 |
| ROB head ≥ 32 | +2.64 | +0.35 | +0.14 | −0.05 | +6.18 | +1.82 |
| ROB head ≥ 64 | +2.53 | +0.25 | +0.23 | −0.07 | +6.13 | +1.79 |
| ROB head ≥ 1 (1 bit) | +2.40 | +0.26 | +0.08 | −0.03 | +6.22 | +1.76 |
| Old ratio > 0.7 | +2.31 | +0.18 | −0.02 | −0.06 | +6.28 | +1.71 |
| fu_wait cycles ≥ 32 (`--mlp_data_bound 1`) | +2.21 | +0.33 | −0.11 | −0.05 | +6.33 | +1.71 |
| fu_wait load-cycles ≥ 128 (`--mlp_data_bound 0`) | +1.89 | +0.21 | +0.20 | −0.09 | +6.31 | +1.68 |
| Every fill a load waited on (`--mlp_data_bound_min 0`) | +2.31 | −0.10 | −0.15 | −0.04 | +6.28 | +1.63 |
| No data boost (γd 0) | +2.07 | 0.00 | +0.01 | +0.02 | +5.93 | +1.58 |
| ROB head ≥ 16, γd 64 | +1.55 | +0.18 | −0.11 | −0.16 | +6.65 | +1.58 |

The ratio row at γi 64, γd 16 is the best point of the 6×6 γi × γd sweep on `golden_small`. The ratio, γd 0 and LRU numbers come from that sweep (main f1fce3c). On smoke runs (sierra.a.4, sierra.a.6, sphinx3), this code with the old defaults matched it bit for bit. The no-issue rows come from a later sweep with the same setup (scarab 5fb642f).

#### Why no-issue cycles

- **It counts what the miss exposes.** A cycle in which retirement is blocked but the core still issues work is one where the miss is partly hidden. Counting only cycles with nothing issued is closer to the latency the miss actually costs, and to the top-down definition of memory-bound (execution stalled while a miss is outstanding).
- **It is chosen for that, not for its score.** Overall it is within noise of the ROB-head count (+1.81 vs +1.83). No-issue ≥ 16 and ROB head ≥ 32 mark the same share of load fills in every suite. At that matched share, no-issue is ahead on SPEC2006 (+0.39 vs +0.35), behind on Google (+2.57 vs +2.64), and within 0.02 on the other three.
- **It costs the same hardware.** The counter only also checks that the issue stage sent nothing that cycle.
- **Stricter idleness tests add nothing.** Counting only cycles in which dispatch was also blocked by a full ROB, load/store queue, issue queue or register file scored +1.78 at ≥ 16 (5fb642f, not in this code). The 512-entry ROB itself almost never fills first.

#### Why a ROB-head count

- **It charges each stall to one miss.** A cycle counts only for the request the ROB head is waiting on. The ratio and the fu_wait counts (`mlp_data_bound` 0 and 1) charge every miss in flight during a backend-bound cycle, so misses that overlap the one blocking retirement get marked too.
- **The threshold is flat.** No-issue minimums of 8 and 16 tie (+1.81), and 32 is +1.77. ROB-head minimums of 16, 32 and 64 are within 0.04 of each other, and even 1 (a single bit per MSHR) beats the ratio.
- **The fu_wait counts cannot replace the ratio.** Their best settings tie or trail it, and they lose on Google.
- **Where it gains and loses.** With ROB head ≥ 16, the biggest gains over the ratio are sphinx3 (+21.2 vs +13.3), mcf (+6.3 vs +3.1) and xalancbmk (+1.5 vs +0.8). The biggest losses are milc (−1.9 vs −1.5) and cactusADM (−1.9 vs −1.2). milc, leslie3d and cactusADM lose under every count tried.
- **γd 16, not 64.** γd 64 is best on datacenter (+6.65), but it is worse on the other four suites (Google +1.55).

### Replacement mode

- **Fill-counted vs stack position** (#20, older threshold marking, instruction boost only, best γ or λ of each):

  | Suite | Stack position | Fill-counted |
  |---|---|---|
  | Google | +1.44 | +1.57 |
  | Datacenter | +8.52 | +8.52 |

- **Countdown vs fill-counted:** at γ64 they tied, +1.77 vs +1.75 (`mlp_instr_mark 2` alone, FDIP on, Google top 2 simpoints).
- **Countdown variants** (#34; Google, 12 workloads, top 3 simpoints, γi 64, γd 16, with the ratio data marking that was the default then):

  | Variant | Gain over LRU |
  |---|---|
  | Countdown | +2.48 |
  | Countdown, `tiered` | +2.51 |
  | Countdown, `no_revive` | +2.05 |
  | Countdown, `tiered` and `no_revive` | +2.08 |

  `no_revive` loses because a hit on a lapsed line no longer protects it again. A longer γ wins the loss back; see below.

### Countdown: `no_revive` and γ

**Setup:** `golden_small`, REPL_MLP at the L2, countdown with `tiered`, every marking flag at its default (main 03c737d, plus stats only). Gain over LRU, geomean over workloads.

| γi / γd | Google, `no_revive 0` | Google, `no_revive 1` | SPEC2006, `no_revive 0` | SPEC2006, `no_revive 1` |
|---|---|---|---|---|
| 64 / 16 | +2.42 | +2.14 | +0.43 | +0.27 |
| 72 / 24 | | +2.32 | | |
| 79 / 16 | | +2.32 | | |
| 64 / 31 | | +2.17 | | |
| 79 / 31 | +2.49 | +2.34 | | +0.45 |
| 88 / 28 | | +2.42 | | +0.44 |
| 88 / 40 | | +2.28 | | |
| **96 / 24** | +2.64 | **+2.47** | +0.52 | **+0.41** |
| 128 / 32 | | +2.46 | | |

Google is 12 workloads, top 3 simpoints (35), 10M warmup + 50M. SPEC2006 is 55 workloads, top 6 simpoints (294), 10M warmup + 10M.

- **Why `no_revive` needs a larger γ:** a countdown lapses 2p+1 to 3p fills after the line's last touch, about ⅔γ to γ. Most of the hits that revive a line come in that gap: with `no_revive 0` at 64 / 16, 51% of revived data hits and 89% of revived instruction hits on Google arrived less than γ fills after the last touch, and almost all the rest within 8 fills past γ (`MLP_LAPSED_*_PAST_*`, scarab dc523f4). The gap is a third of γ, so the γ that covers it grows with γ: about 1.5× for instructions. For data, a tick of 8 fills (γd 23 to 25) is the smallest that holds.
- **Instructions carry Google, data carries SPEC.** At 64 / 16 with `no_revive`, raising γi alone (79 / 16) wins back 0.18 of Google's 0.27; raising γd alone (64 / 31) wins back 0.03. SPEC2006 prefers the larger γd (79 / 31 is its best).
- **sphinx3 needs γd 24.** Its 311317 simpoint either locks a working set into the L2 or thrashes. With `no_revive` at γd 16 it thrashes and runs 17% slower than with revive (sphinx3 −6.1%). A no_revive sweep over γd (γi has no effect on it) gave, in cycles against revive at 64 / 16: γd 15 to 17 (tick 5) +17.4%, 18 to 20 +13.2%, 21 to 22 +6.3%, **23 to 25 +0.7%**, 26 to 28 −1.9%, 30 and up about −2.8%. γd only matters through its tick, so γd values with the same round(γd/3) gave identical cycles.
- **Reviving is still worth a little at the same γ.** At 96 / 24, `no_revive 0` is ahead by 0.16 on Google and 0.11 on SPEC2006. `no_revive 1` gives that up for one bit per line. At 96 / 24 it is +0.05 against `no_revive 0` at 64 / 16 on Google and −0.02 on SPEC2006.

Fill-counted γ stays the recommendation because the countdown has not been compared with it under the current marking defaults.

## Bounds: `mlp_oracle`

`--mlp_oracle` is not a policy. It measures how much replacement could gain from the marking by forcing chosen L2 misses to hit, which no hardware can do, so it is for analysis only. Run it with an LRU L2 (`--mlc_cache_repl_policy 0`) and compare IPC with plain LRU. With it off (the default), nothing changes.

A miss's mark is known only once the miss returns, so a bound takes two runs:

1. **Record:** `--mlp_oracle 1 --mlp_oracle_record 1` runs normally and writes every L2 miss and its mark to `mlp_oracle_misses.<core>.bin` in the output directory.
2. **Replay:** `--mlp_oracle_ref <experiment>/<config>` reads that record. Each miss lines up with the record's next miss to the same line, within `--mlp_oracle_ref_slack` retired instructions (default 4096).

| `--mlp_oracle` | Forces to hit |
|---|---|
| 0 | Nothing: off (default) |
| 1 | Nothing. With `--mlp_oracle_record 1` it writes the record. With a reference, it only lines misses up, and must equal LRU in cycles. |
| 2 (oracle) | The misses the reference marked |
| 3 (control) | As many random misses of the reference, on as many lines |
| 4 (ceiling) | Every miss to a line the L2 has held before. Needs no reference. |

| Flag | Values |
|---|---|
| `mlp_oracle_side` | 1 instruction (default), 2 data, 3 both. Only misses on these sides are forced. |
| `mlp_oracle_reuse_only` | 0 (default) or 1: never force a line's first miss. The L2 starts empty, so no replacement policy can save a cold miss. Use 1 for every bound; without it, the data oracle beat the ceiling. |
| `mlp_oracle_install` | 1 (default): a forced line goes into the L2 as its fill would have, so the caches hold about what LRU would and only the latency is gone. 0: the L2 is left alone, as with `perfect_mlc`. |
| `mlp_oracle_ctrl_lines`, `mlp_oracle_ctrl_choices`, `mlp_oracle_seed` | 1, 8, 0 (defaults): how mode 3 draws its control, so it matches the oracle in lines as well as in misses. Different seeds draw independent controls of the same size. |

The stats are `MLP_ORACLE_{I,D}_*` (misses, marked misses, forced misses, and how the replay lined up with the reference), `MLP_ORACLE_FORCED_HIT*` and `MLP_ORACLE_REF_OFFSET_*`. Reuse distances of marked and unmarked lines are the `MLP_RD*` and `MLP_RDNEXT_*` stats under [Stats](#stats). For the bounds, the reference runs with `--mlp_rd_sticky 1`, so a line counts as marked once any of its fills was, as the oracle forces marked misses. The record check (mode 1 replaying the reference, with the control's `mlp_oracle_reuse_only`) draws the same control as mode 3, so its `MLP_RDMISS_*` compare the reuse distances of exactly the misses the oracle and the control force. `tools/mlp_oracle` in scarab-infra runs the whole study (reference, record check, replays, report) for any marking.

**Results** (#36: golden_small with an LRU L2; Google, 12 workloads, 35 simpoints, 50M warmup + 500M measured; `mlp_oracle_reuse_only 1`). These were measured at c8bb06d, before the oracle used main's marking: data lines were marked by the 0.7 ratio, and requests that joined a fill were not judged. Geomean IPC gain over LRU, in %:

| Side | Marked (share of non-cold misses) | Ceiling | Oracle | Control | Oracle − control |
|---|---|---|---|---|---|
| Instruction | 11.4% | +8.38 | +4.12 | +0.91 | +3.20 |
| Data | 43.9% | +24.42 | +13.64 | +9.02 | +4.61 |
| Both | 24.5% | +41.80 | +18.98 | +10.15 | +8.84 |

On the same runs, REPL_MLP gained +2.60 at γi 64, γd 0 and +2.78 at γi 64, γd 16.

- **Instruction side:** the marking picks well. The oracle gains 4.5 times its control, and REPL_MLP already gets 63% of the oracle.
- **Data side:** the ratio marking picked weakly. Forcing as many random misses got two thirds of the oracle's gain.
- **Headroom:** misses the marking calls non-critical still held over half of what replacement could gain.

## Not recommended yet

- **DRRIP as the base (`--mlp_rrip_boost`)**
  - On Google, DRRIP alone is −0.95 vs LRU.
  - DRRIP with instruction credits of 16 (`--mlp_rrip_boost 2`) got +1.36 (`mlp_instr_mark 2` alone, top 2 simpoints), against +1.75 for LRU with γ64.
  - It was still rising at 16, and larger credits have not been run.

## Open

- γ above 64 with FDIP off.
- The countdown against fill-counted γ under the current marking defaults, and with FDIP off.
- The countdown at 96 / 24 on suites other than Google and SPEC2006, and γ around it.
- `mlp_instr_starve 2` on suites other than Google. Datacenter instruction boost was +8.52 with the old threshold marking.
- No-issue minimums other than 8, 16 and 32, and ROB-head minimums other than 1, 16, 32 and 64.
- Data marking on `golden_small_incl`, where the γ sweep's best with the ratio was γi 256, γd 64.
- The ROB-head data marking with DRRIP as the base.
- REPL_MLP at the last-level cache.
- The `mlp_oracle` study under the current marking defaults.
