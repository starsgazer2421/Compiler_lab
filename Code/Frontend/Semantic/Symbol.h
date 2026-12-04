#pragma once

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

enum class ValueType { // 表达式经过语义分析后得到的类型
    Int,       // int 标量
    Char,      // char 标量
    IntArray,  // int 数组
    CharArray, // char 数组
    Void,      // void，主要用于函数返回值
    Error      // 分析失败时的内部类型，不参与输出
};

enum class SymbolKind { // 符号的用途
    Variable,  // 变量或常量
    Parameter, // 函数形参
    Function   // 函数
};

struct Symbol { // 符号
    int SymbolId = -1; // 由 SemanticAnalyzer 统一分配，-1 表示尚未登记。
    std::string name; // 符号名称
    int line = 0; // 声明所在行
    int scopeId = 0; // 所属作用域编号
    SymbolKind kind = SymbolKind::Variable; // 符号用途
    ValueType type = ValueType::Error; // 标量、数组或函数返回类型

    bool isConst = false; // 是否为常量
    bool isStatic = false; // 是否为 static 符号
    std::vector<ValueType> paramType; // 函数形参类型列表，非函数时为空
};

struct Scope { // 作用域
    int id = 0; // 作用域编号，从 1 开始且不复用
    int parentId = 0; // 父作用域编号，全局的父作用域为 0

    std::unordered_map<std::string, std::size_t> symbols; // 名字 → 索引
    std::vector<std::size_t> declOrder; // 符号声明顺序（保存符号下标）
};

// 将符号属性转换为作业要求的 symbol.txt 类型名称
inline std::string symbolTypeToString(const Symbol& symbol) {
    if (symbol.kind == SymbolKind::Function) {
        if (symbol.type == ValueType::Int) return "IntFunc";
        if (symbol.type == ValueType::Char) return "CharFunc";
        if (symbol.type == ValueType::Void) return "VoidFunc";
        return "Error";
    }

    std::string prefix;
    if (symbol.isConst) prefix = "Const";
    else if (symbol.isStatic) prefix = "Static";

    if (symbol.type == ValueType::Int) return prefix + "Int";
    if (symbol.type == ValueType::Char) return prefix + "Char";
    if (symbol.type == ValueType::IntArray) return prefix + "IntArray";
    if (symbol.type == ValueType::CharArray) return prefix + "CharArray";
    return "Error";
}
