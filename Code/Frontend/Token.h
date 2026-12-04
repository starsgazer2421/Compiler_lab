#pragma once

#include <string>

enum class TokenType {
    IDENFR,    // 标识符，如 variable、_sum
    INTCON,    // 整数常量，如 0、123
    CHARCON,   // 字符常量，如 'a'、'\n'
    STRCON,    // 字符串常量，如 "hello"

    CONSTTK,     // 关键字 const
    INTTK,       // 关键字 int
    CHARTK,      // 关键字 char
    VOIDTK,      // 关键字 void
    MAINTK,      // 关键字 main
    IFTK,        // 关键字 if
    ELSETK,      // 关键字 else
    WHILETK,     // 关键字 while
    SWITCHTK,    // 关键字 switch
    CASETK,      // 关键字 case
    DEFAULTTK,   // 关键字 default
    BREAKTK,     // 关键字 break
    CONTINUETK,  // 关键字 continue
    RETURNTK,    // 关键字 return
    STATICTK,    // 关键字 static
    PRINTFTK,    // 关键字 printf

    NOT,     // 逻辑非 !
    AND,     // 逻辑与 &&
    OR,      // 逻辑或 ||
    PLUS,    // 加号 +
    MINU,    // 减号 -
    MULT,    // 乘号 *
    DIV,     // 除号 /
    MOD,     // 取模 %
    LSS,     // 小于 <
    LEQ,     // 小于等于 <=
    GRE,     // 大于 >
    GEQ,     // 大于等于 >=
    EQL,     // 等于 ==
    NEQ,     // 不等于 !=
    ASSIGN,  // 赋值号 =

    SEMICN,   // 分号 ;
    COMMA,    // 逗号 ,
    COLON,    // 冒号 :
    LPARENT,  // 左小括号 (
    RPARENT,  // 右小括号 )
    LBRACK,   // 左中括号 [
    RBRACK,   // 右中括号 ]
    LBRACE,   // 左大括号 {
    RBRACE,   // 右大括号 }

    EOF_TOKEN  // 文件结束标记，仅供编译器内部使用
};

struct Token {
    TokenType type; // token 种类
    std::string lexeme; // token 具体内容
    int line; // token 所在行号
};

std::string tokenTypeToString(TokenType type);
