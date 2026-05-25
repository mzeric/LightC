⏺ ABI 调用完整性（Calling Convention、栈帧布局、寄存器保存等）在 LLVM 中是分阶段分布式处理的，不是单一 pass 完成。

  ABI 处理的完整流程

  C 源码:  int foo(int a, char b, long c) { ... }
             │
             ▼
  ┌─────────────────────────────────────────────┐
  │ 1. Clang Frontend (IR 生成阶段)              │
  │    - 参数类型标注 (i32, i8, i64)             │
  │    - 调用约定标注 (ccc, fastcc, coldcc)      │
  │    - 返回值类型                              │
  └─────────────────────────────────────────────┘
             │
             ▼  LLVM IR
  define i32 @foo(i32 %a, i8 signext %b, i64 %c) ccc {
    ...
  }
             │
             ▼
  ┌─────────────────────────────────────────────┐
  │ 2. SelectionDAG - Call Lowering             │
  │    (关键阶段：ABI 参数→寄存器/栈的映射)         │
  │    - RISCVISelLowering::LowerCall()         │
  │    - CCAssign 分配参数到 a0-a7/栈            │
  │    - 返回值 lowering (CCAssign for Return)  │
  └─────────────────────────────────────────────┘
             │
             ▼  SelectionDAG (带物理寄存器)
             │
             ▼
  ┌─────────────────────────────────────────────┐
  │ 3. ISel (DAG → MachineInstr)                │
  │    - CALL 指令选择                           │
  │    - 参数寄存器 (a0-a7) 已绑定               │
  └─────────────────────────────────────────────┘
             │
             ▼  MachineInstr (虚拟寄存器)
             │
             ▼
  ┌─────────────────────────────────────────────┐
  │ 4. Frame Lowering                           │
  │    - 栈帧布局 (局部变量、callee-saved 保存位)  │
  │    - 栈对齐 (16-byte for RISC-V)            │
  │    - RISCVFrameLowering::emitPrologue()     │
  │    - RISCVFrameLowering::emitEpilogue()     │
  └─────────────────────────────────────────────┘
             │
             ▼
  ┌─────────────────────────────────────────────┐
  │ 5. RA (寄存器分配)                          │
  │    - callee-saved 寄存器保留                 │
  │    - caller-saved 寄存器 spill 处理          │
  └─────────────────────────────────────────────┘
             │
             ▼  MachineInstr (物理寄存器)
             │
             ▼
  ┌─────────────────────────────────────────────┐
  │ 6. Code Emission                            │
  │    - 最终二进制编码                           │
  └─────────────────────────────────────────────┘

  关键阶段详解

  阶段 1：Clang Frontend（IR 生成）

  // C 源码
  int foo(int a, char b, long c) { ... }

  Clang 生成 LLVM IR 时遵循 ABI 类型规则：

  ; RISC-V 32-bit ABI:
  ; - int (i32) → a0 寄存器
  ; - char (i8, signext) → a1 寄存器 (符号扩展到 i32)
  ; - long (i64) → a2-a3 寄存器对 (RV32 上 i64 占 2 个寄存器)

  define signext i32 @foo(i32 %a, i8 signext %b, i64 %c) {
    ...
  }

  ABI 信息编码：
  - signext — 符号扩展属性（ABI 要求 char 参数符号扩展）
  - ccc (C Calling Convention) — 默认调用约定
  - 参数类型 — 决定寄存器分配和栈布局

  阶段 2：SelectionDAG Call Lowering（核心 ABI 阶段）

  文件：llvm/lib/Target/RISCV/RISCVISelLowering.cpp

  // LowerCall - 处理函数调用
  SDValue
  RISCVTargetLowering::LowerCall(CallLoweringInfo &CLI,
                                 SmallVectorImpl<SDValue> &OutVals) const {
    // 1. 确定调用约定 (CC)
    CCIfCustom<CC_RISCV32>,  // RV32 调用约定

    // 2. 分配参数到寄存器/栈
    CCAssignToRegChain  // a0, a1, a2, ...
    CCAssignToStack     // 栈参数 (超过 8 个或大类型)

    // 3. 处理返回值
    CCIfReturn<CC_RISCV32_Return>
  }

  RISC-V RV32 ABI：

  ┌────────────┬──────────────────────────────────┬────────────┐
  │  参数类型  │            寄存器分配            │   栈布局   │
  ├────────────┼──────────────────────────────────┼────────────┤
  │ i32        │ a0 (或 a0-a1 如果前一个参数占满) │ 4 字节对齐 │
  ├────────────┼──────────────────────────────────┼────────────┤
  │ i64        │ a0-a1 (偶奇对)                   │ 8 字节对齐 │
  ├────────────┼──────────────────────────────────┼────────────┤
  │ float      │ fa0-fa7 (如果启用 F 扩展)        │ -          │
  ├────────────┼──────────────────────────────────┼────────────┤
  │ 第 9+ 参数 │ 栈 (sp+4, sp+8, ...)             │ -          │
  ├────────────┼──────────────────────────────────┼────────────┤
  │ 返回值 i32 │ a0                               │ -          │
  ├────────────┼──────────────────────────────────┼────────────┤
  │ 返回值 i64 │ a0-a1                            │ -          │
  └────────────┴──────────────────────────────────┴────────────┘

  阶段 3：ISel（指令选择）

  // DAG 节点 → MachineInstr
  // 输入: (call @bar, i32 %arg0, i32 %arg1)
  // 输出:

  ; 参数已在 a0, a1
  %vreg1 = COPY $a0          ; 参数从物理寄存器拷贝到虚拟寄存器
  %vreg2 = COPY $a1

  ; 调用
  CALL @bar, implicit $a0, implicit $a1, implicit-def $a0, implicit-def $a1

  ; 返回值从 a0 拷贝
  %retval = COPY $a0

  implicit 标注：ABI 寄存器（a0-a7 参数，a0 返回值）在调用指令上显式标注，RA 会尊重这些约束。

  阶段 4：Frame Lowering（栈帧布局）

  文件：llvm/lib/Target/RISCV/RISCVFrameLowering.cpp

  void RISCVFrameLowering::emitPrologue(MachineFunction &MF,
                                         MachineBasicBlock &MBB) const {
    // 1. 计算栈帧大小
    uint64_t StackSize = computeStackSize(MF);

    // 2. 保存 callee-saved 寄存器 (s0-s11, ra, sp)
    // RISC-V ABI: s0-s11, ra, sp 是 callee-saved
    for (auto Reg : CSI.getCalleeSavedInfo()) {
      buildStore(MBB, Reg, StackSize);
    }

    // 3. 调整栈指针
    buildAddi(sp, sp, -StackSize);

    // 4. 设置帧指针 (如果启用)
    if (hasFP(MF)) {
      buildAddi(fp, sp, StackSize);
    }
  }

  RISC-V 栈帧布局：

  高地址
    ┌─────────────────┐
    │  参数 (sp+24+)  │  ← 调用者的栈帧
    ├─────────────────┤
    │  ra (返回地址)   │  ← callee-saved
    ├─────────────────┤
    │  s0-s11 保存区   │  ← callee-saved
    ├─────────────────┤
    │  局部变量        │  ← sp 指向这里
    └─────────────────┘
  低地址 (sp)

  阶段 5：RA（寄存器分配）

  RA 在分配寄存器时遵循 ABI 约束：

  // Greedy RA 分配时:
  // - callee-saved (s0-s11): 如果函数使用了，必须保存
  // - caller-saved (t0-t6, a0-a7): 可自由使用，调用后值不保证
  // - 参数寄存器 (a0-a7): 调用点必须可用

  // RA 会:
  // 1. 避免分配 callee-saved 给长 live range (除非必要)
  // 2. 为调用点预留 caller-saved (如果需要)
  // 3. 插入 spill/reload 围绕调用点

  ---
  LLVM vs GCC 的 ABI 处理对比

  ┌──────────────┬─────────────────────────────────────┬────────────────────────────────────────┐
  │     方面     │                LLVM                 │                  GCC                   │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ 架构         │ SelectionDAG 集中处理 ABI           │ 分散在 GIMPLE → RTL 多处               │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ 调用约定定义 │ TableGen (.td) 声明式               │ C++ 过程式代码                         │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ 参数分配     │ CCAssign + CallLowering             │ expand_call + assign_parms             │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ 栈帧布局     │ FrameLowering::emitPrologue         │ compute_frame_layout + prologue        │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ callee-saved │ CSI (CalleeSavedInfo) 显式列表      │ hard_frame_pointer + epilogue 隐式处理 │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ IR 层 ABI    │ 调用约定作为函数属性 (ccc, fastcc)  │ GIMPLE 属性 + RTL 模式                 │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ 可定制性     │ 子类化 TargetLowering/FrameLowering │ 修改 machine 描述 + hooks              │
  ├──────────────┼─────────────────────────────────────┼────────────────────────────────────────┤
  │ 调试难度     │ 较容易 (TableGen + 日志)            │ 较难 (分散在多处 C 代码)               │
  └──────────────┴─────────────────────────────────────┴────────────────────────────────────────┘

  GCC 的 ABI 处理流程（对比）

  C 源码
    │
    ▼
  GIMPLE (高层 IR)
    │  - 调用约定在 gimple_call_set_fntype 标注
    ▼
  RTL (寄存器传输层)
    │  - assign_parms() 分配参数到寄存器/栈
    │  - compute_frame_layout() 计算栈帧
    │  - prologue 生成 callee-saved 保存代码
    ▼
  RA (IRA)
    │  - 遵循 ABI 寄存器类约束
    ▼
  汇编

  关键区别：

  1. LLVM 的 ABI 更集中：CallLowering + FrameLowering 两个类处理大部分 ABI 逻辑
  2. GCC 的 ABI 更分散：assign_parms、prologue、epilogue、IRA 多处协作
  3. LLVM 的 TableGen 更声明式：调用约定用 TableGen 定义，GCC 用 C 代码硬编码
  4. GCC 的 RTL 更底层：RTL 已经接近机器指令，LLVM 的 SelectionDAG 更抽象

