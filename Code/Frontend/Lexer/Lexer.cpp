#include "Frontend/Lexer/Lexer.h"

#include <stdexcept>
#include <unordered_map>

using namespace std;

namespace {
constexpr int LEXER_EOF = istream::traits_type::eof(); // 输入流结束返回值

const unordered_map<string, TokenType> KEYWORDS = {
    {"const", TokenType::CONSTTK},
    {"int", TokenType::INTTK},
    {"char", TokenType::CHARTK},
    {"void", TokenType::VOIDTK},
    {"main", TokenType::MAINTK},
    {"if", TokenType::IFTK},
    {"else", TokenType::ELSETK},
    {"while", TokenType::WHILETK},
    {"switch", TokenType::SWITCHTK},
    {"case", TokenType::CASETK},
    {"default", TokenType::DEFAULTTK},
    {"break", TokenType::BREAKTK},
    {"continue", TokenType::CONTINUETK},
    {"return", TokenType::RETURNTK},
    {"static", TokenType::STATICTK},
    {"printf", TokenType::PRINTFTK}
};

// 标识符 [A-Za-z_][A-Za-z0-9_]* 规则
bool isLetter(int ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); }
bool isDigit(int ch) { return ch >= '0' && ch <= '9'; }
bool isIdentStart(int ch) { return isLetter(ch) || ch == '_'; }
bool isIdentPart(int ch) { return isIdentStart(ch) || isDigit(ch); }
}

/********************** 获取变量的函数 **************************/
// 构造函数
Lexer::Lexer(istream& input) : input(input), currentLine(1) {}

// 获取词法错误列表
const vector<CompileError>& Lexer::getErrors() const { return errors;}

/********************** 读取 Token 的函数 **************************/
// 主函数：读取并返回下一个 Token
Token Lexer::next() {
    while (true) {
        // 跳过空白
        skipWhite(); 

        // 结束
        if (isAtEnd()) return {TokenType::EOF_TOKEN, "", currentLine}; 

        int startLine = currentLine;
        int ch = advance();

        // 跳过单行注释
        if (ch == '/' && match('/')) { 
            skipLineCmt();
            continue;
        }

        // 跳过多行注释
        if (ch == '/' && match('*')) { 
            skipBlockCmt();
            continue;
        }

        // 读取并返回下一个 Token
        if (isIdentStart(ch)) return scanIdent(startLine, char(ch));
        if (isDigit(ch)) return scanInteger(startLine, char(ch));
        if (ch == '\'') return scanChar(startLine);
        if (ch == '"') return scanString(startLine);
        return scanSymbol(startLine, char(ch));
    }
}

int Lexer::peek() { return input.peek(); } // 只查看（不取出）下一个字符
int Lexer::advance() { // 读取并消耗下一个字符，读到换行符时更新行号
    int ch = input.get();
    if (ch == '\n') currentLine++;
    return ch;
}
bool Lexer::isAtEnd() { return peek() == LEXER_EOF; } // 判断输入流是否已到达文件末尾
bool Lexer::match(char expected) { // 判断下一个字符是否为预期字符，是则消耗
    if (isAtEnd() || peek() != expected) return false;
    advance();
    return true;
}

void Lexer::skipWhite() { // 跳过空白字符
    while (!isAtEnd()) {
        int ch = peek();
        if (ch != ' ' && ch != '\t' && ch != '\r' &&
            ch != '\n' && ch != '\v' && ch != '\f') {
            break;
        }
        advance();
    }
}
void Lexer::skipLineCmt() { // 跳过 // 到行末之间的单行注释内容
    while (!isAtEnd() && peek() != '\n') {
        advance();
    }
}
void Lexer::skipBlockCmt() { // 跳过 /* 和第一个 */ 之间的多行注释内容
    while (!isAtEnd()) {
        int ch = advance();
        if (ch == '*' && match('/')) return;
    }

    throw runtime_error("[L01] 多行注释缺少结束符 */");
}

Token Lexer::scanIdent(int startLine, char firstChar) { // 扫描标识符或关键字
    string lexeme(1, firstChar);
    while (isIdentPart(peek())) {
        lexeme += char(advance());
    }
    auto keyword = KEYWORDS.find(lexeme);
    if (keyword != KEYWORDS.end()) {
        return {keyword->second, lexeme, startLine};
    }
    return {TokenType::IDENFR, lexeme, startLine};
}
Token Lexer::scanInteger(int startLine, char firstChar) { // 扫描整数常量
    string lexeme(1, firstChar);
    while (isDigit(peek())) {
        lexeme += char(advance());
    }
    return {TokenType::INTCON, lexeme, startLine};
}
Token Lexer::scanChar(int startLine) { // 扫描字符常量（开头单引号 next() 已读取）
    string lexeme = "'";

    if (isAtEnd()) throw runtime_error("[L02] 字符常量缺少内容");

    int ch = advance();
    if (ch == '\n') throw runtime_error("[L03] 字符常量中不能出现换行");
    lexeme += char(ch);

    if (ch == '\\') {
        if (isAtEnd()) throw runtime_error("[L04] 字符常量的转义序列不完整");

        int escaped = advance();
        if (escaped == '\n') throw runtime_error("[L05] 字符常量中不能出现换行");
        lexeme += char(escaped);
    }

    if (!match('\'')) throw runtime_error("[L06] 字符常量缺少结束单引号");
    lexeme += '\'';

    return {TokenType::CHARCON, lexeme, startLine};
}
Token Lexer::scanString(int startLine) { // 扫描字符串常量（开头双引号 next() 已读取）
    string lexeme = "\"";

    while (!isAtEnd()) {
        int ch = advance();

        if (ch == '\n') throw runtime_error("[L07] 字符串常量中不能出现换行");

        lexeme += char(ch);
        if (ch == '"') return {TokenType::STRCON, lexeme, startLine};

        if (ch == '\\') {
            if (isAtEnd()) throw runtime_error("[L08] 字符串常量的转义序列不完整");

            int escaped = advance();
            if (escaped == '\n') throw runtime_error("[L09] 字符串常量中不能出现换行");
            lexeme += char(escaped);
        }
    }

    throw runtime_error("[L10] 字符串常量缺少结束双引号");
}
Token Lexer::scanSymbol(int startLine, char firstChar) { // 扫描运算符或分隔符
    switch (firstChar) {
        case '+':
            return {TokenType::PLUS, "+", startLine};
        case '-':
            return {TokenType::MINU, "-", startLine};
        case '*':
            return {TokenType::MULT, "*", startLine};
        case '%':
            return {TokenType::MOD, "%", startLine};
        case '/':
            return {TokenType::DIV, "/", startLine};

        case '!':
            if (match('=')) return {TokenType::NEQ, "!=", startLine};
            return {TokenType::NOT, "!", startLine};
        case '<':
            if (match('=')) return {TokenType::LEQ, "<=", startLine};
            return {TokenType::LSS, "<", startLine};
        case '>':
            if (match('=')) return {TokenType::GEQ, ">=", startLine};
            return {TokenType::GRE, ">", startLine};
        case '=':
            if (match('=')) return {TokenType::EQL, "==", startLine};
            return {TokenType::ASSIGN, "=", startLine};

        case '&':
            if (match('&')) return {TokenType::AND, "&&", startLine};
            errors.push_back({startLine, ErrorType::a});
            return {TokenType::AND, "&", startLine};
        case '|':
            if (match('|')) return {TokenType::OR, "||", startLine};
            errors.push_back({startLine, ErrorType::a});
            return {TokenType::OR, "|", startLine};

        case ';':
            return {TokenType::SEMICN, ";", startLine};
        case ',':
            return {TokenType::COMMA, ",", startLine};
        case ':':
            return {TokenType::COLON, ":", startLine};
        case '(':
            return {TokenType::LPARENT, "(", startLine};
        case ')':
            return {TokenType::RPARENT, ")", startLine};
        case '[':
            return {TokenType::LBRACK, "[", startLine};
        case ']':
            return {TokenType::RBRACK, "]", startLine};
        case '{':
            return {TokenType::LBRACE, "{", startLine};
        case '}':
            return {TokenType::RBRACE, "}", startLine};

        default:
            throw runtime_error("[L11] Lexer 遇到尚未支持的字符: " + string(1, firstChar));
    }
}
