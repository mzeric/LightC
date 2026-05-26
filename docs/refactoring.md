# LightC Refactoring Plan & Progress

## Status (2026-05-26)

csmith_full.c compiles and runs correctly with checksum CE48DB53 (matches GCC).

### Completed

#### P0 — Correctness Fixes (all done)

| # | Issue | Fix | Commit |
|---|-------|-----|--------|
| 1 | struct/union cache key collision | Cache key now `(name, is_union)`, anonymous types get unique names | `7d42974c` |
| 2 | is_convertible too permissive | Restricted to union↔scalar only, aggregate↔aggregate requires same size | `a18f0e37` |
| 3 | switch break scoping | switch pushes exit_label onto break_label_stack | `34e9eda4` |
| 4 | IR_BRANCH missing non-comparison fallback | Added cmp+je (cond!=0) fallback for non-LT..NE conditions | `781d2fec` |
| 5 | MOP_STORE_GLOBAL/MOP_ADD_SCALED ignore spilled operands | Added reload from spill slot before operation | `401a362c` |

#### P1 — Architecture/Maintainability (partially done)

| # | Issue | Fix | Commit |
|---|-------|-----|--------|
| 8 | Global mutable break/continue stacks | Replaced with RAII guards (LoopLabelGuard, SwitchLabelGuard) | `cc9da825` |
| 10 | is_struct() returns true for unions | Added is_aggregate() for struct-or-union, is_struct() now strict | `edc1ecaf` |

#### P2 — Code Cleanliness (partially done)

| # | Issue | Fix | Commit |
|---|-------|-----|--------|
| 13 | Debug fprintf left in codegen_burg | Removed DBG CMP debug print | `bf547257` |
| 15 | Unused load_eax lambda | Removed dead code | `bf547257` |
| 16 | String pool unescaped | Added escape_asm_string() helper | `bf547257` |

### Remaining Work

#### P1 — Large Refactoring (deferred, requires careful testing)

| # | Issue | Description |
|---|-------|-------------|
| 6 | emit_final_assembly is 2100+ lines | RA and fallback modes are near-copies. Should split into: analysis pass, prologue emission, integer op emission helpers, FP emission helpers. The two modes can share per-opcode emission with a thin "get source register" abstraction. |
| 7 | codegen_burg emit_from_dag and emit_direct are near-copies | Two 500+ line functions with duplicated logic for constants, vars, arithmetic, comparisons, conversions, calls. Should extract a shared "emit node by opcode" layer. |
| 9 | build_while / build_do_while logic duplication | Shared loop scaffold could be extracted, but current working state makes this low priority. |

#### P2 — Additional Cleanup (deferred)

| # | Issue | Description |
|---|-------|-------------|
| 11 | MInsn kitchen-sink struct | 25 fields flat, most irrelevant per opcode. `label` uses strdup with no destructor (memory leak). Could use tagged union or split into specialized instruction types. |
| 12 | Aggressive pointer vreg propagation | MOP_SUB/MOP_MUL shouldn't propagate ptr_sz. Current heuristics in emit_final.cc can inflate integer ops to 64-bit. |
| 14 | Builtin placeholders produce wrong code | popcount/clz/ctz/bswap use MOP_MOV_REG placeholder instead of real implementation. Should implement or reject. |

### Key Design Decisions

- **is_aggregate() vs is_struct()**: `is_aggregate()` means "struct or union" (TypeKind::STRUCT internally). `is_struct()` means "struct only, not union". This matches C semantics where struct and union are distinct types but share most operations.
- **RAII for label stacks**: LoopLabelGuard and SwitchLabelGuard ensure break/continue labels are always popped. The stacks are still file-scope statics (not ideal) but the guards prevent manual push/pop leaks.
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
