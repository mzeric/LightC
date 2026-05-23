# LightC - ANSI C Compiler

A self-built ANSI C compiler implementing modern retargetable design, inspired by GCC's architecture.

## Build

```bash
make clean && make
# Output binary: ./lc
```

### Dependencies
- **Required**: bison, flex, C++ compiler
- **Optional**: Lua (5.2/5.3/5.4/luajit) — auto-detected via pkg-config, enables SSA scripting
- **Optional**: Guile (2.0/2.2/3.0) — auto-detected via pkg-config, enables Scheme AST dump

Without Lua/Guile, the core pipeline (parse → CFG → lower → codegen) compiles and runs fine. The `HAVE_LUA`/`HAVE_GUILE` ifdef guards provide stub functions.

### To enable Lua/Guile on macOS
```bash
brew install lua pkg-config
# Makefile auto-detects; rebuild with: make clean && make
```

## Architecture & Pipeline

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

6 test cases: arith(8), div(5), sub(12), div_simple(14), div_test(16), for(45).
4 algorithm combinations: direct/burg × linear/ira = 24 tests total.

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

## Known Issues & WIP

- No C99 features: pointers, arrays, structs, function calls, global variables not yet supported
- Parser: tree check errors on some constructs
- Braun v2 SSA has bugs, not production-ready
- `rebuild()` function not enabled — incremental SSA update unavailable
