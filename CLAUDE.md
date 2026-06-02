# LightC - ANSI C Compiler

A self-built ANSI C compiler implementing modern retargetable design, inspired by GCC's architecture.

## Build

```bash
make clean && make
# Output binary: ./lc
```

### Bazel (faster incremental builds)
```bash
bazel build //:lc          # produces bazel-bin/lc
bazel-bin/lc < input.c     # run
```
Incremental rebuilds typically <1s for a single .cc edit.

### Dependencies
- **Required**: bison, flex, C++ compiler
- **Optional**: bazel 9.x (for incremental builds)


## Architecture & Pipeline

aim to support C99，should pass csmith

```
Source → Lexer(token.l) → Parser(parse.y) → AST → CFG → Simplify → Lower → SSA → SSA Deconstruct → Instruction Selection → RA → Code Emission
```

### Backend Pipeline (BackendPipeline)

```
main.cc
  └→ BackendPipeline(isel, ra, emitter)
       ├→ InstructionSelector  ← DirectISel / BurgISel
       ├→ MFRegisterAllocator  ← MFLinearScanRA / MFIraRA
       └→ CodeEmitter          ← X86_64Emitter
```

Each component is a swappable strategy. Add new algorithms by adding a class + factory entry.

Default: BURG instruction selection + IRA graph coloring RA.

### Module Map

| File | Role |
|------|------|
| `token.l` | Flex lexer for C tokens |
| `parse.y` | Bison grammar for C syntax, builds AST via `anode` |
| `c-tree.def` | `DEFTREECODE` macros defining all AST/IR node types (GCC-style) |
| `gimple.def` | GCC GIMPLE IR definitions (reference only) |
| `anode.h` / `anode.cc` | Core `anode` data structure, CFG construction, SSA helpers, basic block ops |
| `decl.cc` / `decl.h` | Symbol table, scope management (`push_namespace`/`pop_namespace`) |
| `dfa.cc` / `dfa.h` | Data-flow analysis: liveness (gen/kill/in/out) |
| `lower.cc` / `lower.h` | Lowering: tree AST → linear three-address IR (GIMPLE-style) |
| `ssa_cons.cc` | SSA construction v1: Cytron algorithm (iterative dominance frontier + rename) |
| `ssa_cons2.cc` | SSA construction v2: on-the-fly SSA (sealed/unsealed blocks, Braun algorithm style) |
| `ssa_destruct.cc` | SSA deconstruction: phi elimination, name resolution, dead copy removal |
| `machine_insn.h` | MInsn, MachineFunction, MOp, CC — virtual register IR |
| `isel.h` / `isel.cc` | Instruction selection (Direct path): IR → MachineFunction with virtual registers |
| `codegen_burg.cc` | Instruction selection (BURG path): DAG pattern matching → MachineFunction |
| `burg.h` / `burg.cc` | BURG pattern matcher core (DAG construction + rule matching) |
| `ra.h` / `ra.cc` | Register allocation: LinearScan + IRA graph coloring on MachineFunction |
| `backend_pipeline.h/cc` | BackendPipeline: composes InstructionSelector + RA + CodeEmitter |
| `emit.h` / `emit.cc` | LocationManager: variable → stack offset mapping |
| `emit_final.h/cc` | Code emission: MachineFunction → x86-64 AT&T assembly |
| `main.cc` | Entry point, CLI args, orchestrates the pipeline |

## Core Data Structures

### `anode` (anode_node*)
The universal tree node, modeled after GCC's `tree`. Everything is an `anode`:
- **Types**: `anode_type` (INTEGER_TYPE, POINTER_TYPE, FUNCTION_TYPE, etc.)
- **Declarations**: `anode_decl` (VAR_DECL, FUNCTION_DECL, PARM_DECL, etc.)
- **Expressions**: `anode_expr` with variable-length `operands[]`
- **Constants**: `anode_int_cst`, `anode_string_cst`, `anode_identifier`
- **SSA**: `anode_ssa_name` (versioned variable), `anode_phi` (phi node)
- **IR**: `anode_label`, `anode_ins` (machine instructions)

### `MachineFunction` / `MInsn` (`machine_insn.h`)
Machine-level IR after instruction selection:
- **MOp**: MOV_IMM, MOV_REG, LOAD, STORE, ADD, SUB, MUL, DIV, CMP, JCC, JMP, LABEL, CALL, RET, etc.
- **MInsn**: op, vd (dest vreg), vs[2] (src vregs), imm, fp_offset, cc, label
- **MachineFunction**: vector of MInsn, next_vreg counter, collect_live_intervals()
- **LiveInterval**: vreg, start, end, preg (assigned by RA), spill_slot

### `basic_block_t`
CFG basic block with: entry/exit stmts, pred/succ edges, SSA table, phi nodes, liveness info, decl context (scope).

### Key Macros
- `ANODE_CODE(t)` — node type code
- `ANODE_OPERAND(t, i)` — access ith operand of expression
- `ANODE_CHAIN(t)` — linked-list pointer
- `FOR_EACH_BB(b, start)` — iterate basic blocks
- `ENTRY_BLOCK_PTR` / `EXIT_BLOCK_PTR` — sentinel blocks

## Node Type System (`c-tree.def`)

Uses `DEFTREECODE(sym, name, class, arity)` where class is:
- `'t'` type, `'d'` declaration, `'c'` constant, `'e'` expression
- `'<'` comparison, `'1'` unary, `'2'` binary, `'s'` statement
- `'r'` reference, `'g'` IR label, `'i'` machine instruction

IR-level nodes: `IR_ASSIGN`, `IR_PHI`, `IR_SSA_NAME`, `IR_BRANCH`, `IR_JUMP`, `IR_GOTO`, `IR_LABEL`

Machine instruction nodes: `IRC_CMP`, `IRC_BRANCH`, `IRC_ADD/SUB/MUL/DIV`, `IRC_LOAD/STORE/PUSH`, `IRC_JMP_*`

## SSA Implementation

Two versions exist:

### v1 (`ssa_cons.cc`) — Cytron Algorithm
1. Compute dominance frontier (`ssa_DF`) and dominator tree (`ssa_D_Tree`)
2. `fill_the_defsite()` — collect def sites per variable
3. `place_phi()` — insert phi nodes at iterated dominance frontier
4. `rename()` — stack-based renaming pass (standard Cytron)
5. `rebuild()` — incremental SSA update (IDF recomputation)

### v2 (`ssa_cons2.cc`) — Braun-style On-the-fly
1. `fill_bb()` — walk blocks in order, rewrite operands on the fly
2. `read_variable()` — local lookup then recursive `read_var_recursive()`
3. `try_seal()` — seal blocks when all predecessors are filled
4. `seal_all_last()` — final seal for remaining unsealed blocks
5. `remove_trivial_phi()` / `simplify_phi()` — trivial phi elimination

## Current Pipeline (main.cc)

```cpp
yyparse();                            // Parse
build_func_cfg(top_ast_node);         // Build CFG
simplify_bb(ENTRY_BLOCK_PTR->next);   // Eliminate empty blocks
lower_bb(ENTRY_BLOCK_PTR->next);      // Lower to 3-addr IR
build_ssa_legacy(ENTRY_BLOCK_PTR->next);  // SSA construction
populate_ssa_table(ENTRY_BLOCK_PTR->next);
eliminate_phis(ENTRY_BLOCK_PTR->next);    // SSA deconstruction
resolve_ssa_names(ENTRY_BLOCK_PTR->next);
remove_dead_copies(ENTRY_BLOCK_PTR->next);

// Backend pipeline
auto *isel    = create_isel(isel_type);      // ISEL_DIRECT or ISEL_BURG
auto *ra      = create_mf_ra(ra_type);       // RA_LINEAR_SCAN or RA_IRA
auto *emitter = create_emitter(EMITTER_X86_64);
BackendPipeline pipeline(isel, ra, emitter);
pipeline.run(ENTRY_BLOCK_PTR->next);
```

## CLI Options

```bash
./lc                    # Default: BURG + IRA
./lc -direct            # Direct instruction selection
./lc -burg              # BURG instruction selection (default)
./lc -ra linear         # Linear scan RA
./lc -ra ira            # IRA graph coloring RA (default)
```

## Testing

```bash
./test/run_tests.sh           # Local tests (needs gcc)
./test/run_tests.sh 3060      # Tests on remote 3060
```

10 test cases: arith(8), div(5), sub(12), div_simple(14), div_test(16), for(45), ptr(42), ptr_simple(42), array(60), struct(7).
4 algorithm combinations: direct/burg × linear/ira = 40 tests total.

## Test Files

- `test/arith.c` — simple arithmetic (a+b)
- `test/div.c` — division (a/b)
- `test/sub.c` — subtraction and multiplication
- `test/div_simple.c` — division with 3 variables
- `test/div_test.c` — division + remainder
- `test/for.c` — for loop with sum

## Key Design Decisions

- GCC-inspired `anode` tree with `DEFTREECODE` macros — same pattern as GCC's `tree.def`
- Scope via `decl_context` / `decl_current` linked list on each basic block (stack-like esp/ebp model)
- Two SSA implementations for algorithm exploration
- Script-driven prototyping: Lua for SSA algorithms, Guile for AST visualization
- Standard backend pipeline: MInsn virtual registers → RA → physical register assembly
- Strategy pattern: InstructionSelector, MFRegisterAllocator, CodeEmitter are swappable
- Scripting dependencies (Lua/Guile) are optional — core pipeline works without them

## Csmith Testing

### How to Run

csmith output uses `#include "csmith.h"` and types like `int32_t`, so you must **preprocess with `gcc -E`** first, and **link with `-lm`** (for `fabsf` etc.):

```bash
CSMITH_INC="/usr/include/csmith"
SEED=1

# Generate
csmith -s $SEED --concise > /tmp/csm_$SEED.c

# Preprocess (resolve csmith.h, typedefs, etc.)
gcc -E -I$CSMITH_INC /tmp/csm_$SEED.c > /tmp/csm_$SEED.i

# Build reference (GCC)
gcc -w -O0 -o /tmp/csm_gcc_$SEED /tmp/csm_$SEED.i -lm
/tmp/csm_gcc_$SEED  # prints "checksum = XXXX"

# Build with LightC
./lc < /tmp/csm_$SEED.i > /tmp/csm_$SEED.s
gcc -o /tmp/csm_lc_$SEED /tmp/csm_$SEED.s -lm
/tmp/csm_lc_$SEED  # should print same "checksum = XXXX"
```

### Batch Test Script

```bash
for s in $(seq 1 100); do
    csmith -s $s --concise > /tmp/csm_$s.c 2>/dev/null
    gcc -E -I/usr/include/csmith /tmp/csm_$s.c > /tmp/csm_$s.i 2>/dev/null
    gcc -w -O0 -o /tmp/csm_gcc_$s /tmp/csm_$s.i -lm 2>/dev/null || continue
    timeout 10 /tmp/csm_gcc_$s | grep -o 'checksum = [0-9a-f]*' > /tmp/gc_$s.out
    ./lc < /tmp/csm_$s.i > /tmp/csm_$s.s 2>/dev/null || continue
    gcc -o /tmp/csm_lc_$s /tmp/csm_$s.s -lm 2>/dev/null || continue
    timeout 10 /tmp/csm_lc_$s | grep -o 'checksum = [0-9a-f]*' > /tmp/lc_$s.out
    diff /tmp/gc_$s.out /tmp/lc_$s.out && echo "PASS $s" || echo "FAIL $s"
done
```

### Feature Level Flags

csmith flags control which C features are used. Progressively harder:

| Level | Flags (add to `csmith -s SEED --concise`) | Description |
|-------|-------------------------------------------|-------------|
| L3-baseline | `--no-packed-struct --no-unions --no-bitfields --no-volatiles --no-volatile-pointers` | Structs, pointers, arrays |
| +volatile | `--no-packed-struct --no-unions --no-bitfields` | + volatile variables/pointers |
| +bitfield | `--no-packed-struct --no-unions --no-volatiles --no-volatile-pointers` | + bit-fields in structs |
| +union | `--no-packed-struct --no-bitfields --no-volatiles --no-volatile-pointers` | + unions |
| +packed | `--no-unions --no-bitfields --no-volatiles --no-volatile-pointers` | + `__attribute__((packed))` |
| FULL | *(no flags)* | All features |

### Current Pass Rates (seeds 1-200, FULL mode)

| Range | Pass | Wrong | Skip | Rate |
|-------|------|-------|------|------|
| 1-50 | 48 | 0 | 2 | **100%** |
| 51-100 | 43 | 2 | 5 | **96%** |
| 101-200 | 82 | 0 | 18 | **100%** |
| **Total** | **173** | **2** | **25** | **99%** |

Wrong-checksum seeds: 56, 79. All produce identical wrong checksums under both IRA and linear-scan → frontend/lower/codegen bugs, not RA-specific.

## Active Bugs

### csmith wrong-checksum (seeds 56, 79 — frontend, FULL mode)
All RA/ISel combinations produce identical wrong checksums → bug is in parser/lower, not backend.
- Minimum repro candidates: use `/usr/bin/creduce` (installed) — minimal hand-extracts pass in isolation.
- Seed 56 was previously a SIGFPE crash; the `emit_final.cc` div-by-zero guard converted it to wrong-checksum.

### safe_mul literal div-by-zero (FIXED)
csmith `safe_mul_func_uint16_t_u_u` uses `if (left > 65535ULL / right)`. When `right=0`, LC executes the `divq` and traps (FPE). Fix: added zero-check guard before division in `emit_final.cc` — when divisor is 0, skip division and set result to 0.

## Previously Fixed (csmith-related)
- **Two-register struct return from a pointer-deref (`return (*g_ptr);`)** (codegen_burg.cc): the two-eightbyte struct return path at the `MOP_RET_STRUCT2` site handled VAR_DECL globals and local-var sources, but had no branch for MEM_REF (return-via-pointer). When the IR was `MODIFY_EXPR(MEM_REF lhs, retval=MEM_REF)`, the code fell into the `else` (local-var) branch and read garbage from a wrong stack slot. Standalone repro: `struct S{int f0;u8 f1;u16 f2;u64 f3;}; static S g={…}; static S *volatile p=&g; static S make(){ return (*p); }` returned 0/garbage in lc. Fix: add a MEM_REF branch that loads each eightbyte through the pointer into a temp stack slot, then MOP_RET_STRUCT2 reads from the slot (mirrors the MEM_REF struct copy at codegen_burg.cc:1496+). Flipped csmith seed 181 to PASS; zero regressions across 1..200.
- **Comparison-operand widening missing (`int32_signed >= long_const`)** (codegen_burg.cc): companion to the store-widening fixes. The CMP path emitted `MOP_CMP` with `op_size = cmp_op_size` (e.g. 8 for int vs long), but didn't widen the operand vregs first. If vleft held a 32-bit signed value (e.g. -1 = 0xFFFFFFFF) loaded with `movl` (which zero-extends to 64-bit), the subsequent `cmpq` saw 4294967295 instead of -1 — so `-1 >= 0x609A8C4B` evaluated true. Fix: in LT/LE/GT/GE/EQ/NE_EXPR codegen, when `cmp_op_size > operand_size`, emit a widening MOV_REG (sign- or zero-extend per operand signedness) before MOP_CMP. Flipped csmith seed 174 to PASS; zero regressions across 1..200.
- **Narrow-to-wide *global/local* store dropped widening (`g_int64 = int32_expr`)** (codegen_burg.cc): companion to the MEM_REF fix — the VAR_DECL store path (used for `global = rhs` and `local = rhs`) had the same gap. For `g_41 = g_25` where `g_41` is `int64_t` and `g_25` is `int32_t`, lc emitted a 32-bit value into a vreg then stored it 64-bit, leaving the upper 32 bits as zero (instead of sign-extending). Fix: same widening insertion as the MEM_REF path, before MOP_STORE / MOP_STORE_GLOBAL. Flipped csmith seed 155 to PASS; zero regressions across 1..200.
- **Narrow-to-wide indirect store dropped widening (`*ptr = narrow_int`)** (codegen_burg.cc): in the `MEM_REF` store path for `MODIFY_EXPR`, the codegen emitted `MOP_STORE_IND` with `op_size = lhs_sz` but never widened the RHS value. For shapes like `(**g_1082) = (..., **l_2067)` where LHS is `int64_t*` and RHS evaluates to int32, the prior `MOP_LOAD_IND` only wrote 32 bits to the destination vreg, leaving the upper 32 bits garbage; the subsequent `movq` then stored that garbage into the int64 slot — producing patterns like `0xffffffff00000000` in csmith globals. Fix: before the store, when `lhs_sz > rhs_sz` and `rhs_sz ∈ {1,2,4}`, emit a widening `MOP_MOV_REG` (sign-extend or zero-extend per `rhs->type` signedness). Flipped csmith seed 128 to PASS; zero regressions across 1..200.
- **Single-register struct return truncated to 32 bits** (codegen_burg.cc): in the "Normal scalar return" branch (return value fits in one GP register, e.g. an 8-byte `struct S1`), `op_size` was set only for integer/pointer return types — aggregates fell through to the emitter default of 4 bytes. When IRA placed the value in a callee-saved reg (e.g. `%rbx`), the epilogue emitted `movl %ebx, %eax` and silently dropped the upper 4 bytes of the struct. Linear-scan masked the bug by allocating the value directly into `%rax`. Fix: add aggregate branch that sets `mov_ret.op_size = 8` for the single-register struct return path. Flipped csmith seed 98 to PASS under IRA; zero regressions across 1..200.
- **SSA construction treated MEM_REF stores as variable defs** (ssa_cons2.cc): `get_stmt_use_def` registered `MEM_REF(ptr,0)` as a def, causing SSA to create SSA_NAMEs for memory stores. This corrupted SSA variable tracking — stores through pointers could alias with unrelated variables after phi elimination. Fix: only register VAR_DECL/PARM_DECL/RESULT_DECL LHS as defs; for MEM_REF stores, register the pointer operand as a use instead.
- PARM_DECL as store target (codegen_burg.cc)
- Sign extension for narrow call args (emit_final.cc + codegen_burg.cc)
- GNU statement expressions `({ })` (lower.cc)
- Div/mod register clobber / FPE (emit_final.cc)
- Goto/label broken (codegen_burg.cc + parse.y)
- Continue in for loops → infinite loop (ssa_cons.cc)
- int64_t return truncated to 32-bit (codegen_burg.cc)
- int32_t return not sign-extended to int64_t (codegen_burg.cc)
- **PARM_DECL array type not decayed to pointer per C 6.7.6.3p7** (decl.cc): `char* argv[]` was getting ArrayType (size 0) → wrong stack offset → argc/argv overlap. Fix: in `build_parm_decl`, replace `get_array_type` with `get_pointer_type`.
- **lower_address took stack address of pointer-typed PARM_DECL** (lower.cc): For `argv[i]`, lower took `&argv` instead of `argv`'s value. Fix: in `lower_address`, return base directly when its type is pointer.
- Global struct field pointer initializer (main.cc: resolve_static_addr)
- Multi-word struct stack arg push order (codegen_burg.cc)
- sret pointer loaded from wrong register %rax instead of %rdi (codegen_burg.cc)
- sret pointer clobbered by function calls — spill to stack (codegen_burg.cc)
- **Static bitfield init — `int8_t f6` after `int f5:17` lost** (main.cc): the bitfield flushed `.long` for the full 4-byte storage unit, overwriting the byte where `f6` lives. Fix: only emit the bytes actually claimed by bitfield bits; the trailing non-bitfield field can reuse the rest of the unit.
- **Static bitfield init — bitfield sharing word with prior non-bitfield** (main.cc): `int8_t f1; unsigned f2:16` puts `f2`'s 4-byte unit on bytes 8-11, overlapping `f1` at byte 8. Fix: when `cur_offset > bf_unit_offset`, skip already-written bytes in the flush.
- **Static bitfield init — anonymous `:0` consumed an initializer element** (main.cc): the field/element loop advanced both index and `el` for `:0`, causing every following init to bind to the wrong field. Fix: skip `:0` without advancing `el`.
- **64-bit bitfield read/write hardcoded `int_ty`** (lower.cc): RMW for `uint64_t f:33` loaded/stored only 4 bytes. Fix: derive storage size from `fd->type->size()` and pick `int_ty`/`long_ty` accordingly; same fix on the COMPONENT_REF and ARROW_EXPR read paths.
- **Parser TypeBuilder state leaked across casts** (parse.y): `(unsigned long)sizeof(g)` left `unsigned_=true` in the TypeBuilder, so the next `(long)` cast in the same translation unit became `(unsigned long)` — flipping signed comparisons to unsigned. Fix: `reset_type_specifiers()` after `type_name` and `parameter_declaration` reductions.
- **Union with bitfield-only first field emitted only the used bytes** (main.cc): for `union U1 { signed f0:2; }`, the static init wrote 1 byte instead of `sizeof(union U1)`, corrupting following array elements. Fix: always pad to declared size; track `cur_offset` through the inline union zero-pad.
- **Packed bitfield layout did not span byte boundaries** (types.cc): `#pragma pack(1) struct { unsigned f0:10; signed f1:23; signed f2:29; }` was laid out as three separate 4-byte storage units instead of a single contiguous bit-stream. Fix: dedicated `is_packed_` path that places each bitfield at the next bit position regardless of declared storage type, and a byte-buffer accumulator in the static init code so packed runs longer than 64 bits emit correctly.
- **`#pragma pack(push/pop/N)` ignored** (token.l + parse.y): lexer silently dropped all `#`-lines, so `set_body(...)` was never told the struct was packed. Fix: parse `#pragma pack` in the lexer into a stack, expose via `get_pragma_pack()`, pass the flag to `set_body`.
- **Mixed signed/unsigned div/mod used only op0 signedness** (codegen_burg.cc): `(int64_t)-100 / (uint64_t)7` emitted `idiv` instead of `div`. Fix: route DIV/MOD signedness through `get_binop_unsigned` (same usual-arithmetic-conversion rules as `get_cmp_unsigned`).
- **`__builtin_va_*` variadic function support** (codegen_burg.cc + parse.y + token.l + types.cc): Full x86-64 SysV stdarg support: register save area in variadic prologue, `va_start`/`va_arg`/`va_end`/`va_copy` codegen, `%al` set before variadic calls.
- **printf 7+ args stack alignment** (codegen_burg.cc): x86-64 `printf` with 7+ arguments crashed due to stack misalignment. Fix: pad stack with 8 bytes when odd number of stack arguments to maintain 16-byte alignment before CALL.
- **`(*ptr).field` address computation** (lower.cc): `lower_address()` had no handler for `INDIRECT_REF`, causing `(*ptr).field` to load the struct value instead of computing `ptr + offset`. Fix: add `INDIRECT_REF` and `ARROW_EXPR` cases to return the pointer value directly.

## Known Issues & WIP

- Remaining ~2% csmith failures: 3 wrong-checksum seeds (128, 155, 174), 1 crash (56), 1 IRA-specific (98). Hard to bisect without `creduce`.
- `-direct` instruction selection emits bad assembly on large inputs (operand mismatch on `call`).
- Parser: tree check errors on some constructs
- Braun v2 SSA has bugs, not production-ready
- `rebuild()` function not enabled — incremental SSA update unavailable
