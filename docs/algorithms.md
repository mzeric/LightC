# LightC 编译器 — 算法文档

本文档记录 LightC 中各编译 pass 的核心算法实现，包括伪代码、数据结构、复杂度分析和具体示例。

---

## 1. 支配树计算 — Cooper-Harvey-Kennedy 迭代算法

**实现**：`dfa.cc: compute_dominance()`

**参考文献**：Cooper, Harvey, Kennedy. *A Simple, Fast Dominance Algorithm.* 2001.

### 算法

#### 第一步：DFS 后序遍历

从 start 节点做深度优先搜索，记录后序遍历序列。逆后序（RPO）即为迭代求解的访问顺序。

```
dfs_postorder(node, visited, order):
    visited += node
    for each succ of node:
        if succ not in visited:
            dfs_postorder(succ, visited, order)
    order.append(node)        // 后序：子节点处理完后再加自己
```

RPO = reverse(order)，保证支配者总在被支配者之前处理。

#### 第二步：迭代求解 idom

```
idom[start] = start
idom[其他] = NULL

repeat:
    changed = false
    for b in RPO (跳过 start):
        // 选第一个已处理的前驱作为初始 new_idom
        new_idom = 第一个 idom[p] != NULL 的前驱 p
        if new_idom == NULL: continue

        // 与其余已处理前驱求交集
        for each 其他前驱 p (idom[p] != NULL 且 p != new_idom):
            new_idom = intersect(new_idom, p)

        if idom[b] != new_idom:
            idom[b] = new_idom
            changed = true
until !changed
```

#### intersect finger 算法

求两个节点的最近公共支配者：

```
intersect(finger1, finger2):
    while finger1 != finger2:
        while rpo_number[finger1] > rpo_number[finger2]:
            finger1 = idom[finger1]     // 深的往上走
        while rpo_number[finger2] > rpo_number[finger1]:
            finger2 = idom[finger2]     // 深的往上走
    return finger1
```

RPO 编号越小的节点越靠近入口，所以编号大的沿 idom 链上升。

#### 第三步：构建支配树

```
idom[start] = NULL   // 入口没有支配者（约定）
for each (b, dom) in idom:
    if dom != NULL:
        ssa_IDOM[b] = dom           // 子 → 父映射
        ssa_D_Tree[dom].push(b)    // 父 → 子列表
```

### 数据结构

| 结构 | 类型 | 含义 |
|------|------|------|
| `ssa_IDOM` | `map<bb, bb>` | 直接支配者：子 → 父 |
| `ssa_D_Tree` | `map<bb, vector<bb>>` | 支配树：父 → 子列表 |
| `rpo_number` | `map<bb, int>` | 逆后序编号 |

### 复杂度

- 最坏 O(n²)（每轮遍历所有节点，最多 n 轮）
- 实际接近 O(n)：RPO 保证快速收敛，通常 2-3 轮迭代

### 示例

```
BB0 (entry) → BB1 → BB2 → BB3
                ↑     ↓
                └─────┘  (back edge)

RPO: [BB0, BB1, BB2, BB3]

迭代 1:
  idom[BB1] = BB0  (唯一前驱)
  idom[BB2] = intersect(BB1, BB3) — BB3 未处理，跳过 → BB1
  idom[BB3] = BB2  (唯一前驱)

迭代 2: 无变化，收敛

结果: idom = {BB1→BB0, BB2→BB1, BB3→BB2}
```

---

## 2. 支配边界计算

**实现**：`dfa.cc: compute_dominance_frontier()`

**参考文献**：Cytron, Ferrante, Rosen, Wegman, Zadeck. *Efficiently Computing SSA Form.* 1991.

### 定义

DF[n] = { y ∈ CFG | n 支配 y 的某个前驱，但 n 不严格支配 y }

直觉：y 是一个"汇合点"——控制流从 n 的路径和别的路径在 y 处汇合，但 n 又不完全支配 y。

### 算法（两步法）

#### 第一步：前驱扫描

对每个节点 b，检查其所有后继 y。如果 `idom[y] != b`，说明 b 支配了通向 y 的一条路径，但不支配 y 本身，因此 `y ∈ DF[b]`。

```
for each node b:
    for each succ y of b:
        if idom[y] != b:
            DF[b] += y
```

这一步捕获了"直接"支配边界——b 的后继中不被 b 支配的节点。

#### 第二步：自底向上传播

沿支配树自底向上传播。如果 b 的子节点 c 的支配边界中有节点 w，且 b 不严格支配 w，则 `w ∈ DF[b]`。

```
for b in reverse(RPO):       // 自底向上
    for each child c of b in D_Tree:
        for each w in DF[c]:
            if b 不严格支配 w:    // 从 w 沿 idom 链向上走，不经过 b
                DF[b] += w
```

**判断 "b 严格支配 w"**：从 w 沿 idom 链向上走，若经过 b 则 b 严格支配 w，否则不是。

```
dominates(b, w):
    runner = w
    while idom[runner] != NULL:
        runner = idom[runner]
        if runner == b: return true
    return false
```

### 数据结构

| 结构 | 类型 | 含义 |
|------|------|------|
| `ssa_DF` | `map<bb, set<bb>>` | 支配边界映射 |

### 示例

```
while 循环:
  BB2 (entry) → BB3 (cond) → BB5 (body) → BB3 (back edge)
                                └→ BB6 (exit)

idom: {3→2, 5→3, 6→3}

第一步（前驱扫描）:
  BB3 的后继: BB5 (idom[BB5]=BB3=BB3, 跳过), BB6 (idom[BB6]=BB3=BB3, 跳过)
  BB5 的后继: BB3 (idom[BB3]=BB2≠BB5, 加入) → DF[5] = {3}
  BB6 的后继: (无或 exit)

第二步（自底向上）:
  BB3 的子节点: BB5, BB6
    DF[BB5] = {3}: BB3 严格支配 BB3? 是 (BB3==BB3) → 不加入
    DF[BB6] = {}: 无

最终: DF[5] = {3}    // body 的支配边界是 cond（循环头）
```

**为什么 DF[3] 不含自身**：BB3 的前驱是 BB2 和 BB5。BB2 支配 BB3（BB2 是 BB3 的 idom），BB5 不支配 BB3。但 DF 定义要求 "n 支配 y 的**某个**前驱 但 n 不严格支配 y"。BB3 支配 BB5（BB3 是 BB5 的前驱之一），且 BB3 不严格支配 BB3（自身不算严格支配）。所以 DF[3] 应该包含 3。如果实现中 `dominates(b, w)` 对 `b==w` 返回 true，则第二步不会加入。实际中循环头的 DF 包含自身是正确的——变量在循环头需要 phi。

---

## 3. SSA 构建 — Cytron 算法

**实现**：`ssa_cons2.cc: build_ssa_legacy()`

**参考文献**：Cytron, Ferrante, Rosen, Wegman, Zadeck. *Efficiently Computing Static Single Assignment Form and the Control Dependence Graph.* TOPLAS 1991.

### 阶段 3a: fill_the_defsite — 收集定义点

遍历所有基本块的所有语句，提取每个变量在哪些块被定义。

```
fill_the_defsite(start):
    for each block b from start to EXIT:
        for each stmt in b:
            use, def = get_stmt_use_def(stmt)
            for each var in def:
                var_defsite[var] += b    // 记录 var 在 b 有定义
```

**get_stmt_use_def 递归规则**：
- `DECL_STMT`：声明中的每个变量 → def
- `MODIFY_EXPR`：LHS → def，RHS 递归提取 use
- `var_decl`（变量引用）→ use
- 常量（`integer_cst` 等）→ 忽略
- 其他表达式 → 递归子节点

**数据结构**：`var_defsite: map<anode, set<bb>>` — 每个变量的定义点集合

### 阶段 3b: place_phi — 插入 phi 节点

**算法**（Cytron Figure 6）：

```
place_phi(start):
    for each variable var in var_defsite:
        W = var_defsite[var]       // 工作列表 = 初始定义点
        orig = copy(W)             // 记录原始定义点
        C[var] = 0                 // 版本计数器初始化

        while W 非空:
            取出块 p ∈ W
            for each y ∈ DF[p]:             // p 的支配边界
                if y 还没有 var 的 phi:
                    insert_phi(var, y)       // 在 y 插入 var 的 phi
                    PHI[var] += y
                    if y ∉ orig:             // y 不是 var 的原始定义点
                        W += y               // phi 产生了新定义，继续传播
```

**直觉**：变量 var 在块 p 定义，var 的值可能到达 p 的支配边界中的块 y（y 有多个前驱，var 的定义能通过其中一个到达）。如果 y 还没有 var 的 phi，就插入一个。如果 y 本身不是 var 的原始定义点，那 y 的 phi 产生了新的定义，需要继续传播到 y 的支配边界。

**insert_phi 实现**：
```
insert_phi(var, block):
    phi = new anode_phi(block)           // 自动挂到 block->phi 链表
    phi.def_name = new anode_ssa_name(var)
    phi.def_name.def_stmt = phi
    for each predecessor of block:
        phi.targets.push_back(NULL)      // 初始为 NULL，rename 时填充
```

### 阶段 3c: rename — 栈式重命名

**算法**（Cytron Figure 8）—— 递归 DFS 遍历支配树：

```
rename(block):
    pop_map = {}    // 记录当前块压栈次数，用于弹栈恢复

    // 1. 处理当前块的 phi 定义
    for each phi in block.phi:
        C[var]++                         // 全局版本计数器递增
        phi.def_name.version = C[var]
        S[var].push(phi.def_name)        // 压入版本栈
        pop_map[var]++

    // 2. 处理普通语句
    for each stmt in block:
        use, def = get_stmt_use_def(stmt)

        // 2a. 替换 use 为栈顶版本
        for each use_ptr in use:
            if S[var].empty(): continue   // 未初始化变量保护
            *use_ptr = S[var].top()       // 替换 AST 中的变量引用

        // 2b. 为 def 创建新版本
        for each def_ptr in def:
            C[var]++
            new_name = new anode_ssa_name(var, C[var])
            S[var].push(new_name)
            pop_map[var]++
            *def_ptr = new_name           // 替换 AST 中的定义

    // 3. 填充后继 phi 的 targets
    for each successor succ of block:
        for each phi in succ.phi:
            j = which_pred_n(block, succ)    // block 是 succ 的第 j 个前驱
            if S[phi.var].empty(): continue  // 保护
            phi.targets[j] = S[phi.var].top()

    // 4. 递归处理支配树子节点
    for each child in D_Tree[block]:
        rename(child)                        // DFS

    // 5. 弹栈恢复
    for each (var, count) in pop_map:
        pop S[var] count 次
```

**关键数据结构**：
| 结构 | 类型 | 含义 |
|------|------|------|
| `C` | `map<anode, int>` | 每个变量的版本计数器 |
| `S` | `map<anode, stack<anode_ssa_name*>>` | 每个变量的版本栈 |
| `pop_map` | `map<anode, int>` | 当前块压栈次数（用于弹栈恢复） |

**which_pred_n**：确定 block 是 succ 的第几个前驱，用于填充 `phi.targets[j]` 的正确位置。

**安全保护**：在 `S[var].top()` 前检查 `.empty()`，防止未初始化变量导致 SIGSEGV。

### 示例

```
if/else 程序:
  BB1: x = 1
  BB2: x = 2
  BB3: # x_3 = PHI <x_1(BB1), x_2(BB2)>

fill_the_defsite:  var_defsite[x] = {BB1, BB2}
place_phi:         DF[BB1] ∪ DF[BB2] 包含 BB3 → insert_phi(x, BB3)
rename:
  rename(BB1): C[x]=1, x_1 = new, S[x] = [x_1]
  rename(BB2): C[x]=2, x_2 = new, S[x] = [x_1, x_2]
  rename(BB3):
    phi: C[x]=3, x_3 = new, S[x] = [x_1, x_2, x_3]
    填充后继 phi: (无)
    pop 1 次
  回到 BB2: pop 1 次, S[x] = [x_1]
  回到 BB1: pop 1 次, S[x] = []

phi targets 填充:
  BB1 → BB3: phi.targets[0] = S[x].top() = x_1
  BB2 → BB3: phi.targets[1] = S[x].top() = x_2
```

---

## 4. populate_ssa_table — SSA Table 桥接

**实现**：`dfa.cc: populate_ssa_table()`

### 问题

Cytron rename 通过直接替换 AST 中的指针来工作（`*use_ptr = new_name`），不维护额外的映射表。但下游的 `verify_ssa` 和 `dfa_handle` 需要通过 `ssa_table` 查找定义。这个函数在两种表示之间建立桥接。

### 算法

```
populate_ssa_table(start):
    for each block b from start to EXIT:
        ssa_table = b->ssa_table  (若为 NULL 则 new)

        // 1. phi 定义
        for each phi in b.phi:
            ssa_table[phi.def_name] = phi

        // 2. 普通语句中的 SSA 定义
        for each stmt in b.entry:
            if stmt is MODIFY_EXPR:
                lhs = stmt.operand[0]
                if lhs is IR_SSA_NAME:
                    ssa_table[lhs] = stmt.operand[1]    // name → def value
```

### 数据结构

`ssa_table_t: map<anode_ssa_name*, anode>` — 每个 BB 维护一个从 SSA name 到其定义值的映射。

### 为什么需要

| 来源 | 查找方式 | 用途 |
|------|----------|------|
| Cytron rename | AST 内联替换 | SSA 构建本身 |
| ssa_table | 哈希表查找 | verify_ssa, dfa_handle |

`populate_ssa_table` 将 Cytron 的内联结果提取到 ssa_table，供下游 pass 使用。

---

## 5. verify_ssa — SSA 不变量验证

**实现**：`dfa.cc: verify_ssa()`

### 检查的 6 个不变量

#### 不变量 1：phi 操作数数量 == 前驱数量

```
for each phi in block:
    assert phi.targets.size() == count_preds(block)
```

phi 的每个 target 对应一个前驱块传来的值。如果数量不匹配，说明 `insert_phi` 或 `rename` 有 bug。

#### 不变量 2：phi targets 不为 NULL

```
for each phi in block:
    for i = 0 to phi.targets.size():
        assert phi.targets[i] != NULL
```

rename 完成后，所有 target 都应该被填充。NULL 意味着某个前驱块没有被 rename 访问到。

#### 不变量 3：phi targets 是 IR_SSA_NAME 类型

```
for each phi.targets[i]:
    assert anode_code(targets[i]) == IR_SSA_NAME
        || targets[i] == &undefine_variable
```

#### 不变量 4：SSA name version > 0

```
for each phi.def_name:
    assert phi.def_name.version > 0

for each entry in ssa_table:
    assert entry.key.version > 0
```

version 为 0 或负数说明 rename 没有正确分配版本号。

#### 不变量 5：定义可达性

对 ssa_table 中的每个 use，确保其定义可以在某个块中找到：

```
find_def_block(name, start):
    // 搜索 1: ssa_table
    for each block:
        if ssa_table has name: return block

    // 搜索 2: phi def_names (Cytron 算法)
    for each block:
        for each phi:
            if phi.def_name == name: return block

    // 搜索 3: AST 中的 MODIFY_EXPR LHS (Cytron inline rename)
    for each block:
        for each stmt:
            if stmt is MODIFY_EXPR and LHS == name: return block

    return NULL   // 未定义
```

三级搜索兼容 Cytron 的内联替换方式和 ssa_table 方式。

#### 不变量 6：定义支配使用

对非 phi 使用，定义块必须支配使用块：

```
dominates(def_block, use_block):
    if def_block == use_block: return true
    runner = use_block
    while idom[runner] != NULL:
        runner = idom[runner]
        if runner == def_block: return true
    return false
```

这是 SSA 的核心性质：每个使用只能被其定义支配的定义到达。

---

## 6. dump_ssa — GCC 风格 SSA 输出

**实现**：`dfa.cc: dump_ssa()`

### 输出格式

模仿 GCC 的 `-fdump-tree-ssa` 输出：

```
<bb 4>:
  # sum_3 = PHI <sum_4(6), sum_2(3)>
  # i_3 = PHI <i_4(6), i_2(3)>
  ; ir_label
  if (lt_expr) goto <bb target>
  goto <bb ir_label>
```

phi 格式：`变量_版本 = PHI <来源1(前驱块号), 来源2(前驱块号)>`

语句格式：
- `x_2 = 0;` — 赋值（LHS = RHS）
- `if (cond) goto <bb target>` — 条件跳转
- `goto <bb label>` — 无条件跳转
- `; decl` — 声明
- `; expr` — 表达式语句

---

## 7. While 循环 CFG 构建

**实现**：`ssa_cons.cc: build_while_cfg()`

### 问题

之前的实现先构建 body 再构建 cond，CFG 是线性链 `entry → body → cond → exit`，没有回边。导致 DF=0，phi 不会插入。

### 修复后的算法

```
build_while_cfg(while_stmt, list, before):
    while_cond = WHILE_COND(while_stmt)
    while_body = WHILE_CLAUSE(while_stmt)

    // 创建 label 和 IR 语句
    ir_jmp_body  = IR_JUMP(while_cond, label_while_body)   // 条件跳转
    ir_goto_cond = IR_GOTO(label_while_cond)                // 回边跳转
    ir_goto_exit = IR_GOTO(label_while_exit)                // 退出跳转

    // 1. 构建条件块
    cond_bb = build_cfg(ir_jmp_body, list, before, "while_cond")
    bb_insert_first(cond_bb, label_while_cond)
    bb_add_stmt(cond_bb, ir_goto_exit)
    cond_bb->succ->flag = EDGE_TRUE          // fall-through = 条件为真

    // 2. 构建循环体
    body_bb = build_cfg(while_body, cond_bb, cond_bb, "while body")
    bb_insert_first(body_bb, label_while_body)

    // 3. 回边: body → cond
    bb_add_stmt(last_bb(body_bb), ir_goto_cond)
    make_edge(last_bb(body_bb), cond_bb, EDGE_PASSTHROUGH)

    // 4. 退出块
    exit_bb = new_basic_block(NULL, body_bb, "while_exit")
    bb_add_stmt(exit_bb, label_while_exit)
    make_edge(cond_bb, exit_bb, EDGE_FALSE)   // 条件为假 = 退出
```

### 生成的 CFG 结构

```
entry → cond_bb ─EDGE_TRUE→ body_bb ─EDGE_PASSTHROUGH→ cond_bb (back edge)
            │                      │
            └EDGE_FALSE→ exit_bb   └(循环体语句)
```

### 为什么 EDGE_TRUE/EDGE_FALSE 重要

支配边界计算依赖 CFG 边的拓扑。如果所有边都是默认的 flag=0：
- `compute_dominance_frontier` 会把所有后继都加入 DF
- 导致过多 phi 节点（在不需要的地方也插入 phi）

正确的边标记让 DF 精确反映控制流语义：
- `EDGE_TRUE`：条件为真时走这条边（cond → body）
- `EDGE_FALSE`：条件为假时走这条边（cond → exit）
- `EDGE_PASSTHROUGH`：无条件跳转（body → cond 回边）

---

## 8. For 循环 CFG 构建

**实现**：`ssa_cons.cc: build_for_cfg()`

### 算法

与 while 循环结构类似，但多了 init 和 increment 部分。

```
build_for_cfg(for_stmt, list, before):
    for_init = OPERAND(for_stmt, 0)    // i = 0
    for_cond = OPERAND(for_stmt, 1)    // i < 10
    for_expr = OPERAND(for_stmt, 2)    // i = i + 1
    for_body = OPERAND(for_stmt, 3)    // { sum = sum + i; }

    // 创建 IR 语句
    ir_jmp_body  = IR_JUMP(for_cond, label_for_body)
    ir_goto_cond = IR_GOTO(label_for_cond)
    ir_goto_exit = IR_GOTO(label_for_exit)

    // 1. 构建初始化块
    init_bb = build_cfg(for_init, list, before, "for_init")

    // 2. 构建条件块
    cond_bb = build_cfg(ir_jmp_body, init_bb, init_bb, "for_cond")
    bb_insert_first(cond_bb, label_for_cond)
    bb_add_stmt(cond_bb, ir_goto_exit)
    cond_bb->succ->flag = EDGE_TRUE

    // 3. 构建循环体
    body_bb = build_cfg(for_body, cond_bb, cond_bb, "for_body")
    bb_insert_first(body_bb, label_for_body)

    // 4. 递增表达式追加到循环体末尾
    if for_expr:
        ir_expr = EXPR_STMT(for_expr)
        bb_add_stmt(last_bb(body_bb), ir_expr)

    // 5. 回边: body → cond
    bb_add_stmt(last_bb(body_bb), ir_goto_cond)
    make_edge(last_bb(body_bb), cond_bb, EDGE_PASSTHROUGH)

    // 6. 退出块
    exit_bb = new_basic_block(NULL, body_bb, "for_exit")
    bb_add_stmt(exit_bb, label_for_exit)
    make_edge(cond_bb, exit_bb, EDGE_FALSE)
```

### 生成的 CFG 结构

```
init_bb → cond_bb ─EDGE_TRUE→ body_bb ─EDGE_PASSTHROUGH→ cond_bb (back edge)
              │           │
              │           └(循环体 + increment expr)
              └EDGE_FALSE→ exit_bb
```

### 与旧实现的区别

| 方面 | 旧实现 | 新实现 |
|------|--------|--------|
| init 位置 | 混在当前 BB 中 | 独立 init_bb |
| cond 边标记 | 无（默认 flag=0） | EDGE_TRUE / EDGE_FALSE |
| body 回边 | 无 | EDGE_PASSTHROUGH 到 cond_bb |
| exit 边 | EDGE_PASSTHROUGH | EDGE_FALSE |
| COMPOUND_DS_OUTER | 访问未初始化字段（crash） | 使用 current_decl_context |

---

## 9. DFA 活跃分析

**实现**：`dfa.cc: dfa_handle()`

### 算法：经典逆向数据流

#### 阶段 9a: build_bb_use_def — 收集块级 use/def

```
build_bb_use_def(b):
    // phi 节点
    for each phi in b.phi:
        b->def += phi.def_name.var        // phi 定义变量
        for each target in phi.targets:
            b->use += target.var           // phi 使用来自前驱的值

    // 普通语句
    for each stmt in b.entry:
        walk stmt 递归提取 use 和 def
        // 变量先 use 后 def → 算 use（向上暴露的使用）
        // 变量先 def 后 use → 算 def（kill 掉 use）
```

#### 阶段 9b: compute_bb_liveness — 迭代求解活跃方程

**逆向数据流方程**：

```
in[b]  = use[b] ∪ (out[b] - def[b])
out[b] = ∪ in[s]    for s ∈ succ(b)
```

- `in[b]`：进入 b 时活跃的变量集合
- `out[b]`：离开 b 时活跃的变量集合
- `use[b]`：b 中向上暴露的使用（在 b 中使用且使用前未被 b 定义）
- `def[b]`：b 中定义的变量集合

**迭代直到收敛**：

```
repeat:
    changed = false
    for each block b (逆后序):
        new_out = ∪ in[s] for s ∈ succ(b)
        new_in  = use[b] ∪ (new_out - def[b])
        if new_in != in[b] or new_out != out[b]:
            changed = true
        in[b] = new_in
        out[b] = new_out
until !changed
```

#### 阶段 9c: compute_stmt_live — 语句级活跃信息

从块级 out 集合反向传播，计算每条语句后的活跃变量集合：

```
compute_stmt_live(b):
    live = out[b]    // 从块出口的活跃集合开始
    for stmt in reverse(b->entry):   // 反向遍历
        stmt.live = copy(live)
        // 先处理 use：如果变量在 stmt 中被使用，加入 live
        // 再处理 def：如果变量在 stmt 中被定义，从 live 中移除
```

---

## 附录：数据结构速查

| 结构 | 文件 | 含义 |
|------|------|------|
| `ssa_IDOM` | `ssa_cons2.cc` | 直接支配者映射 (子→父) |
| `ssa_D_Tree` | `ssa_cons2.cc` | 支配树 (父→子列表) |
| `ssa_DF` | `ssa_cons2.cc` | 支配边界映射 |
| `var_defsite` | `ssa_cons2.cc` | 变量定义点集合 |
| `C` | `ssa_cons2.cc` | SSA 版本计数器 |
| `S` | `ssa_cons2.cc` | SSA 版本栈 |
| `ssa_table_t` | `anode.h` | 块级 SSA name → def 映射 |
| `anode_phi` | `anode.h` | phi 节点 (def_name, targets, users) |
| `anode_ssa_name` | `anode.h` | SSA 版本化变量 (var, version, def_stmt) |
| `EDGE_TRUE` | `anode.h` | 条件为真的边标记 |
| `EDGE_FALSE` | `anode.h` | 条件为假的边标记 |
| `EDGE_PASSTHROUGH` | `anode.h` | 无条件跳转的边标记 |