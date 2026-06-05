# Type System and ABI Roadmap

Date: 2026-06-04
Branch: `dev_mimo_c99`
Baseline: `8dd52a51`

## Goal

Make C type semantics explicit in the frontend, preserve those semantics through lowering, and make the backend execute typed ABI plans instead of re-inferring C conversions from AST fragments.

## Baseline Problems

1. `_Bool` is represented as `IntegerType(1, false)`, so `Type::size()` reports zero bytes. This can break layout, arrays, loads, stores, and ABI classification.
2. Implicit conversion rules are duplicated across `semantic.cc`, `lower.cc`, `codegen_burg.cc`, and `emit_final.cc`.
3. `RETURN_EXPR` is analyzed without checking or converting to the current function return type.
4. Conditional expressions compute a common result type but do not reliably insert conversions into both result branches.
5. Function call semantics are incomplete for variadic and no-prototype calls. Default argument promotions are not centralized.
6. Builtins are registered loosely and then repaired in backend special cases.
7. ABI classification is split between `TargetABI::assign_arg`, caller emission, callee prologue, return emission, and final assembly emission.
8. SysV x86-64 aggregate classification is simplified: small aggregates are mostly treated as GP eightbytes, with mixed SSE/INTEGER classes not fully modeled.
9. MIR uses scattered fields such as `op_size`, `src_size`, `is_unsigned`, `is_fp`, and `ptr_sz` instead of a single machine value type.
10. Type qualifiers are parsed only partially and do not form a first-class type/decl qualifier model.

## Roadmap

### P0: Baseline and Regression Coverage

Purpose: prevent the architecture work from regressing already-fixed csmith behavior.

Work:
- Add narrow tests for `_Bool` storage size, conditional conversion, return conversion, variadic/default argument promotions, and ABI call/return cases.
- Keep existing csmith regression tests available as the broader safety net.

Commit point:
- Commit tests that expose a current bug before production changes when practical.

### P1: Fix Concrete Type-Semantics Bugs

Purpose: fix known correctness bugs without large-scale refactoring.

Work:
- Model `_Bool` as one byte of storage with boolean semantics.
- Insert conversions for conditional expression result branches.
- Track current function return type during semantic analysis and insert return conversions.
- Keep qualifier work minimal unless needed by tests.

Commit point:
- Commit `_Bool` fix separately.
- Commit return/conditional conversion fix separately.

### P2: Introduce `TypeRules` / `ConversionManager`

Purpose: centralize C implicit conversion logic.

Proposed API:

```cpp
struct ConversionPlan {
    const lightc::Type *source;
    const lightc::Type *target;
    bool needs_conversion;
};

class TypeRules {
public:
    explicit TypeRules(lightc::TypeContext *ctx);
    const lightc::Type *integer_promotion(anode expr, const lightc::Type *type) const;
    const lightc::Type *usual_arithmetic_conversion(anode lhs, const lightc::Type *lhs_type,
                                                     anode rhs, const lightc::Type *rhs_type) const;
    ConversionPlan assignment_conversion(const lightc::Type *lhs_type, const lightc::Type *rhs_type) const;
    ConversionPlan return_conversion(const lightc::Type *return_type, const lightc::Type *value_type) const;
    ConversionPlan argument_conversion(const lightc::Type *param_type, const lightc::Type *arg_type) const;
    ConversionPlan default_argument_promotion(const lightc::Type *arg_type) const;
};
```

Rules:
- `TypeRules` decides conversions.
- `SemanticAnalyzer` inserts `CONVERT_EXPR`.
- `lower.cc` and `codegen_burg.cc` should stop re-implementing C conversion rules.

Commit point:
- Commit the manager introduction with only semantic-side migration for a small set of rules.
- Commit later migrations in small follow-up changes.

### P3: Unify Function Call Semantics

Purpose: make all function calls fully typed before ABI lowering.

Work:
- Add a builtin registry with real signatures for known builtins and csmith helper functions.
- For prototyped calls, convert fixed args to parameter types.
- For variadic tails, apply default argument promotions.
- For no-prototype calls, apply default argument promotions.
- Store enough call metadata for ABI planning: fixed arg count, variadic flag, promoted arg types.

Commit point:
- Commit default argument promotion support separately.
- Commit builtin signature migration separately.

### P4: Introduce Full Call ABI Plans

Purpose: make caller, callee, and return handling consume the same ABI plan.

Proposed data model:

```cpp
struct ABIArgPlan {
    const lightc::Type *source_type;
    const lightc::Type *passed_type;
    ArgLoc location;
    int size_bytes;
};

struct ABICallPlan {
    std::vector<ABIArgPlan> args;
    ArgLoc return_location;
    bool uses_sret;
    int sret_gp_reg;
    int stack_bytes;
    int vararg_xmm_count;
};
```

Work:
- Build a call plan once per function call.
- Use it for caller argument emission.
- Use equivalent function-entry planning for callee parameter loads.
- Generate `%al` for SysV variadic calls from `vararg_xmm_count`.
- Remove duplicate call emission paths.

Commit point:
- Commit call-plan infrastructure before replacing all call sites.
- Commit caller migration and callee migration separately.

### P5: Complete SysV Aggregate Classification

Purpose: improve compatibility with GCC/Clang linked code.

Work:
- Implement eightbyte classification for INTEGER, SSE, SSEUP, and MEMORY classes.
- Handle mixed aggregate returns and parameters.
- Handle single-SSE, mixed GP/SSE, and multi-SSE two-eightbyte aggregate parameters and returns.
- Handle packed SSEUP-style float pairs/quads by moving whole SSE eightbytes with `movq` when needed.
- Recursively classify array and nested-struct members for small aggregates instead of treating only top-level scalar fields.
- Route aggregates containing unaligned scalar members to MEMORY class for stack arguments and hidden-pointer returns.
- Keep more complex unsupported cases out of the simplified classifier until MIR can model full SysV classes explicitly.
- Add cross-link ABI tests: LC caller to GCC callee, and GCC caller to LC callee.

Commit point:
- Commit classifier and tests together.

### P6: Type MIR Values

Purpose: stop encoding type semantics in scattered instruction flags.

Proposed data model:

```cpp
struct MachineValueType {
    enum class Kind { Int, Pointer, Float, Aggregate } kind;
    int bits;
    bool is_unsigned;
};
```

Work:
- Attach `MachineValueType` to vregs or instruction results.
- Replace ad-hoc use of `op_size`, `src_size`, `is_unsigned`, `is_fp`, and `ptr_sz` where feasible.
- Make final emission choose mov/movsx/movzx/movss/movsd from machine value types.

Commit point:
- Commit metadata introduction first.
- Commit instruction-family migrations separately.

### P7: Cleanup and Full Verification

Purpose: remove old fallback logic after the new architecture is proven.

Work:
- Remove duplicate conversion helpers in `lower.cc` and `codegen_burg.cc`.
- Remove csmith helper-specific parameter repair when builtin signatures cover it.
- Split broad `TypeContext::is_convertible` into context-specific APIs.
- Run focused tests, existing regression scripts, and a bounded csmith sample before any long full run.

Status:
- Shared conversion emission now covers both DAG and direct fallback paths in the backend.
- Backend arithmetic signedness selection now asks the canonical type system for the common arithmetic type, preserving only expression-specific bitfield promotion handling locally.
- `TypeContext` now exposes context-specific conversion predicates for scalar, assignment, return, and argument contexts; `TypeRules` consumes those APIs instead of the broad compatibility predicate.
- `TypeRules` is now also the frontend/lowering/backend entry point for integer promotion and usual arithmetic conversion queries.
- csmith safe helper lowering remains in the backend because it implements helper operation semantics; it is no longer treated as parameter-repair fallback.
- The old direct emitter remains only as a matcher coverage fallback, not as a separate call/conversion implementation strategy.

Commit point:
- Commit cleanup only after focused verification passes.

## Execution Log

- 2026-06-04: Roadmap written. Next step is P0/P1 `_Bool` regression and fix.
- 2026-06-05: P1/P2/P3 completed for the known csmith failures: `_Bool` storage, return/conditional conversions, `TypeRules`, default promotions, and builtin signatures.
- 2026-06-05: P4 partially completed: typed call arguments and SysV `%al` XMM-count emission are in place; a full `ABICallPlan` object is still future work.
- 2026-06-05: P5 progressed: single-SSE aggregates, mixed GP/SSE aggregates, and two-eightbyte SSE aggregates now pass focused LC/GCC cross-link tests. Multi-SSE aggregate returns load directly into ABI `%xmmN` registers to avoid virtual-register allocation clobbering earlier return chunks.
- 2026-06-05: P5 progressed again: packed float-pair/float-quad aggregates now track SSE chunk move width and use `movq` for whole-eightbyte XMM moves, covering SSEUP-style same-eightbyte float fields in focused LC/GCC tests.
- 2026-06-05: P5 progressed again: the simplified SysV classifier now recursively expands array and nested-struct members for small aggregates, covering `struct { float a[2]; }` and nested float-pair wrappers in LC/GCC cross-link tests.
- 2026-06-05: P5 progressed again: packed aggregates with unaligned scalar members now use MEMORY ABI, covering stack argument passing and hidden-pointer returns against GCC.
- 2026-06-05: P4 progressed: caller-side `ABICallPlan` infrastructure now computes return location, hidden sret use, argument locations, outgoing stack size, and SysV `%al` XMM count once per call. Caller emission consumes that plan instead of mutating a local `ABICumulative`, and statement calls that discard MEMORY-class aggregate returns now still pass the required hidden return pointer. Remaining P4 work is callee-entry planning and removing duplicate call emission paths.
- 2026-06-05: P4 progressed again: callee-entry parameter loading now consumes `ABIFunctionPlan` instead of independently assigning ABI locations. The same plan feeds `va_start` fixed GP/SSE offsets, covering mixed fixed aggregate parameters and hidden sret register consumption. Remaining P4 work is cleanup of duplicate call emission paths.
- 2026-06-05: P4 completed for the current backend: statement calls, DAG expression calls, and direct expression calls now share call preparation, call emission, and return capture helpers. ABI location decisions remain centralized in `ABICallPlan`/`ABIFunctionPlan`; follow-up ABI work should extend the plan model rather than adding per-call-site special cases.
- 2026-06-05: P6 started: `MachineValueType` metadata and `MachineValueTypeManager` now provide structured MIR value types while synchronizing existing legacy fields. Direct MEM_REF load/store and shared call-result capture now use the manager. The Makefile also now gives C++ objects explicit public-header dependencies; without this, changing `machine_insn.h` left stale objects with mismatched `MInsn` layout and caused heap corruption during incremental builds.
- 2026-06-05: P6 progressed: final assembly emission now consults `MachineValueType` for core MOV, LOAD/STORE, indirect LOAD/STORE, global LOAD/STORE, pointer propagation, and SSE move selection, with legacy fields kept as fallback. This makes the backend able to consume structured MIR types incrementally instead of requiring an all-at-once migration.
- 2026-06-05: P6 progressed again: `MachineFunction` now tracks value types per vreg when typed instructions are emitted, and final pointer propagation seeds from that vreg type table. New typed MIR producers can therefore feed both instruction-local emission and cross-instruction pointer/value tracking.
- 2026-06-05: P7 progressed: DAG and direct `CONVERT_EXPR` emission now share one typed conversion helper, which records both destination `MachineValueType` and source type metadata. A regression during this refactor exposed why source and destination signedness must remain distinct: `uint8_t -> int` must choose zero-extension from the source type even though the destination type is signed. Final emission now uses `source_type` for widening conversion signedness.
- 2026-06-05: P7 progressed again: backend comparison/division signedness now derives from `TypeContext::usual_arithmetic_conversion()` through a small expression-aware wrapper that handles bitfield promotion before calling the canonical type rule. This removes the previous hand-coded same-size/mixed-signedness decision tree from `codegen_burg.cc`.
- 2026-06-05: P7 progressed again: broad `TypeContext::is_convertible()` has been split into scalar, assignment, return, and argument conversion predicates. The old API remains as an assignment-compatible wrapper for existing callers/tests, while `TypeRules` now consumes the context-specific predicates.
- 2026-06-05: P7 progressed again: `TypeRules` now exposes integer-promotion and usual-arithmetic-conversion queries. `semantic.cc`, `lower.cc`, and backend signedness selection call the manager instead of reaching directly into `TypeContext`, leaving only expression-context handling such as bitfield promotion local to the caller.
- 2026-06-05: P7 verification passed: `make`, `make test`, `bash test/run_tests.sh`, focused csmith/helper/float/ABI scripts, a visible 20-seed level-3 csmith batch (`19/19` LightC-testable seeds passed, `1` GCC/csmith oracle reject), and a final 3-seed mini csmith smoke all completed without LightC failures.
