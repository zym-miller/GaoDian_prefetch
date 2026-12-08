# LabPref Co-Design Starter Kit (Prefetcher + Replacement)

## Directory Layout
Submit a `.zip` (<= 5 MB) containing:
- `submission.json`: prefetcher levels (`student_l1d`, `student_l2c`, `student_llc`, or `no`) with `prefetch_activate`, and optional `replacements` (`default` or `student_repl_l1d`, `student_repl_l2c`, `student_repl_llc`).
- `storage_budget.json`: explicit table-by-table hardware storage breakdown per level (if you enable `student_repl_llc`, declare its 4C LLC `16384 * 12 = 196608` x 2-bit RRPV table = `49152` B).
- `l1d/`, `l2c/`, `llc/`: source directories for enabled student prefetchers (`student_<level>.{h,cc}`).
- `repl_l1d/`, `repl_l2c/`, `repl_llc/`: optional source directories for enabled student replacements (`student_repl_<level>.{h,cc}`; see `repl_llc/` for a Prefetch-Aware SRRIP example).

## Hard Storage Budgets (Prefetcher + Custom Replacement Combined)
- **L1D**: <= 8 KB (8,192 B) per core
- **L2C**: <= 32 KB (32,768 B) per core
- **LLC**: <= 64 KB (65,536 B) shared
- Built-in `"default"` replacements (`lru` at L1D/L2C, `drrip` at LLC) consume 0 student budget.

## Allowed API Surface & Replacement Semantics
- **Prefetcher**: inherit from `champsim::modules::prefetcher` (`using prefetcher::prefetcher;`), `prefetch_line(pf_addr, fill_this_level, metadata)`, `get_dram_bw()`, `get_retired_insts(cpu_id)`. Note: `prefetcher_cache_operate`'s return value goes to `response_type` on hits (it does not mutate resident `block.pf_metadata`); only `prefetcher_cache_fill`'s return value writes `pf_metadata` into the filled block.
- **Replacement**: inherit from `champsim::modules::replacement` (`using replacement::replacement;`), `intern_->get_num_sets()`, `intern_->get_num_ways()`, `get_set_sample_category(set)`, `get_set_sample_rate()` (returns `8` for `NUM_SET >= 64`, i.e., L1D/L2C/LLC), `get_num_sampled_sets()`, plus co-design fields `current_set[way].prefetch` and `current_set[way].pf_metadata` (`"msl/fwcounter.h"` is also whitelisted).
- **Execution Order & Bypass Constraint**:
  - Always implement **`replacement_cache_fill`** for misses/fills (if omitted, ChampSim suppresses `!hit` calls to `update_replacement_state`).
  - On fills, `prefetcher_cache_fill` runs before `replacement_cache_fill`, which runs before `fill_block` writes `prefetch` (`mshr.prefetch_from_this`, true only for prefetches issued by *this* level — not upper-level L2C prefetches arriving at LLC, though `replacement_cache_fill` sees `type == access_type::PREFETCH` and `pf_metadata` forwards) and `pf_metadata` into the filled block.
  - When `replacement_cache_fill` is defined, `update_replacement_state` is invoked on cache lookup (`hit == true` and `0 <= way < get_num_ways()` on hits; `hit == false` and `way == get_num_ways()` on misses, so always guard `hit` before indexing per-way state).
  - In `find_victim`, return a way in `[0, get_num_ways() - 1]` or `get_num_ways()` to signal cache bypass; bypass (`get_num_ways()`) is **forbidden on `access_type::WRITE`** (triggers an assertion failure).
- **Safe cache state**: `intern_->get_mshr_occupancy_ratio()`, `get_rq_occupancy_ratio()`, `get_wq_occupancy_ratio()`, `get_pq_occupancy_ratio()`, `intern_->cpu`, `intern_->NAME`, `intern_->current_time.time_since_epoch() / intern_->clock_period`.
- Direct access to `intern_->block`, `intern_->MSHR`, `intern_->sim_stats`, `intern_->roi_stats`, latencies, or external files/syscalls is forbidden and enforced at compile-time, link-time, and seccomp runtime.
