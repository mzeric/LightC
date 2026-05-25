# Lower 分层架构

## 管线总览

```
Source
  → Lexer (token.l)
  → Parser (parse.y)           — AST
  → Semantic (semantic.cc)     — 类型推导 + 类型检查
  → CFG (anode.cc)             — 基本块 + 控制流边
  → Simplify (anode.cc)        — 合并空块
  → lower-pre (lower.cc)       — 表达式线性化（SSA 之前）
  → SSA (ssa_cons.cc)          — Cytron 算法构建 SSA
  → lower-a (lower.cc)         — 结构归一化（SSA 之后，保持 SSA 不变性）
  → SSA Deconstruct            — phi 消除 + SSA name 解析
  → isel (codegen_burg.cc)     — lower-b: IR → MachineFunction (vregs)
  → RA (ra.cc)                 — vregs → 物理寄存器
  → Emit (emit_final.cc)       — MachineFunction → x86-64 汇编
```

## 三阶段 Lower 设计

### lower-pre（SSA 之前）

**位置**：`main.cc` 中 `simplify_bb` 之后、SSA 构建之前

**职责**：线性化复杂表达式，创建临时变量。临时变量会被 SSA 处理。

**做什么**：
- 嵌套表达式线性化：`a + b * c` → `t1 = b * c; t2 = a + t1`
- 自增自减展开：`i++` → `t = i; i = i + 1; use t`
- 函数调用参数线性化

**不做**：
- ARRAY_REF → MEM_REF 变换（留给 lower-a）
- 指针缩放（留给 lower-b）

**输出**：替换 `b->entry`（SSA 读 `b->entry`，所以会处理 lower-pre 的输出）

**关键约束**：可以自由创建临时变量，因为 SSA 会处理它们。

**注意事项**：
- `build_cfg` 可能创建空块（`b->entry` 中有 NULL 值的 list 节点）
- 下游消费者（SSA、dfa）必须对 `ANODE_VALUE(stmt) == NULL` 做防御性检查

---

### lower-a（SSA 之后，SSA deconstruct 之前）

**位置**：`main.cc` 中 `populate_ssa_table` 之后、`eliminate_phis` 之前

**职责**：结构归一化——把高层 AST 节点转为低层节点，不创建新定义。

**做什么**：
| 输入节点 | 输出节点 |
|---------|---------|
| `ARRAY_REF[a, i]` | `MEM_REF[ADDR_EXPR(a) + i * elem_size, 0]` |
| `INDIRECT_REF[p]` | `MEM_REF[p, 0]` |
| `COMPONENT_REF[s, field]` | `MEM_REF[ADDR_EXPR(s), field_offset]` |
| `ARROW_EXPR[p, field]` | `MEM_REF[p, field_offset]` |
| `NEGATE_EXPR[x]` | `MINUS_EXPR[0, x]` |

**不做**：
- **不创建临时变量**（保持 SSA 不变性）
- 不做指针缩放（留给 lower-b）
- 不线性化（表达式树保持嵌套）

**输出**：原地修改 `b->entry` 中的 AST 节点。

**关键约束**：
- 每个 `IR_SSA_NAME` 仍然只有一个定义点
- 不引入新的 `IR_SSA_NAME` 定义
- 不修改 `MODIFY_EXPR` 的 LHS（如果是 `IR_SSA_NAME`）
- 只修改 RHS 中的子表达式类型

**示例**：
```
// 输入（SSA 形式）
a_1[i_2] = 10;

// 输出（归一化后，SSA 不变）
MEM_REF[ADDR_EXPR(a_1) + i_2 * 4, 0] = 10;
```

---

### lower-b（isel 内部）

**位置**：`codegen_burg.cc` 的 `emit_from_dag` / `emit_expr` / `emit_stmt`

**职责**：IR → MachineFunction 翻译，包括指针缩放、地址计算、指令选择。

**做什么**：
- 指针算术缩放：`PLUS_EXPR(ptr, int)` → `ADD ptr, int * elem_size`
- 地址计算：`ADDR_EXPR(var)` → `MOP_LEA`
- 内存间接访问：`MEM_REF[base, 0]` → `MOP_LOAD_IND` / `MOP_STORE_IND`
- `MEM_REF[base, offset]` → `ADD base, offset` + `MOP_LOAD_IND` / `MOP_STORE_IND`
- 所有标准二元/一元运算 → 对应 MOp

**特点**：
- 读 IR，不修改 IR（SSA 不受影响）
- 生成 MachineFunction（独立的 vreg 空间）
- 递归处理嵌套表达式树（`emit_from_dag` 递归下降）

---

## SSA 与 Lower 的关系

```
                    ┌─────────────────────────────┐
                    │  lower-pre: 线性化           │
                    │  可以创建临时变量             │
                    └──────────┬──────────────────┘
                               │
                    ┌──────────▼──────────────────┐
                    │  SSA 构建                    │
                    │  临时变量被 SSA 处理          │
                    └──────────┬──────────────────┘
                               │
                    ┌──────────▼──────────────────┐
                    │  lower-a: 结构归一化         │
                    │  不创建新定义，保持 SSA       │
                    └──────────┬──────────────────┘
                               │
                    ┌──────────▼──────────────────┐
                    │  SSA Deconstruct             │
                    │  phi 消除 + name 解析        │
                    └──────────┬──────────────────┘
                               │
                    ┌──────────▼──────────────────┐
                    │  isel (lower-b)              │
                    │  IR → MachineFunction        │
                    │  独立 vreg 空间              │
                    └──────────┬──────────────────┘
                               │
                    ┌──────────▼──────────────────┐
                    │  RA                          │
                    │  vregs → 物理寄存器           │
                    └──────────┬──────────────────┘
                               │
                    ┌──────────▼──────────────────┐
                    │  Emit                        │
                    │  MachineFunction → assembly  │
                    └─────────────────────────────┘
```

### 关键约束

1. **lower-pre 在 SSA 之前**：创建的临时变量会被 SSA 处理，不需要手动管理
2. **lower-a 保持 SSA 不变性**：只做结构变换，不引入新定义。每个 SSA name 仍然只有一个定义点
3. **lower-b 不修改 IR**：isel 读 IR 产出 MachineFunction，IR 保持 SSA 形式不变
4. **RA 不依赖 SSA**：RA 操作 MachineFunction 的 vreg，和 IR 的 SSA name 无直接关系

## RA 的数据流

```
IR (SSA names)
  → SSA deconstruct: IR (普通变量)
  → isel: MachineFunction (vregs + LiveInterval)
  → RA: MachineFunction (vregs → pregs)
  → emit: x86-64 assembly
```

- RA 的输入是 MachineFunction，不是 IR
- isel 创建新的 vreg 空间，和 IR 的变量名解耦
- RA 根据 `LiveInterval`（活跃区间）分配物理寄存器
- 溢出的 vreg 分配栈槽（`spill_slot`）

## 关键文件

| 文件 | 职责 |
|------|------|
| `lower.cc` | lower-pre (`lower_bb`) + lower-a (`lower_normalize`) |
| `lower.h` | Lower API 声明 |
| `codegen_burg.cc` | lower-b + isel（BURG 指令选择） |
| `isel.cc` | lower-b + isel（直接指令选择） |
| `machine_insn.h` | MInsn, MachineFunction, MOp 定义 |
| `ra.h` / `ra.cc` | 寄存器分配（LinearScan + IRA） |
| `backend_pipeline.h/cc` | isel → RA → emit 编排 |
| `emit_final.cc` | MachineFunction → x86-64 汇编 |
| `ssa_cons.cc` | SSA 构建（Cytron 算法） |
| `ssa_destruct.cc` | SSA 解构（phi 消除 + name 解析） |
