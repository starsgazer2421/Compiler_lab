#pragma once

#include <memory>
#include <vector>

#include "Frontend/Token.h"

// 语法树节点类别：终结符，以及文法中的各个非终结符
enum class NodeType {
    Terminal,      // 终结符，如 int、标识符、数字、分号

    /*声明分析*/
    CompUnit,      // 编译单元
    Decl,          // 声明
    ConstDecl,     // 常量声明
    BType,         // 基本类型
    ConstDef,      // 常量定义
    ConstInitVal,  // 常量初值
    VarDecl,       // 变量声明
    VarDef,        // 变量定义
    InitVal,       // 变量初值

    /*函数分析*/
    FuncDef,       // 函数定义
    MainFuncDefDef,   // 主函数定义
    FuncType,      // 函数返回类型
    FuncFParams,   // 函数形参表
    FuncFParam,    // 单个函数形参

    /*语句块分析*/
    Block,         // 语句块
    BlockItem,     // 语句块项（声明或语句）
    Stmt,          // 语句
    CaseStmt,      // case 或 default 语句

    /*表达式分析*/
    Exp,           // 普通表达式
    Cond,          // 条件表达式
    LVal,          // 左值表达式
    PrimaryExp,    // 基本表达式
    Number,        // 整数或字符常量
    UnaryExp,      // 一元表达式
    UnaryOp,       // 单目运算符
    FuncRParams,   // 函数实参表
    MulExp,        // 乘除模表达式
    AddExp,        // 加减表达式
    RelExp,        // 关系表达式
    EqExp,         // 相等性表达式
    LAndExp,       // 逻辑与表达式
    LOrExp,        // 逻辑或表达式
    ConstExp       // 常量表达式
};

struct AstNode {
    NodeType type; // 节点类别
    Token token{TokenType::EOF_TOKEN, "", 0}; // （若为终结符节点）表示具体是什么 token
    std::vector<std::unique_ptr<AstNode>> children; // 子节点

    /***** 构造函数：创建非终结符（树杈）和终结符（树叶）******/
    explicit AstNode(NodeType type) : type(type) {}
    explicit AstNode(const Token& token) : type(NodeType::Terminal), token(token) {}
};
