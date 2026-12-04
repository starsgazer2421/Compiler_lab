#pragma once

#include <cstddef>
#include <vector>

#include "Common/CompileError.h"
#include "Frontend/AST/AstNode.h"
#include "Frontend/Token.h"

class Parser {
public:
    explicit Parser(const std::vector<Token>& tokens); // 构造函数

    std::unique_ptr<AstNode> parseCompUnit(); // 分析整个程序并返回语法树
    const std::vector<CompileError>& getErrors() const; // 获取语法错误列表

private:
    /********************************* 变量 *************************************/
    const std::vector<Token>& tokens;  // 引用 Lexer 生成的完整 Token 列表
    std::size_t current;               // 当前 Token 的下标
    std::vector<CompileError> errors;  // Parser 的错误列表

    /******************************** 工具函数 **********************************/
    const Token& peek(std::size_t offset = 0) const; // 只查看后续 Token，超出末尾时返回 EOF
    const Token& advance(); // 消费当前 Token，遇到 EOF 不再前进

    bool check(TokenType type) const; // 检查当前 Token 的类别，不消费
    bool match(TokenType type); // 匹配成功时消费，否则保持位置不变
    bool expect(TokenType type); // 要求指定符号，缺少 ;、)、] 时记录 i/j/k 错误

    void appendToken(AstNode& node, TokenType type); // 匹配终结符并加入子节点

    /***************************** 针对声明的语法分析 ***************************/
    bool isDeclStart() const; // 判断是否以声明关键字开头
    std::unique_ptr<AstNode> parseDecl(); // 分析声明（常量/变量）
    
    std::unique_ptr<AstNode> parseConstDecl(); // const 声明，可包含多个定义
    std::unique_ptr<AstNode> parseBType(); // 基本类型 int 或 char
    std::unique_ptr<AstNode> parseConstDef(); // 常量及可选的数组长度、必需的初值
    std::unique_ptr<AstNode> parseConstInitVal(); // 常量初值或花括号初值列表
    std::unique_ptr<AstNode> parseVarDecl(); // （可选 static 的）变量声明
    std::unique_ptr<AstNode> parseVarDef(); // 变量及可选的数组长度、初值
    std::unique_ptr<AstNode> parseInitVal(); // 变量初值或花括号初值列表

    /***************************** 针对函数的语法分析 ***************************/
    std::unique_ptr<AstNode> parseFuncDef(); // 分析普通函数
    std::unique_ptr<AstNode> parseMainFuncDef(); // 分析 main() 函数
    
    std::unique_ptr<AstNode> parseFuncType(); // 函数返回类型 void、int 或 char
    std::unique_ptr<AstNode> parseFuncFParams(); // 函数形参表
    std::unique_ptr<AstNode> parseFuncFParam(); // 单个形参，可为一维数组

    /************************** 针对语句（块）的语法分析 ***************************/
    std::unique_ptr<AstNode> parseBlock(); // 分析 {} 语句块

    bool isAssignStmt(); // 预读左值，区分赋值语句和表达式语句
    std::unique_ptr<AstNode> parseStmt(); // 分析文法中的所有语句分支
    std::unique_ptr<AstNode> parseCaseStmt(); // switch 中的 case/default 分支
    
    /**************************** 针对表达式的语法分析 ***************************/
    bool isExpStart() const; // 判断当前 Token 是否可以作为表达式的开头
    std::unique_ptr<AstNode> parseExp(); // 普通表达式：AddExp
    std::unique_ptr<AstNode> parseCond(); // 条件表达式：LOrExp
    std::unique_ptr<AstNode> parseConstExp(); // 常量表达式：AddExp

    std::unique_ptr<AstNode> parseLOrExp(); // 逻辑或（||）
    std::unique_ptr<AstNode> parseLAndExp(); // 逻辑与（&&）
    std::unique_ptr<AstNode> parseEqExp(); // 相等判断（==、!=）
    std::unique_ptr<AstNode> parseRelExp(); // 大小判断（<、>、<=、>=）
    std::unique_ptr<AstNode> parseAddExp(); // 加减（+、-）
    std::unique_ptr<AstNode> parseMulExp(); // 乘除模（*、/、%）
    std::unique_ptr<AstNode> parseUnaryExp(); // 一元运算与其他紧密结构
    std::unique_ptr<AstNode> parseUnaryOp(); // 单目运算符（+、-、!）
    std::unique_ptr<AstNode> parseFuncRParams(); // 函数实参表
    std::unique_ptr<AstNode> parsePrimaryExp(); // 基本表达式（括号表达式、左值或数值）
    std::unique_ptr<AstNode> parseLVal(); // 左值（标识符及可选的数组下标）
    std::unique_ptr<AstNode> parseNumber(); // 数值（整数或字符常量）

};
