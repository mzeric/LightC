# LightC Refactoring Plan & Progress

## Status (2026-05-26)

csmith_full.c compiles and runs correctly with checksum CE48DB53 (matches GCC).

### csmith Batch Test Results (seeds 1-200)

| Level | Features | Pass | Wrong | Crash | Rate |
|-------|----------|------|-------|-------|------|
| 0 | scalar-only | 188 | 3 | 0 | 98.4% |
| 1 | +pointers | 171 | 17 | 0 | 90.5% |
| 2 | +arrays | 155 | 26 | 0 | 85.6% |
| 3 | +structs | 120 | 57 | 0 | 67.0% |

Zero compilation crashes at all levels. Test script: `./test/run_csmith_batch.sh [start] [end] [level]`

#### Recent Fixes (2026-05-26)

| # | Issue | Fix |
|---|-------|-----|
| 1 | struct field type leak: `int` after `short` treated as `short` | Reset type specifiers between struct field declarations (`parse.y`) |
| 2 | x86-64 ABI: structs passed in 1 register instead of 2 | Classify struct eightbytes, assign 2 GP regs for 9-16 byte structs (`abi_x86_64.cc`, `codegen_burg.cc`) |
| 3 | COMPONENT_REF field type lost: stores used 8 bytes instead of field size | Compute field type from struct definition in lowering (`lower.cc`) |
| 4 | STORE_IND offset!=0 missing op_size: field stores via computed address used wrong size | Set `op_size` from MEM_REF type in both STORE_IND paths (`codegen_burg.cc`) |
| 5 | LOAD_GLOBAL missing offset support: struct eightbytes couldn't load from global+offset | Support `fp_offset` as global label offset in `MOP_LOAD_GLOBAL` (`emit_final.cc`) |

### Completed

#### P0 — Correctness Fixes (all done)

| # | Issue | Fix | Commit |
|---|-------|-----|--------|
| 1 | struct/union cache key collision | Cache key now `(name, is_union)`, anonymous types get unique names | `7d42974c` |
| 2 | is_convertible too permissive | Restricted to union↔scalar only, aggregate↔aggregate requires same size | `a18f0e37` |
| 3 | switch break scoping | switch pushes exit_label onto break_label_stack | `34e9eda4` |
| 4 | IR_BRANCH missing non-comparison fallback | Added cmp+je (cond!=0) fallback for non-LT..NE conditions | `781d2fec` |
| 5 | MOP_STORE_GLOBAL/MOP_ADD_SCALED ignore spilled operands | Added reload from spill slot before operation | `401a362c` |

#### P1 — Architecture/Maintainability (all done)

| # | Issue | Fix | Commit |
|---|-------|-----|--------|
| 6 | emit_final_assembly 2329 lines with RA/fallback duplication | Removed fallback mode entirely (~738 lines deleted). RA is now the only path. | `256ff9bd` |
| 7 | codegen_burg emit_direct hidden fallback | Added stderr warning when DAG match fails and emit_direct is used. | `bf3f46c4` |
| 8 | Global mutable break/continue stacks | Replaced with RAII guards (LoopLabelGuard, SwitchLabelGuard) | `cc9da825` |
| 10 | is_struct() returns true for unions | Added is_aggregate() for struct-or-union, is_struct() now strict | `edc1ecaf` |

#### P2 — Code Cleanliness (all done)

| # | Issue | Fix | Commit |
|---|-------|-----|--------|
| 13 | Debug fprintf left in codegen_burg | Removed DBG CMP debug print | `bf547257` |
| 15 | Unused load_eax lambda | Removed dead code | `bf547257` |
| 16 | String pool unescaped | Added escape_asm_string() helper | `bf547257` |

### Remaining Work

#### Future — Extended DAG Patterns

| # | Issue | Description |
|---|-------|-------------|
| 7a | 512 call_expr fallback to emit_direct | DAG matcher has no call expression pattern. All calls fall through to `emit_direct`. Adding DAG call patterns would eliminate `emit_direct` entirely. |

#### Future — Deeper Cleanup

| # | Issue | Description |
|---|-------|-------------|
| 11 | MInsn kitchen-sink struct | 25 fields flat, most irrelevant per opcode. `label` uses strdup with no destructor (memory leak). Could use tagged union or split into specialized instruction types. |
| 12 | Aggressive pointer vreg propagation | MOP_SUB/MOP_MUL shouldn't propagate ptr_sz. Current heuristics in emit_final.cc can inflate integer ops to 64-bit. |
| 14 | Builtin placeholders produce wrong code | popcount/clz/ctz/bswap use MOP_MOV_REG placeholder instead of real implementation. Should implement or reject. |

### Key Design Decisions

- **No fallback mode**: RA is always run before emission. If RA is missing, emit_final_assembly errors out instead of silently producing bad code. The fallback path (~738 lines of duplicated opcode handling) has been removed.
- **DAG fallback warning**: When BURG pattern matching fails, codegen_burg prints a warning. This makes fallback usage visible. Currently only call_expr triggers it (512 cases in csmith). Future work: add DAG patterns to eliminate emit_direct.
- **is_aggregate() vs is_struct()**: `is_aggregate()` means "struct or union" (TypeKind::STRUCT internally). `is_struct()` means "struct only, not union". This matches C semantics.
- **RAII for label stacks**: LoopLabelGuard and SwitchLabelGuard ensure break/continue labels are always popped.
- **is_convertible tightening**: Union↔scalar is a GCC extension used by csmith. Struct↔scalar is not allowed. Aggregate↔aggregate requires size match.

### Testing Method

```bash
# Preprocess
gcc -E -I/usr/include/csmith testsuite/csmith_full.c -o /tmp/csmith_full.i

# Compile with LightC
./lc /tmp/csmith_full.i > /tmp/csmith_full.s

# Assemble, link, run
gcc -o /tmp/csmith_lc /tmp/csmith_full.s -lm
/tmp/csmith_lc
# Expected: checksum = CE48DB53
```

### File Size Changes

| File | Before | After | Delta |
|------|--------|-------|-------|
| emit_final.cc | 2329 lines | 1591 lines | -738 |

### Performance Optimizations

csmith_full.c compilation time: **32s → 4.0s** (8× faster)

| Optimization | Time | Speedup |
|-------------|------|---------|
| Baseline | 32s | — |
| IRA conflict graph O(n²) → O(n log n) | 8s | 4× |
| vector<bool> → vector<char> in phi copy ordering | 4.9s | 1.6× |
| Copy ordering O(n²) scan → O(n log n) set lookup | 4.0s | 1.2× |
