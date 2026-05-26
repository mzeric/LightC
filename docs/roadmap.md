# LightC 编译器开发路线图

**目标**: 实现 C99 标准，能编译 Linux Kernel 和 git 源码

## 当前状态总览 (2025-05-25)

```
Source → Lexer → Parser → AST → CFG → Simplify → Lower → SSA → DFA → SSA Deconstruct → Instruction Selection → RA → Code Emission
         ✓        ⚠       ✓     ✓      ✓        ✓     ✓    ✓           ✓                    ✓              ✓         ✓
```

| 测试集 | 结果 | 说明 |
|--------|------|------|
| 回归测试 | 10/10 ✅ | `./test/run_tests.sh` |
| C99 测试 | **91/135 (67%)** | `./test/run_c99_tests.sh` — 44 failures |
| gcc.dg (500 抽样) | **262/497 (52%)** | 42 crash (8%), 191 fail, 2 timeout |
| git 源码 (8 files) | **解析通过，代码未生成** | typedef 被当作全局变量，函数体未编译 |

### 执行正确性验证

| 测试 | 预期 | 实际 | 状态 |
|------|------|------|------|
| `a + b` | 8 | 8 | ✅ |
| `a / b` | 5 | 5 | ✅ |
| `(a-b)*2` | 12 | 12 | ✅ |
| `100/7` | 14 | 14 | ✅ |
| pointer `*p` | 42 | 42 | ✅ |
| struct `s.x + s.y` | 30 | 30 | ✅ |
| array `a[0]+a[2]` | 40 | 40 | ✅ |
| if/else | 1 | 1 | ✅ |
| while loop sum | 45 | 45 | ✅ |
| C89 for loop sum | 45 | 45 | ✅ |
| 递归 fib(7) | 13 | 13 | ✅ |
| global var | 42 | 42 | ✅ |
| **C99 for(int i=0;...)** | **45** | **0** | **❌ 错误** |
| **switch/case** | **20** | **crash** | **❌ 崩溃** |

---

## 已完成 Phase (1-6) — 略

Phase 1-6（SSA 管线、Deconstruction、RA、CodeGen、后端抽象）均已完成，详见 git history。

---

## Phase 7: 编译真实 C 项目路线图

### 分析：编译 git 源码的阻塞链

git 源码 (`~/work/git`, Linus 原始版本, 8 个 .c 文件) 经 `gcc -E` 预处理后约 1200 行。
当前编译器行为：解析到第 135 行后静默停止，只输出 typedef 产生的 `.bss` 全局变量，不生成任何函数代码。

**阻塞原因链**:
```
typedef 语义错误（输出 .bss 而非类型别名）
  → __builtin_va_list 未识别（系统头文件第 2 行）
    → 解析器静默停止（无错误恢复，exit 0）
      → 后续所有函数体丢失
```

### 分析：编译 Linux Kernel 的额外需求

除 git 所需的全部特性外，还需：
- 扩展内联汇编（operand constraints: `%0`, `%1`, clobber list）
- `volatile` 语义实施（不可重排/消除内存访问）
- 匿名 struct/union 成员
- `__builtin_offsetof`, `__builtin_constant_p`, `__builtin_expect`
- 大量 GCC `__attribute__` 语义（`packed`, `aligned`, `section`, `unused`）
- 位域的完整支持（当前 `_Bool` 位域有 SSA bug）

---

### Milestone 1: 修复基础正确性 — 阻塞一切

**目标**: 修复已有功能中的正确性 bug，消除 crash

| # | 任务 | 影响 | 文件 |
|---|------|------|------|
| 1.1 | **typedef 不应产生 .bss 全局变量** | 所有使用系统头文件的代码 | `parse.y` |
| 1.2 | **switch/case codegen 崩溃修复** | 任何包含 switch 的程序 | `lower.cc` / `codegen_burg.cc` |
| 1.3 | **C99 for-loop declaration-in-init** 执行结果错误 | `for(int i=0;...)` 模式 | `parse.y` / `lower.cc` |
| 1.4 | **解析器错误恢复** — 遇到不识别的构造应跳过而非静默停止 | 所有真实代码 | `parse.y` |
| 1.5 | **消除 gcc.dg 中 8% 的 crash** — 分类并修复 segfault/abort | 编译器稳定性 | 多处 |

**验收标准**:
- `switch/case` 测试执行返回 20
- `for(int i=0; i<10; i++) sum+=i` 返回 45
- `typedef unsigned long size_t;` 不产生 `.bss` 输出
- gcc.dg crash rate < 2%

---

### Milestone 2: 系统头文件兼容 — 解锁真实代码

**目标**: 能解析 `gcc -E` 预处理后的系统头文件（stdio.h, stdlib.h, string.h 等）

| # | 任务 | 说明 |
|---|------|------|
| 2.1 | **`__builtin_va_list` 类型支持** | 系统头文件第 2 行就出现，不支持则后续全部丢失 |
| 2.2 | **`va_list` / `va_start` / `va_arg` / `va_end`** | printf, fprintf 等变参函数的实际调用 |
| 2.3 | **`enum` 尾逗号** `enum E { A, B, }` | C99 标准，c99-enum-comma-1 失败 |
| 2.4 | **struct tag 前向引用完善** | `struct S; ... struct S { ... };` c99-tag-4/5/6 失败 |
| 2.5 | **匿名 struct/union 成员** | `struct { union { int i; float f; }; }` |
| 2.6 | **`_Alignof` / `_Alignas`** | c99-align-1 失败 |

**验收标准**:
- `gcc -E stdio.h | ./lc` 不崩溃不停止
- `printf("hello %d\n", 42)` 能编译生成正确调用

---

### Milestone 3: 编译 git 源码

**目标**: `~/work/git` 全部 8 个 .c 文件编译→汇编→链接→执行正确

| # | 任务 | 说明 |
|---|------|------|
| 3.1 | **extern 函数声明** 完整支持 | 多参数、带 `__attribute__`、multi-line |
| 3.2 | **字符数组初始化** `char template[] = "temp_XXXXXX"` | 字符串→数组的初始化 |
| 3.3 | **多文件编译** — 每个 .c 独立编译为 .o | 当前只处理第一个函数? 验证多函数 |
| 3.4 | **类型转换完善** — `void*` ↔ `char*` ↔ `int*` 隐式转换 | git 大量使用 `void*` |
| 3.5 | **字符串比较 / 库函数调用** | `strlen`, `strcpy`, `strcmp`, `memcpy` 等 extern 调用 |
| 3.6 | **系统调用 wrapper** | `open`, `read`, `write`, `close`, `stat`, `mmap` |
| 3.7 | **错误处理模式** | `if (func() < 0) { perror(...); exit(1); }` |

**验收标准**:
```bash
for f in ~/work/git/*.c; do
    gcc -E -I ~/work/git -P "$f" | ./lc > "${f%.c}.s"
    gcc -c "${f%.c}.s" -o "${f%.c}.o"
done
gcc ~/work/git/*.o -lz -lcrypto -o /tmp/git-lc
/tmp/git-lc init-db /tmp/test-repo  # 执行正确
```

---

### Milestone 4: C99 完整合规 — 目标 95%+

**目标**: c99 测试 128/135 (95%)+, gcc.dg 通过率 >75%

| # | 任务 | 当前失败的测试 |
|---|------|----------------|
| 4.1 | **const 表达式求值完善** | c99-const-expr-6/7/8/9/12/15 (6 failures) |
| 4.2 | **`__builtin_offsetof`** | c99-const-expr-9 |
| 4.3 | **柔性数组成员验证** | c99-flex-array-1/5 |
| 4.4 | **`restrict` 限定符语义** | c99-restrict-1/3 |
| 4.5 | **隐式函数声明诊断** | c99-impl-decl-1 |
| 4.6 | **`_Bool` 位域 SSA bug** | c99-bool-2/3 |
| 4.7 | **十六进制浮点字面量** | c99-hexfloat-1/3 |
| 4.8 | **整数常量类型推导** | c99-intconst-1 |
| 4.9 | **整数提升规则** | c99-intprom-1 |
| 4.10 | **条件表达式类型规则** | c99-condexpr-1 |
| 4.11 | **`_Atomic` 类型限定符** | c99-atomic-1 |
| 4.12 | **`_Thread_local` 存储类** | c99-thread-local-1 |
| 4.13 | **`_Static_assert`** | c99-static-assert-1/2 |
| 4.14 | **`<stdint.h>` 类型支持** | c99-stdint-1~8 (8 failures) |
| 4.15 | **`_Noreturn` 函数** | c99-noreturn-1 |
| 4.16 | **数组声明器** | c99-arraydecl-1/2/4 |
| 4.17 | **浮点精度** | c99-float-1 |
| 4.18 | **初始化器** | c99-init-6 |
| 4.19 | **函数声明约束** | c99-func-2 |

**验收标准**:
- C99 测试 ≥128/135
- gcc.dg 通过率 ≥75%，crash rate < 1%

---

### Milestone 5: GCC 扩展 — 解锁 Linux Kernel

**目标**: 支持 Linux Kernel 使用的关键 GCC 扩展

| # | 任务 | 优先级 | 说明 |
|---|------|--------|------|
| 5.1 | **扩展内联汇编** | P0 | `asm("" : "=r"(out) : "r"(in) : "memory")` |
| 5.2 | **`__attribute__((packed))`** | P0 | 结构体无填充对齐 |
| 5.3 | **`__attribute__((aligned(n)))`** | P0 | 指定对齐 |
| 5.4 | **`__attribute__((section("name")))`** | P1 | `.init.text` 等特殊段 |
| 5.5 | **`__attribute__((unused))`** | P1 | 抑制未使用警告 |
| 5.6 | **`__builtin_expect(x, v)`** | P1 | likely/unlikely 提示 |
| 5.7 | **`__builtin_constant_p(x)`** | P1 | 编译期常量判断 |
| 5.8 | **`__builtin_offsetof(type, member)`** | P0 | `container_of` 宏依赖 |
| 5.9 | **`volatile` 语义实施** | P0 | 不可消除/重排内存操作 |
| 5.10 | **Statement expressions** `({ ... })` | P1 | kernel 宏大量使用 |
| 5.11 | **`__label__` 局部标签** | P2 | kernel 宏 |
| 5.12 | **`typeof` 在宏中的使用** | ✅ 已有 | 验证与 kernel 宏兼容 |

---

### Milestone 6: 多文件 / 链接 / 工程化

**目标**: 支持真实项目的构建流程

| # | 任务 | 说明 |
|---|------|------|
| 6.1 | **多函数编译验证** | 确保所有函数都生成代码，而非只处理第一个 |
| 6.2 | **static 函数** | 不导出 `.globl`，仅文件内可见 |
| 6.3 | **extern 声明不生成代码** | `extern int x;` 不应产生 `.bss` |
| 6.4 | **头文件 guard 兼容** | `#pragma once` / `#ifndef` (由 gcc -E 处理) |
| 6.5 | **ELF section 控制** | `.text`, `.data`, `.bss`, `.rodata` 正确分配 |
| 6.6 | **弱符号 / 公共符号** | `__attribute__((weak))`, COMMON |
| 6.7 | **位置无关代码 (PIC)** | `-fPIC` 支持，共享库编译 |
| 6.8 | **命令行接口完善** | `-c`, `-S`, `-o`, `-I`, `-D`, `-std=c99` |

---

### Milestone 7: Linux Kernel 编译

**目标**: 编译简化版 kernel 模块 / 驱动

| # | 任务 | 说明 |
|---|------|------|
| 7.1 | **交叉验证 kernel headers** | 解析 `linux/kernel.h`, `linux/types.h` 等 |
| 7.2 | **`container_of` 宏** | 依赖 `typeof` + `__builtin_offsetof` |
| 7.3 | **链表操作** `list_head` | kernel 核心数据结构 |
| 7.4 | **内存屏障** | `barrier()`, `mb()`, `rmb()`, `wmb()` → asm |
| 7.5 | **原子操作** | `atomic_read`, `atomic_set`, `atomic_add` |
| 7.6 | **选择简单 kernel 模块作为目标** | e.g., `drivers/char/misc.c` |

---

## 优先级排序

```
Milestone 1 (基础正确性)        ← 当前最紧急，阻塞一切
    ↓
Milestone 2 (系统头文件)        ← 解锁真实代码编译
    ↓
Milestone 3 (编译 git)          ← 第一个真实项目里程碑
    ↓
Milestone 4 (C99 合规 95%+)     ← 广度覆盖
    ↓
Milestone 5 (GCC 扩展)          ← kernel 所需
    ↓
Milestone 6 (工程化)            ← 构建系统集成
    ↓
Milestone 7 (Linux Kernel)      ← 最终目标
```

---

## 已知技术债

| 项目 | 影响 | 优先级 |
|------|------|--------|
| typedef 产生 .bss 全局变量 | 所有真实代码无法编译 | **P0 — 阻塞** |
| switch/case 编译器崩溃 | 包含 switch 的程序无法编译 | **P0 — 阻塞** |
| C99 for-loop decl 执行错误 | `for(int i=0;...)` 结果错误 | **P0 — 阻塞** |
| 解析器静默停止无错误恢复 | 一个 parse error 丢失后续所有代码 | **P0 — 阻塞** |
| `__builtin_va_list` 未实现 | 无法解析任何系统头文件 | **P0 — 阻塞** |
| _Bool 位域 SSA bug | c99-bool-2/3 失败 | P1 |
| Braun v2 SSA 有 bug | 无法使用更高效的 SSA 算法 | P2 |
| `rebuild()` 函数未启用 | 增量 SSA 更新不可用 | P2 |

---

## 已完成 Phase 概览

| Phase | 内容 | 状态 |
|-------|------|------|
| Phase 1 | SSA 管线集成 (Cytron, DFA, verify) | ✅ |
| Phase 2 | SSA Deconstruction + CodeGen | ✅ |
| Phase 3 | SSA 优化 Pass | ⏭ 跳过 |
| Phase 4 | 寄存器分配 (Linear Scan + IRA) | ✅ |
| Phase 5 | 目标代码输出 (x86-64 AT&T) | ✅ |
| Phase 6 | 后端抽象层 (策略模式) | ✅ |
| Phase 7 | C99 语言特性 + 真实项目 | **进行中** |
