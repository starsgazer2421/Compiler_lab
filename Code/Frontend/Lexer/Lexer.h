#pragma once

#include <istream>
#include <vector>
#include "Common/CompileError.h"
#include "Frontend/Token.h"

class Lexer {
public:
    explicit Lexer(std::istream& input); // 构造函数

    Token next(); // 读取并返回下一个 Token
    const std::vector<CompileError>& getErrors() const; // 获取词法错误列表

private:
    /********************** 变量 ****************************/
    std::istream& input;   // 源程序输入流
    int currentLine;  // 当前行号，初始为 1
    std::vector<CompileError> errors; // 扫描过程中发现的词法错误
    
    /********************** 函数 ****************************/
    int peek(); // 只查看下一个字符，不从输入流取出。返回 int 是为了同时能表示 EOF
    int advance(); // 读取并消耗下一个字符，读到换行符时更新行号
    bool isAtEnd(); // 判断输入流是否已到达文件末尾
    bool match(char expected); // 如果下一个字符是预期字符，则消耗它并返回 true，否则 false

    void skipWhite(); // 跳过空白字符
    void skipLineCmt(); // 跳过单行注释
    void skipBlockCmt(); // 跳过多行注释

    Token scanIdent(int startLine, char firstChar); // 扫描标识符或关键字
    Token scanInteger(int startLine, char firstChar); // 扫描整数常量
    Token scanChar(int startLine); // 扫描字符常量
    Token scanString(int startLine); // 扫描字符串常量
    Token scanSymbol(int startLine, char firstChar); // 扫描运算符或分隔符
};
