# ADR-0005 跨边界对象一律句柄

- 状态：已接受
- 日期：2026-12-05

## 背景

C/C++ 与 Java 之间传指针是崩溃之源：Java 侧释放后 native 侧还在用、GC 移动对象、线程竞争释放。传 jobject/jbyteArray 更糟，会把短命 Java 对象带上热路径。

## 决策

所有跨边界对象用 **u64 句柄**表示：高 32 位 generation，低 32 位 index。

- 核心维护分代表：index → {generation, object*, type, flags}。
- 释放时 generation 自增，句柄立即失效。
- 任何 API 收到句柄先校验 generation，不匹配返回 STRATUM_E_STALE_HANDLE（不是 UB、不是崩溃）。
- Java 侧只持有 long；JNI 边界只传 long、int、float，不回传 jobject/jbyteArray。
- 句柄类型内建：传错类型的句柄返回 STRATUM_E_WRONG_TYPE，而不是把它当别的对象用。

## 后果

- 正面：悬垂引用变成可诊断的错误码；插件崩溃后可以扫描表找泄漏。
- 正面：Java 侧零对象分配，GC 压力与热路径解耦。
- 负面：每次访问多一次间接寻址与一次 generation 比较（约 1~2 ns，可接受）。
- 负面：不能把句柄当指针做偏移运算；需要专门的取址 API（仅核心内部可用）。

## 替代方案与被否原因

- **裸指针 + 生命周期约定**：最快，但一处遗漏就是随机崩溃，且无法在 release 下诊断。否决。
- **全局注册表 + 字符串 key**：查找是哈希，热路径不可接受。否决。

## 验证方式

- 单元测试：释放后立刻使用，断言返回 STALE 而不是崩溃。
- 模糊测试：随机句柄注入所有 API，断言只返回错误码、进程存活。
