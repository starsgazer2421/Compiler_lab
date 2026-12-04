#pragma once

#include <unordered_map>
#include <vector>

#include "Frontend/AST/AstNode.h"
#include "Frontend/Semantic/Symbol.h"

struct SemanticInfo {
    std::vector<Symbol> symbols; // 完整 Symbol 列表，按 SymbolId 索引
    std::unordered_map<const AstNode*, int> declSymbols; // 声明节点 → 符号编号
    std::unordered_map<const AstNode*, int> resolvedSymbols; // LVal/Call 节点 → 符号编号
    std::unordered_map<const AstNode*, ValueType> expTypes; // 表达式节点 → 类型
};

/******************************************************************************
SemanticInfo 的四项主要给下一阶段的 IRGenerator 用。它遍历 AST 时，能直接查询语义分析已经确定的信息。

symbols：查符号属性。
- 用 symbols[id] 读取名字、类型、作用域和 static 等属性。
- 例如，生成 IR 时可以据此区分普通局部变量和静态局部变量，或者查看被调用函数的签名。
declSymbols：给声明分配存储。
- 遍历到 char a[2]; 时，用声明节点查出 a 的编号，再以这个编号建立 IR 对象。
- 数组长度 2 从声明的 AST 读取并求值。
resolvedSymbols：找到这次使用指向的对象。
- 遍历到 a[0] 时，用左值节点查出它引用的是哪个 a。
- 如果内外层各有一个同名的 a，编号会指向语义分析选中的那个。
- 函数调用也用这张表找到被调用的函数。
expTypes：确定这次运算或访问的类型。
- symbols[id].type 告诉你对象 a 是 CharArray，而 expTypes[节点] 告诉你表达式 a[0] 是 Char。
- 因此生成 a[0] = 'A'; 时，IR 可以描述一次字符存储，MIPS 后端再将它翻译为字节写入 sb。 
********************************************************************************/