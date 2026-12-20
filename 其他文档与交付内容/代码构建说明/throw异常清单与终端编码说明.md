# throw 异常清单与终端编码说明

## 1. 中文乱码的原因与处理

`throw` 本身不决定文字编码。中文显示需要源码文件、程序内字符串和终端解码方式相互匹配。本工程当前源码为 UTF-8；本次检查的 WSL 环境为 `C.UTF-8`，没有发现本地配置异常，尚未复现用户看到的乱码。

CMake 已明确设置：GCC 使用 `-finput-charset=UTF-8 -fexec-charset=UTF-8`，MSVC 使用 `/utf-8`。其他编译器分支未额外设置编码参数。修改后重新配置并编译：

```bash
cmake -S . -B build
cmake --build build
```

### Windows CMD / PowerShell

在实际运行程序的终端中先切换 UTF-8 代码页，再启动程序：

```text
chcp 65001
.\build\Compiler.exe
```

CMD 也可使用 `build\Compiler.exe`。编译时指定 UTF-8 不能替代终端代码页设置。CLion 的独立运行窗口应另外检查其控制台编码设置，外部终端的 chcp 不一定影响它。

## 2. 异常与评测错误的区别

- `CompileError`：课程要求的可记录、可恢复错误，统一写入 error.txt。
- `std::runtime_error`：当前无法继续扫描、解析、语义分析、编译期求值或生成 IR 的情况。
- `std::invalid_argument`：调用接口的数据或 AST 结构不符合内部约定。
- `std::logic_error`：内部分析或生成流程不符合约定，例如分析 case/default 时没有 switch 上下文。

前端显式 `throw` 共 28 处。IR 模块另有 6 处显式 `throw`，其中两个 `fail()` 由多个检查点调用。表格中的行号指编译器源码中触发异常的行，即直接执行 `throw` 或调用 `fail()` 的位置。部分异常消息还会显示待编译程序的行号。

前端的异常消息以清单编号开头。L 表示 Lexer，P 表示 Parser，S 表示语义分析模块（SemanticAnalyzer 和 SymbolTable）。例如未结束的多行注释在终端显示：

```text
Compiler 异常: [L01] 多行注释缺少结束符 */
```

表格的消息列只列正文，实际消息还包含对应的编号，如 `[L01]` 或 `[IR08]`。编号与触发位置绑定，源码行号变化时仍沿用原编号。移除功能占位异常时，其他编号保持原样。这些消息不写入 `error.txt`。

这些 throw 不自动映射为课程错误码。例如基本类型节点缺失，并不等于“未定义名字 c”。若后续课程明确要求处理某类输入错误，需要专门增加错误记录和恢复，不能仅把异常统一写入 error.txt。

## 3. Lexer：11 处 runtime_error

文件：`Code/Frontend/Lexer/Lexer.cpp`。

| 编号 | 函数与行号        | 异常消息                               | 触发条件                           |
| ---- | ----------------- | -------------------------------------- | ---------------------------------- |
| L01  | skipBlockCmt，第 112 行 | 多行注释缺少结束符 */                  | 到 EOF 仍没有找到注释结束符        |
| L02  | scanChar，第 136 行 | 字符常量缺少内容                       | 开始单引号后立即到 EOF             |
| L03  | scanChar，第 139 行 | 字符常量中不能出现换行                 | 普通字符位置读到实际换行           |
| L04  | scanChar，第 143 行 | 字符常量的转义序列不完整               | 反斜杠后立即到 EOF                 |
| L05  | scanChar，第 146 行 | 字符常量中不能出现换行                 | 转义字符位置读到实际换行           |
| L06  | scanChar，第 150 行 | 字符常量缺少结束单引号                 | 读取内容后，下一字符不是结束单引号 |
| L07  | scanString，第 161 行 | 字符串常量中不能出现换行               | 字符串内容中读到实际换行           |
| L08  | scanString，第 167 行 | 字符串常量的转义序列不完整             | 反斜杠后立即到 EOF                 |
| L09  | scanString，第 170 行 | 字符串常量中不能出现换行               | 转义字符位置读到实际换行           |
| L10  | scanString，第 175 行 | 字符串常量缺少结束双引号               | 扫描到 EOF 仍没有结束双引号        |
| L11  | scanSymbol，第 232 行 | Lexer 遇到尚未支持的字符: 后接实际字符 | 字符未匹配任何已支持符号           |

实际换行与源程序中两个字符组成的 `\n` 不同；后者作为转义序列保留，不触发上述换行异常。scanChar 中的消息不是对所有非法字符形式的完整诊断，只覆盖代码中实际检查的情况。

## 4. Parser：7 处异常

文件：`Code/Frontend/Parser/Parser.cpp`。

| 编号 | 函数与行号         | 类型             | 异常消息                                         | 触发条件                                 |
| ---- | ------------------ | ---------------- | ------------------------------------------------ | ---------------------------------------- |
| P01  | Parser::Parser()，第 12 行 | invalid_argument | Parser 的 Token 列表必须以 EOF_TOKEN 结束        | 列表为空，或最后一个 Token 不是 EOF      |
| P02  | parseBType，第 89 行 | runtime_error    | 基本类型应为 int 或 char: 后接原始内容           | 需要基本类型时遇到其他 Token             |
| P03  | parseFuncType，第 225 行 | runtime_error    | 函数返回类型应为 void、int 或 char: 后接原始内容 | 需要返回类型时遇到其他 Token             |
| P04  | parseStmt，第 368 行 | runtime_error    | 此处需要语句: 后接原始内容                       | 当前 Token 无法进入任何语句分支          |
| P05  | parseUnaryOp，第 550 行 | runtime_error    | 此处需要单目运算符: 后接原始内容                 | 调用该函数时当前不是 +、-、!             |
| P06  | parseNumber，第 600 行 | runtime_error    | 数值应为整数或字符常量: 后接原始内容             | 需要数值时当前不是 INTCON 或 CHARCON     |
| P07  | expect，第 635 行    | runtime_error    | Parser 遇到非预期的 Token: 后接原始内容          | 匹配失败，且预期类别不是可恢复的 ;、)、] |

expect() 缺少 ;、)、] 时记录 i/j/k，不抛异常。预期 EOF 但仍有剩余 Token、缺少左括号或右花括号等未单独恢复的情况，会走 P07。到 EOF 时 lexeme 为空，消息尾部可能没有显示具体字符。

## 5. 语义分析：10 处异常

### 5.1 SemanticAnalyzer：5 处 invalid_argument，1 处 logic_error，3 处 runtime_error

文件：`Code/Frontend/Semantic/SemanticAnalyzer.cpp`。

| 编号 | 函数与行号           | 异常消息                               | 触发条件                                                                     |
| ---- | -------------------- | -------------------------------------- | ---------------------------------------------------------------------------- |
| S01  | analyzeDecl，第 79 行  | 声明节点缺少 BType                     | 声明节点没有直接 BType 子节点                                                |
| S02  | analyzeFunction，第 119 行 | 形参节点缺少 BType                     | 形参节点没有直接 BType 子节点                                                |
| S03  | analyzeFunction，第 128 行 | 函数节点缺少 FuncType                  | 普通函数节点没有直接 FuncType 子节点                                         |
| S04  | readType，第 614 行    | 类型节点缺少类型关键字                 | 类型节点没有直接 int、char、void Token                                       |
| S05  | makeSymbol，第 618 行  | 符号节点缺少标识符                     | 创建符号时没有直接 IDENFR Token                                              |
| S06  | analyzeCaseStmt，第 518 行 | 分析 case/default 时缺少 switch 上下文 | switches 为空；调用者未按约定先建立上下文，抛出 logic_error                  |
| S08  | analyzeInitializer，第 286、300 行 | 不能把数组赋值给标量                   | 标量使用花括号初值列表，或用于初始化 `char` 标量的字符串解码后字节数不是一 |
| S09  | analyzeInitializer，第 303 行 | 数组需要列表或字符串初值               | 数组使用单个表达式作为初值                                                   |

S01–S05 检查 AST 结构约定。定位时核对 Parser 建树、节点类别及传入节点。正常的 i/j/k 恢复只缺少标点，不应破坏这些必需节点。

S06 属于内部调用流程检查，不记录为 ErrorType；应通过 analyzeSwitch() 先压入上下文后再分析分支。正常的重复标签、类型错误仍使用 e/n 收集，不触发此异常。

S08、S09 从 IR 的 IR12、IR13 迁入。它们以 `std::runtime_error` 报告实验错误表之外的初值形式，消息包含源码行号。

### 5.2 SymbolTable：1 处 logic_error

文件：`Code/Frontend/Semantic/SymbolTable.cpp`。

| 编号 | 函数与行号       | 异常消息           | 触发条件                                      |
| ---- | ---------- | ------------------ | --------------------------------------------- |
| S07  | leaveScope，第 30 行 | 不能退出全局作用域 | 当前作用域没有父作用域，却仍调用 leaveScope() |

`leaveScope()` 返回 void，正常时切换到父作用域；全局作用域无法退出，此时抛出内部异常且当前作用域保持不变。调用者应保证 enterScope()/leaveScope() 配对。S07 不写入 error.txt，不代表源程序出现某类评测错误。

## 6. IR 生成、编译期求值与优化

`IRGenerator.cpp` 和 `ConstEvaluator.cpp` 各有一个 `[[noreturn]] fail()`。调用时抛出 `std::runtime_error`，消息格式为 `[IR编号] 第 <行号> 行：<原因>`，例如 `[IR08] 第 5 行：编译期求值的除数为零`。行号来自相关 Token 或 AST 子树，找不到有效行号时使用 0。异常会中止编译。主程序捕获后将编号、行号和原因写入标准错误，并返回退出码 1。

### 6.1 ConstEvaluator

文件位于 `Code/IR/Generator/ConstEvaluator.cpp`。

| 编号 | 函数与行号              | 触发条件                                         | 消息正文                               |
| ---- | ----------------- | ------------------------------------------------ | -------------------------------------- |
| IR01 | `checkedInt()`，第 20 行 | 求值结果超出 32 位有符号整数范围                 | 编译期求值超出 Int 范围                |
| IR02 | `readInteger()`，第 38 行 | 整数字面量读取失败、未完整转换或幅值超出支持范围 | 整数字面量超出支持范围                 |
| IR03 | `eval()`，第 78 行 | 字符字面量解码后并非恰好一个字节                 | 字符字面量需要恰好一个字节             |
| IR04 | `eval()`，第 85 行 | 引用的符号没有已缓存的常量初值                   | 常量求值需要已初始化的常量，后接符号名 |
| IR05 | `eval()`，第 92 行 | 直接引用常量数组进行标量求值                     | 常量数组需要元素下标                   |
| IR06 | `eval()`，第 96 行 | 常量数组下标为负数或超出长度                     | 编译期常量数组下标越界                 |
| IR07 | `eval()`，第 102 行 | 常量表达式中遇到函数调用                         | 常量求值遇到函数调用                   |
| IR08 | `eval()`，第 140 行 | 编译期除法或取余的除数为零                       | 编译期求值的除数为零                   |
| IR09 | `eval()`，第 143 行 | 遇到求值器未处理的二元运算符                     | 不支持的常量运算                       |
| IR10 | `eval()`，第 156 行 | 表达式节点无法进入求值分支                       | 无法求值的常量表达式                   |

### 6.2 IRGenerator

文件位于 `Code/IR/Generator/IRGenerator.cpp`。IR18 和 IR19 直接抛出 `std::logic_error`，其余编号通过 `fail()` 抛出。消息统一包含编号、源码行号和原因。IR18 取相关 AST 节点的起始行，IR19 取运算符所在行。

| 编号 | 函数与行号                | 触发条件                                                                  | 消息正文                             |
| ---- | ------------------- | ------------------------------------------------------------------------- | ------------------------------------ |
| IR11 | `genDefinition()`，第 144 行 | 求出的数组长度小于或等于零                                                | 数组长度必须为正数                   |
| IR14 | `genStmt()`，第 309 行 | `break` 缺少 `while/switch` 出口，或 `continue` 缺少 `while` 条件入口 | 跳转缺少对应的 while 或 switch 上下文 |
| IR16 | `genExp()`，第 480 行 | 表达式无法生成运行时 IR                                                   | 不支持的运行时初值表达式             |
| IR17 | `genCall()`，第 502 行 | 预置库函数没有对应的 IR 映射                                              | 未知的库函数，后接函数名             |
| IR18 | `toIRType()`，第 31 行 | 传入 `ValueType::Error` 或未知语义类型                                  | 代码生成需要有效的语义类型           |
| IR19 | `binaryOp()`，第 50 行 | 找不到二元运算符对应的 IR 操作码                                          | 未知的二元运算符，后接原始 Token     |
| IR20 | `genPrintf()`，第 333 行 | `printf` 节点缺少格式字符串 Token | printf 缺少格式字符串 |
| IR21 | `genPrintf()`，第 359、363 行 | `printf` 格式符的数量与实参数量不一致 | printf 格式符与实参数量不一致 |

如果 AST 与 `SemanticInfo` 不对应，读取绑定或类型时的 `.at()` 还可能抛出标准库的 `std::out_of_range`。调用 IR 生成器前应确认前端检查通过，并传入同一次分析的 AST 和语义结果。

### 6.3 ControlFlowGraph

文件位于 `Code/IR/Optimizer/ControlFlowGraph.cpp`。两处均抛出 `std::logic_error`。四元式不保存源程序行号，消息用函数名和从 1 开始的四元式序号定位，末尾附标签编号。

| 编号 | 函数与行号 | 触发条件 | 消息正文 |
| --- | --- | --- | --- |
| IR22 | `ControlFlowGraph()`，第 26 行 | 同一函数中再次定义已登记的标签 | 函数 <函数名> 的第 <序号> 条四元式重复定义标签 L<编号> |
| IR23 | `ControlFlowGraph()`，第 48 行 | `Jump` 或 `Branch` 的目标标签在当前函数中未定义 | 函数 <函数名> 的第 <序号> 条四元式跳转到未定义标签 L<编号> |

## 7. MIPS 后端

以下异常为 `std::logic_error`。后端接收 IR，M10 和 M11 在消息中标注函数名及从 1 开始的四元式序号。

| 编号 | 文件、函数与行号 | 触发条件 |
| --- | --- | --- |
| M01 | `FrameLayout.cpp`，`allocateLocal()`，第 21 行 | 局部对象或形参槽大小无效或超出栈偏移范围 |
| M02 | `FrameLayout.cpp`，`FrameLayout()`，第 73 行 | 临时值栈槽超出 MIPS 地址范围 |
| M03 | `FrameLayout.cpp`，`FrameLayout()`，第 91 行 | 对齐后的栈帧或传入参数的位置超出栈偏移范围 |
| M04 | `MipsGenerator.cpp`，`Emitter::write()`，第 48 行 | IR 模块缺少 `main` |
| M05 | `MipsGenerator.cpp`，`writeStaticObject()`，第 123 行 | 静态对象大小或初值数量无效 |
| M06 | `MipsGenerator.cpp`，`loadOperand()`，第 235 行 | 需要读取值的位置收到不支持的操作数 |
| M07 | `MipsGenerator.cpp`，`loadObjectAddress()`，第 244 行 | 无法定位局部或静态对象的符号 |
| M09 | `MipsGenerator.cpp`，`writeBinary()`，第 493 行 | 二元指令生成收到不匹配的操作码 |
| M10 | `MipsGenerator.cpp`，`writeQuad()`，第 713 行 | 当前阶段尚未支持的四元式 |
| M11 | `MipsGenerator.cpp`，`invalidCall()`，第 720 行 | `Arg` 未连续接在对应的 `Call` 之前，或 `Call` 的操作数与实参数量无效 |
