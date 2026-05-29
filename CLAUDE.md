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

### Current Pass Rates (seeds 1-100)

| Level | Pass | Fail | Skip | Rate |
|-------|------|------|------|------|
| L3-baseline | 90 | 1 | 9 | **99%** |
| +volatile | 93 | 0 | 7 | **100%** |
| +union | 87 | 1 | 12 | **99%** |
| +packed | 89 | 1 | 10 | **99%** |
| +bitfield | 64 | 23 | 13 | **74%** |
| FULL | 70 | 23 | 7 | **75%** |

**Key takeaway**: volatile, union, packed struct all work (~99%). Bitfields are at 74% (up from 70%). Remaining bitfield issues: struct layout edge cases, compound assignment through pointers.

## Active Bugs

### Bitfield codegen issues (main csmith gap)
~25% of bitfield test cases produce wrong checksums. Remaining causes: struct layout edge cases with mixed bitfield/non-bitfield fields, compound assignment through pointers to bitfield structs.

### Remaining scattered failures
- L3-baseline seed 60: wrong checksum
- Union: occasional failure
- Packed struct: occasional failure

## Previously Fixed (csmith-related)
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

## Known Issues & WIP

- **Bitfield codegen**: ~30% wrong-answer rate — main remaining csmith gap
- C99 features: pointers, arrays, structs (≤16B return, >16B sret), stack args, volatile, union, packed struct all work; bitfield codegen at 74% (layout + RMW + sign extension implemented)
- Parser: tree check errors on some constructs
- Braun v2 SSA has bugs, not production-ready
- `rebuild()` function not enabled — incremental SSA update unavailable
- Session history: `docs/session_history_csmith_debug.md`
