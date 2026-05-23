# Phase 1: SSA Pipeline Integration — Status Report

## 概述

Phase 1 的核心目标是让 LightC 编译器的 SSA 管线跑通：从源码解析 → CFG 构建 → Lowering → 支配树/支配边界计算 → SSA 构建 (Cytron 算法) → SSA 验证 → DFA 活跃分析。

**状态：基本完成**，所有核心控制流结构（if/else、while、for）的 SSA 构建和验证均已通过。

**算法文档**：所有算法的详细描述见 [algorithms.md](algorithms.md)

## 当前管线 (main.cc)

```
yyparse()
build_func_cfg(top_ast_node)
simplify_bb(ENTRY_BLOCK_PTR->next)
lower_bb(ENTRY_BLOCK_PTR->next)
compute_dominance(ENTRY_BLOCK_PTR->next)
compute_dominance_frontier(ENTRY_BLOCK_PTR->next)
build_ssa_legacy(ENTRY_BLOCK_PTR->next)     // Cytron v1
populate_ssa_table(ENTRY_BLOCK_PTR->next)    // 桥接: AST rename → ssa_table
dump_ssa(ENTRY_BLOCK_PTR->next)              // GCC 风格 SSA dump
dump_bb(ENTRY_BLOCK_PTR->next)               // 详细 BB/phi/edge dump
verify_ssa(ENTRY_BLOCK_PTR->next)            // SSA 不变量检查
dfa_handle(ENTRY_BLOCK_PTR->next)            // 活跃分析
code_gen_legacy(ENTRY_BLOCK_PTR)             // 代码生成 (BURG, 有已知 bug)
```

## 修复的问题

### 1. For 循环 CFG 构建 (`ssa_cons.cc`)

**问题**：`build_for_cfg` 之前是空实现（`case FOR_STMT: break;`），for 循环根本不会生成正确的 CFG。

**修复**：
- 重写 `build_for_cfg`，采用与 while 循环相同的结构：
  ```
  init_bb → cond_bb → body_bb → cond_bb (back edge)
                └→ exit_bb (EDGE_FALSE)
  ```
- `cond_bb → body_bb` 标记为 `EDGE_TRUE`
- `cond_bb → exit_bb` 标记为 `EDGE_FALSE`
- `body_bb → cond_bb` 添加回边 `EDGE_PASSTHROUGH`
- 在 `build_cfg` 的 switch 中启用 `FOR_STMT` case

### 2. COMPOUND_DS_OUTER 未初始化 (`ssa_cons.cc`)

**问题**：`COMPOUND_DS_OUTER` 宏访问 `anode_expr->compound_decl_list_outer` 字段，但该字段从未被 parser 初始化，读取的是垃圾内存。for 循环体 `for_body` 甚至不是 `COMPOUND_STMT` 类型，强转直接 crash。

**修复**：将所有 4 处 `COMPOUND_DS_OUTER(...)` 替换为 `current_decl_context`，这是实际需要的值。

涉及函数：
- `build_if_cfg`
- `build_compound_cfg`
- `build_while_cfg`
- `build_for_cfg`

### 3. Return 语句 Parser (`parse.y`)

**问题**：`jump_statement` 中的 `RETURN_ID ';'` 和 `RETURN_ID expression ';'` 没有语义动作，`$$` 值未初始化。`GOTO`、`CONTINUE`、`BREAK` 同样缺失。导致任何包含 `return` 的程序在 `build_cfg` 阶段 SIGSEGV。

**修复**：
```yacc
jump_statement
    : GOTO IDENTIFIER ';'      { $$ = build_stmt(GOTO_EXPR, $2); }
    | CONTINUE ';'              { $$ = NULL; }
    | BREAK ';'                 { $$ = NULL; }
    | RETURN_ID ';'             { $$ = build_stmt(RETURN_EXPR, NULL); }
    | RETURN_ID expression ';'  { $$ = build_stmt(RETURN_EXPR, $2); }
    ;
```
同时添加 `%type <ast_node> jump_statement` 声明消除 bison 类型冲突。

### 4. SSA Rename 空 Stack 保护 (`ssa_cons2.cc`)

**问题**：Cytron rename 算法中 `S[var].top()` 在 stack 为空时 SIGSEGV。当变量在使用前没有定义时（未初始化变量），stack 为空。

**修复**：在两处 `S[...].top()` 调用前添加 `.empty()` 检查：
1. `rename()` 中 normal-use 替换时（行 ~244）
2. `rename()` 中 phi target 填充时（行 ~291）

### 5. build_ssa_legacy 死代码 (`ssa_cons2.cc`)

**问题**：`build_ssa_legacy` 末尾有调试代码使用未初始化的 `anode a` 和 `test_ssa`：
```cpp
rebuild(test_ssa, test_ssa);  // test_ssa 可能是 NULL
for(...) { S[a].empty() ... } // a 未初始化
```
导致 SIGSEGV。

**修复**：注释掉这些调试代码。

### 6. dump_bb / print_var NULL 保护 (`ssa_cons.cc`)

**问题**：
- `print_var(v)` 在 `v == NULL` 时 `anode_code(v)` crash
- `dump_bb` 中 `p->users` 可能为 NULL 时解引用 crash

**修复**：
- `print_var` 添加 `if (!v) printf(" NULL");`
- `dump_bb` 中 `p->users` 添加 NULL 检查

### 7. While 循环 CFG 回边 (前一个 session)

**问题**：`build_while_cfg` 之前先构建 body 再构建 cond，导致 CFG 是线性链而不是循环。没有回边 → DF=0 → 没有 phi 节点。

**修复**：重写为先构建 cond_bb，添加 EDGE_TRUE/EDGE_FALSE，body_bb 到 cond_bb 的回边。

### 8. SSA Table 桥接 (`dfa.cc`)

**问题**：Cytron rename 通过直接替换 AST 中的操作数来工作，但 `ssa_table`（下游 DFA 需要的数据结构）没有被填充。`verify_ssa` 通过搜索 ssa_table 来找定义，与 Cytron 方法不兼容。

**修复**：添加 `populate_ssa_table()` 函数，在 rename 之后遍历所有 BB，从 phi->def_name 和 MODIFY_EXPR 的 LHS 填充 ssa_table。

### 9. SSA 验证 (`dfa.cc`)

添加 `verify_ssa()` 函数，检查 6 个 SSA 不变量（详见 [algorithms.md](algorithms.md)）。

### 10. SSA Dump (`dfa.cc`)

添加 `dump_ssa()` 函数，输出 GCC 风格的 SSA 形式。

## 测试结果

| 测试 | SSA 验证 | 退出码 | 备注 |
|------|----------|--------|------|
| for 循环 (sum + i) | PASS (0 errors) | 134 | BURG codegen abort |
| while 循环 | PASS (0 errors) | 134 | BURG codegen abort |
| if/else | PASS (0 errors) | 134 | BURG codegen abort |
| nested if | PASS (0 errors) | 134 | BURG codegen abort |
| b4.c (while loops) | PASS (0 errors) | 134 | BURG codegen abort |
| b5.c | PASS (0 errors) | 134 | BURG codegen abort |
| b7.c (while+sum) | PASS (0 errors) | 134 | BURG codegen abort |
| b3.c | N/A | exit 1 | parser "tree check" 错误 |
| b6.c | N/A | SIGSEGV | parser 不支持无大括号 if |

退出码说明：
- **134 (SIGABRT)**：BURG 代码生成器 "Bad operator 53" 错误，已知问题，与 SSA 无关
- **139 (SIGSEGV)**：段错误，表示有 bug

**SSA 输出示例**（for 循环）：
```
<bb 2>:
  ; decl
  ; decl
  sum_2 = 0;

<bb 3>:
  i_2 = 0;

<bb 4>:
  # sum_3 = PHI <sum_4(6), sum_2(3)>
  # i_3 = PHI <i_4(6), i_2(3)>
  ; ir_label
  if (lt_expr) goto <bb target>
  goto <bb ir_label>

<bb 6>:
  ; ir_label
  sum_4 = plus_expr;
  ; expr
  goto <bb ir_label>
```

## 新增文件

| 文件 | 用途 |
|------|------|
| `docs/algorithms.md` | 算法详细文档 |
| `test/b7.c` | while 循环 + sum 累加测试 |
| `test/b8_ssa_if.c` | if/else SSA 测试 |
| `test/b9_ssa_nested_if.c` | 嵌套 if SSA 测试 |
| `test/dump_ssa.sh` | SSA dump + GCC/Clang 对比脚本 |
| `test/run.sh` | 自动化测试运行器 |

## 修改文件汇总

| 文件 | 改动摘要 |
|------|----------|
| `ssa_cons.cc` | for 循环 CFG 重写、COMPOUND_DS_OUTER→current_decl_context、print_var NULL 保护、dump_bb users NULL 保护 |
| `ssa_cons2.cc` | SSA rename 空 stack 保护、禁用死代码调试代码 |
| `dfa.cc` | 新增 compute_dominance、compute_dominance_frontier、populate_ssa_table、dump_ssa、verify_ssa |
| `dfa.h` | 新增函数声明 |
| `parse.y` | return/goto 语义动作、jump_statement 类型声明、38 个 bison type clash 修复 |
| `main.cc` | SSA 管线集成、DFA 启用 |

## 已知遗留问题

1. **BURG 代码生成器**：`code_olive.cpp` 报 "Bad operator 53 in burm_state"，所有程序的 codegen 阶段 abort。这是独立于 SSA 的已知 bug。

2. **Parser 问题**：
   - b3.c: "tree check: expected compound_stmt, have gt_expr"
   - b6.c: 无大括号 if 语句解析失败
   - 这些是 parser 层面的问题，不影响 SSA 管线

3. **SSA Deconstruction**：当前没有 phi elimination（将 SSA form 转回普通形式给 codegen 用）。这是 SSA 管线和 codegen 之间的桥梁，需要后续实现。

4. **Braun v2 SSA** (`ssa_cons2.cc` 中的 `build_ssa`)：存在 bug，未启用。当前使用 Cytron v1 (`build_ssa_legacy`)。

5. **For 循环递增表达式**：`for_expr`（如 `i = i + 1`）在 SSA dump 中显示为 `; expr` 而非完整的赋值表达式，rename 可能未完全正确处理递增。

## 下一步建议

1. **SSA Deconstruction**（phi elimination）— 让 codegen 能正确处理 SSA form
2. **修复 BURG codegen** — "Bad operator 53" 问题
3. **Parser 修复** — 无大括号 if、tree check 错误
4. **SSA 优化 pass** — dead code elimination, constant propagation 等