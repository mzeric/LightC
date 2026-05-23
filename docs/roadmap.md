# LightC 编译器开发路线图

## 当前管线状态

```
Source → Lexer → Parser → AST → CFG → Simplify → Lower → SSA → DFA → SSA Deconstruct → Instruction Selection → RA → Code Emission
         ✓        ✓       ✓     ✓      ✓        ✓     ✓    ✓           ✓                    ✓              ✓         ✓
```

默认路径：**BURG 指令选择 + IRA 图着色寄存器分配**

---

## Phase 1: SSA 管线集成 — ✅ 完成

**目标**：让 SSA 构建管线跑通，所有核心控制流结构能正确生成 SSA form。

| 项目 | 状态 | 位置 |
|------|------|------|
| 支配树计算 | ✅ | `dfa.cc: compute_dominance()` |
| 支配边界计算 | ✅ | `dfa.cc: compute_dominance_frontier()` |
| SSA 构建 (Cytron 算法) | ✅ | `ssa_cons2.cc: build_ssa_legacy()` |
| SSA Table 桥接 | ✅ | `dfa.cc: populate_ssa_table()` |
| SSA 验证 (6 不变量) | ✅ | `dfa.cc: verify_ssa()` |
| DFA 活跃分析 | ✅ | `dfa.cc: dfa_handle()` |
| While/For 循环 CFG | ✅ | `ssa_cons.cc` |

---

## Phase 2: SSA Deconstruction + CodeGen — ✅ 完成

**目标**：端到端跑通，从源码到可执行的 x86-64 汇编。

### 2a. SSA Deconstruction (Phi Elimination) — ✅

| 项目 | 状态 | 位置 |
|------|------|------|
| Phi 消除 | ✅ | `ssa_destruct.cc: eliminate_phis()` |
| SSA 名称解析 | ✅ | `ssa_destruct.cc: resolve_ssa_names()` |
| 死拷贝删除 | ✅ | `ssa_destruct.cc: remove_dead_copies()` |

### 2b. BURG CodeGen 修复 — ✅

- 重写 `codegen_burg.cc` 输出 MInsn 虚拟寄存器
- BURG DAG 匹配器保持不变，输出目标从 printf 改为 MInsn
- "Bad operator 53" 问题已绕过（新管道不使用旧的 `code_olive.cpp`）

### 2c. 端到端验证 — ✅

6 个测试用例，4 种算法组合（direct/burg × linear/ira）全部 PASS：

| 测试 | 预期 | 状态 |
|------|------|------|
| arith (a+b) | 8 | ✅ |
| div (a/b) | 5 | ✅ |
| sub (a-b)*2 | 12 | ✅ |
| div_simple (100/7) | 14 | ✅ |
| div_test (商+余数) | 16 | ✅ |
| for (sum 0..9) | 45 | ✅ |

---

## Phase 3: SSA 优化 Pass — 跳过（暂不需要）

原计划在 SSA 上做 DCE / 常量传播 / 复制传播，当前优先级降低。

---

## Phase 4: 寄存器分配 — ✅ 完成

**目标**：将虚拟寄存器映射到物理寄存器，处理 spill/reload。

| 项目 | 状态 | 位置 |
|------|------|------|
| MachineFunction 虚拟寄存器 | ✅ | `machine_insn.h` |
| Linear Scan RA | ✅ | `ra.cc: MFLinearScanRA` |
| IRA 图着色 RA | ✅ | `ra.cc: MFIraRA` |
| Spill/Fill 插入 | ✅ | `emit_final.cc` |
| 活跃区间收集 | ✅ | `machine_insn.h: collect_live_intervals()` |

---

## Phase 5: 目标代码输出 — ✅ 完成

**目标**：生成可执行的 x86-64 AT&T 汇编。

| 项目 | 状态 | 位置 |
|------|------|------|
| MachineInsn 数据结构 | ✅ | `machine_insn.h: MOp, MInsn, MachineFunction` |
| 指令选择 (Direct) | ✅ | `isel.cc: DirectISel` |
| 指令选择 (BURG) | ✅ | `codegen_burg.cc: BurgISel` |
| 最终汇编发射 | ✅ | `emit_final.cc: X86_64Emitter` |
| 栈帧管理 (prologue/epilogue) | ✅ | `emit_final.cc` |
| RA 后的物理寄存器输出 | ✅ | `emit_final.cc` |

---

## Phase 6: 后端抽象层 — ✅ 完成

**目标**：codegen 和 RA 算法可互换，新增算法只需加一个类。

| 项目 | 状态 | 位置 |
|------|------|------|
| InstructionSelector 抽象接口 | ✅ | `backend_pipeline.h` |
| CodeEmitter 抽象接口 | ✅ | `backend_pipeline.h` |
| BackendPipeline 组合器 | ✅ | `backend_pipeline.cc` |
| 工厂函数 (create_isel / create_mf_ra / create_emitter) | ✅ | 各 `.cc` 文件 |
| 测试框架 | ✅ | `test/run_tests.sh` |

架构：
```
main.cc
  └→ BackendPipeline(isel, ra, emitter)
       ├→ InstructionSelector  ← DirectISel / BurgISel
       ├→ MFRegisterAllocator  ← MFLinearScanRA / MFIraRA
       └→ CodeEmitter          ← X86_64Emitter
```

---

## Phase 7: C99 语言特性 — 未开始

目标：逐步支持 C99 核心特性，向编译真实 C 项目靠拢。

### P0 — 基础（编译 xv6 所需）

| 特性 | 状态 | 说明 |
|------|------|------|
| 指针 + 数组 + 算术 | ❌ | `*p`, `p+1`, `a[i]` |
| struct 成员访问 | ❌ | `s.field`, `p->field` |
| 多参数函数调用 | ❌ | System V ABI: rdi,rsi,rdx,rcx,r8,r9 |
| 函数返回值 | ❌ | 当前只有 main 返回 exit code |
| 预处理器 | ❌ | 可用系统 `cpp` 前置处理绕过 |

### P1 — 实用

| 特性 | 状态 | 说明 |
|------|------|------|
| 全局变量 / static / extern | ❌ | 需要 .data/.bss section |
| 位段 (bit-field) | ❌ | kernel 寄存器结构 |
| switch/goto/标签 | ❌ | 控制流 |
| 枚举 / typedef | ❌ | 类型系统扩展 |
| 字符串字面量拼接 | ❌ | 编译期 |

### P2 — 高级

| 特性 | 状态 | 说明 |
|------|------|------|
| 内联汇编 `asm("")` | ❌ | kernel 必需 |
| `__attribute__` | ❌ | kernel 的 __init, __section 等 |
| 浮点 | ❌ | SSE/AVX 指令 |
| 变长数组 (VLA) | ❌ | C99 |
| 复合字面量 | ❌ | C99 |

---

## 已知技术债

| 项目 | 影响 | 优先级 |
|------|------|--------|
| Parser: 无大括号 if 解析失败 | b6.c crash | 中 |
| Braun v2 SSA 有 bug | 无法使用更高效的 SSA 算法 | 低 |
| `rebuild()` 函数未启用 | 增量 SSA 更新不可用 | 低 |
