#include "Frontend/Parser/Parser.h"

#include <stdexcept>
#include <utility>

using namespace std;

/********************** 获取变量的函数 **************************/
//构造函数
Parser::Parser(const vector<Token>& tokens) : tokens(tokens), current(0) {
    if (tokens.empty() || tokens.back().type != TokenType::EOF_TOKEN) {
        throw invalid_argument("[P01] Parser 的 Token 列表必须以 EOF_TOKEN 结束");
    }
}

// 获取语法错误列表
const vector<CompileError>& Parser::getErrors() const { return errors; }

/********************** 语法分析主函数 **************************/
unique_ptr<AstNode> Parser::parseCompUnit() { // 语法分析入口，返回整个语法树
    auto node = make_unique<AstNode>(NodeType::CompUnit); // 建立树根

    // 分析全局声明：识别声明开头、且后面不是 main 也不是 “标识符 + 左括号”
    while (isDeclStart() && peek(1).type != TokenType::MAINTK &&
           !(peek(1).type == TokenType::IDENFR && peek(2).type == TokenType::LPARENT)) {
        node->children.push_back(parseDecl());
    }

    // 分析普通函数：检查开头是否为 “返回类型 函数名 (” 的格式
    while ((check(TokenType::INTTK) || check(TokenType::CHARTK) || check(TokenType::VOIDTK)) 
            && peek(1).type == TokenType::IDENFR && peek(2).type == TokenType::LPARENT) {
        node->children.push_back(parseFuncDef());
    }

    // 分析 main() 函数
    node->children.push_back(parseMainFuncDef());
    expect(TokenType::EOF_TOKEN); // 主函数之后不应再有其他 Token

    return node;
}

/************************* 分析声明的函数 **************************
 parseDecl()
 ├── 常量（const）声明 → parseConstDecl()
 │   ├── parseBType()                    基本类型
 │   └── parseConstDef()                 一个或多个常量定义
 │       ├── 表达式：parseConstExp()      （可选的）数组长度
 │       └── parseConstInitVal()         必须存在的初值
 │           └── 表达式：parseConstExp()  一个或多个常量表达式
 │
 └── 变量声明 → parseVarDecl()
     ├── parseBType()                    基本类型
     └── parseVarDef()                   一个或多个变量定义
         ├── 表达式：parseConstExp()      可选的数组长度
         └── parseInitVal()              可选的初值
             └── 表达式：parseExp()       一个或多个普通表达式
*******************************************************************/
bool Parser::isDeclStart() const {
    return check(TokenType::CONSTTK) || check(TokenType::STATICTK) ||
           check(TokenType::INTTK) || check(TokenType::CHARTK);
}

unique_ptr<AstNode> Parser::parseDecl() { // 声明分析入口
    auto node = make_unique<AstNode>(NodeType::Decl);

    if (check(TokenType::CONSTTK)) node->children.push_back(parseConstDecl());
    else node->children.push_back(parseVarDecl());
    
    return node;
}

unique_ptr<AstNode> Parser::parseConstDecl() { // 常量声明分析入口
    auto node = make_unique<AstNode>(NodeType::ConstDecl);

    appendToken(*node, TokenType::CONSTTK);
    node->children.push_back(parseBType());
    node->children.push_back(parseConstDef());
    while (check(TokenType::COMMA)) {
        appendToken(*node, TokenType::COMMA);
        node->children.push_back(parseConstDef());
    }
    appendToken(*node, TokenType::SEMICN);

    return node;
}
unique_ptr<AstNode> Parser::parseBType() { // 基本类型（int/char）
    auto node = make_unique<AstNode>(NodeType::BType);
    if (!check(TokenType::INTTK) && !check(TokenType::CHARTK)) {
        throw runtime_error("[P02] 基本类型应为 int 或 char: " + peek().lexeme);
    }
    appendToken(*node, peek().type);
    return node;
}
unique_ptr<AstNode> Parser::parseConstDef() { // 单个常量声明的分析
    auto node = make_unique<AstNode>(NodeType::ConstDef);

    appendToken(*node, TokenType::IDENFR);
    if (check(TokenType::LBRACK)) {
        appendToken(*node, TokenType::LBRACK);
        node->children.push_back(parseConstExp());
        appendToken(*node, TokenType::RBRACK);
    }
    appendToken(*node, TokenType::ASSIGN); // 常量定义必须有初值
    node->children.push_back(parseConstInitVal());

    return node;
}
unique_ptr<AstNode> Parser::parseConstInitVal() { // 常量的初值
    auto node = make_unique<AstNode>(NodeType::ConstInitVal);

    if (check(TokenType::STRCON)) {
        appendToken(*node, TokenType::STRCON);
    }
    else if (check(TokenType::LBRACE)) {
        appendToken(*node, TokenType::LBRACE);
        if (isExpStart()) { // “{}” 内部允许为空
            node->children.push_back(parseConstExp());
            while (check(TokenType::COMMA)) {
                appendToken(*node, TokenType::COMMA);
                node->children.push_back(parseConstExp());
            }
        }
        appendToken(*node, TokenType::RBRACE);
    }
    else node->children.push_back(parseConstExp());

    return node;
}
unique_ptr<AstNode> Parser::parseVarDecl() { // 变量声明分析入口
    auto node = make_unique<AstNode>(NodeType::VarDecl);

    if (check(TokenType::STATICTK)) appendToken(*node, TokenType::STATICTK);
    node->children.push_back(parseBType());
    node->children.push_back(parseVarDef());
    while (check(TokenType::COMMA)) {
        appendToken(*node, TokenType::COMMA);
        node->children.push_back(parseVarDef());
    }
    appendToken(*node, TokenType::SEMICN);

    return node;
}
unique_ptr<AstNode> Parser::parseVarDef() { // 单个变量声明的分析
    auto node = make_unique<AstNode>(NodeType::VarDef);

    appendToken(*node, TokenType::IDENFR);
    if (check(TokenType::LBRACK)) {
        appendToken(*node, TokenType::LBRACK);
        node->children.push_back(parseConstExp());
        appendToken(*node, TokenType::RBRACK);
    }
    if (check(TokenType::ASSIGN)) { // 变量可以没有初值
        appendToken(*node, TokenType::ASSIGN);
        node->children.push_back(parseInitVal());
    }

    return node;
}
unique_ptr<AstNode> Parser::parseInitVal() { // 变量的初值（不同于常量，可以是普通表达式）
    auto node = make_unique<AstNode>(NodeType::InitVal);

    if (check(TokenType::STRCON)) {
        appendToken(*node, TokenType::STRCON);
    }
    else if (check(TokenType::LBRACE)) {
        appendToken(*node, TokenType::LBRACE);
        if (isExpStart()) {
            node->children.push_back(parseExp());
            while (check(TokenType::COMMA)) {
                appendToken(*node, TokenType::COMMA);
                node->children.push_back(parseExp());
            }
        }
        appendToken(*node, TokenType::RBRACE);
    }
    else node->children.push_back(parseExp());

    return node;
}

/********************** 分析函数定义的函数 ***************************
 ├── parseFuncDef()                  普通函数
 │   ├── parseFuncType()             返回类型
 │   ├── parseFuncFParams()          形参表（可省略）
 │   │   └── parseFuncFParam()       一个或多个形参
 │   │       └── 声明：parseBType()   形参类型
 │   └── 语句块：parseBlock()         函数体
 │
 └── parseMainFuncDef()              主函数
     └── 语句块：parseBlock()        主函数体
********************************************************************/
unique_ptr<AstNode> Parser::parseFuncDef() { // 分析普通函数
    auto node = make_unique<AstNode>(NodeType::FuncDef);

    node->children.push_back(parseFuncType());
    appendToken(*node, TokenType::IDENFR);
    appendToken(*node, TokenType::LPARENT);
    if (check(TokenType::INTTK) || check(TokenType::CHARTK)) {
        node->children.push_back(parseFuncFParams());
    }
    appendToken(*node, TokenType::RPARENT);
    node->children.push_back(parseBlock());

    return node;
}
unique_ptr<AstNode> Parser::parseMainFuncDef() { // 分析 main() 函数
    auto node = make_unique<AstNode>(NodeType::MainFuncDefDef);

    // 分析 “int main()”
    appendToken(*node, TokenType::INTTK);
    appendToken(*node, TokenType::MAINTK);
    appendToken(*node, TokenType::LPARENT);
    appendToken(*node, TokenType::RPARENT);

    // 分析 “{}”
    node->children.push_back(parseBlock());

    return node;
}

unique_ptr<AstNode> Parser::parseFuncType() { // 函数返回类型
    auto node = make_unique<AstNode>(NodeType::FuncType);

    if (!check(TokenType::VOIDTK) && !check(TokenType::INTTK) && !check(TokenType::CHARTK)) {
        throw runtime_error("[P03] 函数返回类型应为 void、int 或 char: " + peek().lexeme);
    }
    appendToken(*node, peek().type);

    return node;
}
unique_ptr<AstNode> Parser::parseFuncFParams() { // 函数形参表
    auto node = make_unique<AstNode>(NodeType::FuncFParams);

    node->children.push_back(parseFuncFParam());
    while (check(TokenType::COMMA)) {
        appendToken(*node, TokenType::COMMA);
        node->children.push_back(parseFuncFParam());
    }

    return node;
}
unique_ptr<AstNode> Parser::parseFuncFParam() { // 函数的单个形参
    auto node = make_unique<AstNode>(NodeType::FuncFParam);

    node->children.push_back(parseBType());
    appendToken(*node, TokenType::IDENFR);
    if (check(TokenType::LBRACK)) {
        appendToken(*node, TokenType::LBRACK);
        appendToken(*node, TokenType::RBRACK);
    }

    return node;
}

/********************** 分析语句块与语句的函数 ************************
 parseBlock()
 ├── 声明：parseDecl()             声明
 └── parseStmt()                  语句
     ├── 各种函数（包括语句块、语句）
     ├── isAssignStmt()           区分赋值和表达式语句
     └── parseCaseStmt()          switch 分支
         ├── parseNumber()        case 标签
         └── 语句：parseStmt()     分支内部的语句
*******************************************************************/
unique_ptr<AstNode> Parser::parseBlock() { // 分析 {} 语句块
    auto node = make_unique<AstNode>(NodeType::Block);

    appendToken(*node, TokenType::LBRACE);
    while (!check(TokenType::RBRACE) && !check(TokenType::EOF_TOKEN)) {
        auto item = make_unique<AstNode>(NodeType::BlockItem);
        
        if (isDeclStart()) item->children.push_back(parseDecl()); // 声明
        else item->children.push_back(parseStmt()); // 语句
        
        node->children.push_back(move(item));
    }
    appendToken(*node, TokenType::RBRACE);

    return node;
}

bool Parser::isAssignStmt() { // 判断是否为赋值语句（否则为表达式语句）
    if (!check(TokenType::IDENFR) || peek(1).type == TokenType::LPARENT) return false;

    // a[i] = 1 与 a[i] + 1 的开头相同，先试读完整左值再看是否为 '='
    size_t savedCurrent = current;
    size_t savedErrors = errors.size();
    auto lval = parseLVal();
    bool assignment = check(TokenType::ASSIGN);

    // 预读不应改变正式分析的状态，缺失 ']' 的错误也留到正式分析时记录
    current = savedCurrent;
    errors.resize(savedErrors);

    return assignment;
}
unique_ptr<AstNode> Parser::parseStmt() { // 分析一条语句
    auto node = make_unique<AstNode>(NodeType::Stmt);

    if (check(TokenType::RETURNTK)) { // 分析 return 语句
        appendToken(*node, TokenType::RETURNTK);
        if (isExpStart()) node->children.push_back(parseExp()); // 分析表达式
        appendToken(*node, TokenType::SEMICN);
    }
    else if (check(TokenType::LBRACE)) { // 分析 {} 语句块
        node->children.push_back(parseBlock());
    }
    else if (check(TokenType::SEMICN)) { // 分析 “;”
        appendToken(*node, TokenType::SEMICN);
    }
    else if (check(TokenType::IFTK)) { // 分析 if-else 语句
        appendToken(*node, TokenType::IFTK);
        appendToken(*node, TokenType::LPARENT);
        node->children.push_back(parseCond());
        appendToken(*node, TokenType::RPARENT);
        node->children.push_back(parseStmt());
        
        // 递归分析内层语句后再检查 else，自然与最近的未匹配 if 结合
        if (check(TokenType::ELSETK)) {
            appendToken(*node, TokenType::ELSETK);
            node->children.push_back(parseStmt());
        }
    }
    else if (check(TokenType::WHILETK)) { // 分析 while 语句
        appendToken(*node, TokenType::WHILETK);
        appendToken(*node, TokenType::LPARENT);
        node->children.push_back(parseCond());
        appendToken(*node, TokenType::RPARENT);
        node->children.push_back(parseStmt());
    }
    else if (check(TokenType::SWITCHTK)) { // 分析 switch-case 语句
        appendToken(*node, TokenType::SWITCHTK);
        appendToken(*node, TokenType::LPARENT);
        node->children.push_back(parseExp());
        appendToken(*node, TokenType::RPARENT);
        appendToken(*node, TokenType::LBRACE);
        while (check(TokenType::CASETK) || check(TokenType::DEFAULTTK)) {
            node->children.push_back(parseCaseStmt());
        }
        appendToken(*node, TokenType::RBRACE);
    }
    else if (check(TokenType::BREAKTK) || check(TokenType::CONTINUETK)) { // break/continue
        appendToken(*node, peek().type);
        appendToken(*node, TokenType::SEMICN);
    }
    else if (check(TokenType::PRINTFTK)) { // 分析 printf 语句
        appendToken(*node, TokenType::PRINTFTK);
        appendToken(*node, TokenType::LPARENT);
        appendToken(*node, TokenType::STRCON);
        while (check(TokenType::COMMA)) {
            appendToken(*node, TokenType::COMMA);
            node->children.push_back(parseExp());
        }
        appendToken(*node, TokenType::RPARENT);
        appendToken(*node, TokenType::SEMICN);
    }
    else if (isExpStart()) { // 分析赋值语句和表达式语句
        if (isAssignStmt()) { // 赋值语句
            node->children.push_back(parseLVal());
            appendToken(*node, TokenType::ASSIGN);
            node->children.push_back(parseExp());
        }
        else { // 表达式语句
            node->children.push_back(parseExp());
        }
        appendToken(*node, TokenType::SEMICN);
    }
    else throw runtime_error("[P04] 此处需要语句: " + peek().lexeme);

    return node;
}
unique_ptr<AstNode> Parser::parseCaseStmt() { // 分析 switch-case 语句的一个分支
    auto node = make_unique<AstNode>(NodeType::CaseStmt);

    if (check(TokenType::CASETK)) { // case 分支
        appendToken(*node, TokenType::CASETK);
        node->children.push_back(parseNumber()); // case 后面一定有数值
    }
    else appendToken(*node, TokenType::DEFAULTTK); // default 分支
    appendToken(*node, TokenType::COLON);

    // 每个分支可以没有语句。若有，则由 parseStmt() 完整处理
    while (!check(TokenType::CASETK) && !check(TokenType::DEFAULTTK) &&
           !check(TokenType::RBRACE) && !check(TokenType::EOF_TOKEN)) {
        node->children.push_back(parseStmt());
    }

    return node;
}

/********************** 分析表达式的函数 *****************************
条件表达式：parseCond()
            └── parseLOrExp()          逻辑或（||）
                └── parseLAndExp()     逻辑与（&&）
                    └── parseEqExp()   相等判断（==、!=）
                        └── parseRelExp()   大小判断（<、>、<=、>=）
                            └── parseAddExp()   加减（+、-）
                                └── parseMulExp()   乘除或（*、/、%）
                                    └── parseUnaryExp()   一元运算与其他紧密结构
                                        ├── 单目运算 → parseUnaryOp() + 递归 parseUnaryExp()
                                        ├── 函数调用 → parseFuncRParams()
                                        ├── 类型转换 → 递归 parseUnaryExp()
                                        └── 基本表达式 → parsePrimaryExp()
                                            ├── 括号 → parseExp()
                                            ├── 左值 → parseLVal()
                                            └── 数值 → parseNumber()
普通表达式：parseExp()      ──→ parseAddExp()
常量表达式：parseConstExp() ──→ parseAddExp()
********************************************************************/
bool Parser::isExpStart() const { // 判断当前 token 是不是表达式的开头（不消费）
    // 包含：标识符、整数常量、字符常量、左小括号、正负号、逻辑非（感叹号）
    return check(TokenType::IDENFR) || check(TokenType::INTCON) ||
           check(TokenType::CHARCON) || check(TokenType::LPARENT) ||
           check(TokenType::PLUS) || check(TokenType::MINU) || check(TokenType::NOT);
}

unique_ptr<AstNode> Parser::parseExp() { // 普通表达式：a+2*3、f(1)、arr[i]
    auto node = make_unique<AstNode>(NodeType::Exp);
    node->children.push_back(parseAddExp());
    return node;
}
unique_ptr<AstNode> Parser::parseCond() { // 条件表达式：a<b&&a>1
    auto node = make_unique<AstNode>(NodeType::Cond);
    node->children.push_back(parseLOrExp());
    return node;
}
unique_ptr<AstNode> Parser::parseConstExp() { // 常量（const）表达式：数值、数值与运算、常量
    auto node = make_unique<AstNode>(NodeType::ConstExp);
    node->children.push_back(parseAddExp());
    return node;
}

unique_ptr<AstNode> Parser::parseLOrExp() { // 逻辑或（||）表达式
    auto node = make_unique<AstNode>(NodeType::LOrExp);

    node->children.push_back(parseLAndExp());
    while (check(TokenType::OR)) {
        auto parent = make_unique<AstNode>(NodeType::LOrExp);
        parent->children.push_back(move(node));
        appendToken(*parent, TokenType::OR);
        parent->children.push_back(parseLAndExp());
        node = move(parent);
    }

    return node;
}
unique_ptr<AstNode> Parser::parseLAndExp() { // 逻辑与（&&）表达式
    auto node = make_unique<AstNode>(NodeType::LAndExp);

    node->children.push_back(parseEqExp());
    while (check(TokenType::AND)) {
        auto parent = make_unique<AstNode>(NodeType::LAndExp);
        parent->children.push_back(move(node));
        appendToken(*parent, TokenType::AND);
        parent->children.push_back(parseEqExp());
        node = move(parent);
    }

    return node;
}
unique_ptr<AstNode> Parser::parseEqExp() { // 相等判断（==、!=）表达式
    auto node = make_unique<AstNode>(NodeType::EqExp);
    
    node->children.push_back(parseRelExp());
    while (check(TokenType::EQL) || check(TokenType::NEQ)) {
        auto parent = make_unique<AstNode>(NodeType::EqExp);
        parent->children.push_back(move(node));
        appendToken(*parent, peek().type);
        parent->children.push_back(parseRelExp());
        node = move(parent);
    }

    return node;
}
unique_ptr<AstNode> Parser::parseRelExp() { // 大小判断（<、<=、>、>=）表达式
    auto node = make_unique<AstNode>(NodeType::RelExp);

    node->children.push_back(parseAddExp());
    while (check(TokenType::LSS) || check(TokenType::GRE) ||
           check(TokenType::LEQ) || check(TokenType::GEQ)) {
        auto parent = make_unique<AstNode>(NodeType::RelExp);
        parent->children.push_back(move(node));
        appendToken(*parent, peek().type);
        parent->children.push_back(parseAddExp());
        node = move(parent);
    }

    return node;
}
unique_ptr<AstNode> Parser::parseAddExp() { // 加减（+、-）表达式
    auto node = make_unique<AstNode>(NodeType::AddExp);

    node->children.push_back(parseMulExp());
    while (check(TokenType::PLUS) || check(TokenType::MINU)) {
        // 已有子树放在左侧，使 a - b - c 按 (a - b) - c 构树
        auto parent = make_unique<AstNode>(NodeType::AddExp);
        parent->children.push_back(move(node));
        appendToken(*parent, peek().type);
        parent->children.push_back(parseMulExp());
        node = move(parent);
    }

    return node;
}
unique_ptr<AstNode> Parser::parseMulExp() { // 乘除模（*、/、%）表达式
    auto node = make_unique<AstNode>(NodeType::MulExp);

    node->children.push_back(parseUnaryExp());
    while (check(TokenType::MULT) || check(TokenType::DIV) || check(TokenType::MOD)) {
        auto parent = make_unique<AstNode>(NodeType::MulExp);
        parent->children.push_back(move(node));
        appendToken(*parent, peek().type);
        parent->children.push_back(parseUnaryExp());
        node = move(parent);
    }

    return node;
}
unique_ptr<AstNode> Parser::parseUnaryExp() { // 一元运算与其他紧密结构
    auto node = make_unique<AstNode>(NodeType::UnaryExp);

    if (check(TokenType::PLUS) || check(TokenType::MINU) 
                    || check(TokenType::NOT)) { // 单目运算（+a、-a、!a）
        node->children.push_back(parseUnaryOp());
        node->children.push_back(parseUnaryExp()); // 递归
    }
    else if (check(TokenType::IDENFR) 
                    && peek(1).type == TokenType::LPARENT) { // 函数调用
        appendToken(*node, TokenType::IDENFR);
        appendToken(*node, TokenType::LPARENT);
        if (isExpStart()) node->children.push_back(parseFuncRParams());
        appendToken(*node, TokenType::RPARENT);
    }
    else if (check(TokenType::LPARENT) && (peek(1).type == TokenType::INTTK 
                    || peek(1).type == TokenType::CHARTK)) { // 强制类型转换
        appendToken(*node, TokenType::LPARENT);
        node->children.push_back(parseBType());
        appendToken(*node, TokenType::RPARENT);
        node->children.push_back(parseUnaryExp()); // 递归
    }
    else // 基本表达式：a、123、(a+b)
        node->children.push_back(parsePrimaryExp()); 

    return node;
}
unique_ptr<AstNode> Parser::parseUnaryOp() { // 单目运算符（+、-、!）
    auto node = make_unique<AstNode>(NodeType::UnaryOp);

    if (!check(TokenType::PLUS) && !check(TokenType::MINU) && !check(TokenType::NOT)) {
        throw runtime_error("[P05] 此处需要单目运算符: " + peek().lexeme);
    }
    appendToken(*node, peek().type);

    return node;
}
unique_ptr<AstNode> Parser::parseFuncRParams() { // 函数实参表
    auto node = make_unique<AstNode>(NodeType::FuncRParams);

    node->children.push_back(parseExp());
    while (check(TokenType::COMMA)) {
        appendToken(*node, TokenType::COMMA);
        node->children.push_back(parseExp());
    }

    return node;
}
unique_ptr<AstNode> Parser::parsePrimaryExp() { // 基本表达式
    auto node = make_unique<AstNode>(NodeType::PrimaryExp);

    if (check(TokenType::LPARENT)) { // 括号表达式
        appendToken(*node, TokenType::LPARENT);
        node->children.push_back(parseExp()); // 普通表达式
        appendToken(*node, TokenType::RPARENT);
    }
    else if (check(TokenType::IDENFR)) { // 标识符，变量或数组元素
        node->children.push_back(parseLVal());
    }
    else { // 数值
        node->children.push_back(parseNumber());
    }

    return node;
}
unique_ptr<AstNode> Parser::parseLVal() { // 左值（变量或数组元素）
    auto node = make_unique<AstNode>(NodeType::LVal);

    appendToken(*node, TokenType::IDENFR);
    if (check(TokenType::LBRACK)) {
        appendToken(*node, TokenType::LBRACK);
        node->children.push_back(parseExp()); // 普通表达式
        appendToken(*node, TokenType::RBRACK);
    }

    return node;
}
unique_ptr<AstNode> Parser::parseNumber() { // 数值（整数或字符常量）
    auto node = make_unique<AstNode>(NodeType::Number);

    if (!check(TokenType::INTCON) && !check(TokenType::CHARCON)) {
        throw runtime_error("[P06] 数值应为整数或字符常量: " + peek().lexeme);
    }
    appendToken(*node, peek().type);

    return node;
}

/***************************** 工具函数 ******************************/
const Token& Parser::peek(size_t offset) const { // 只读后续 token
    if (offset >= tokens.size() - current) return tokens.back(); // 返回 EOF
    return tokens[current + offset];
}
const Token& Parser::advance() { // 消费当前 token 并前进一个单位
    const Token& token = peek();
    if (token.type != TokenType::EOF_TOKEN) current++;
    return token;
}

bool Parser::check(TokenType type) const { // 检查当前 token 的类型
    return peek().type == type; 
}
bool Parser::match(TokenType type) { // 匹配成功时消费当前 token 并前进，否则无操作
    if (!check(type)) return false;
    advance();
    return true;
}
bool Parser::expect(TokenType type) { // 要求指定符号，缺少 ;、)、] 时记录 i/j/k 错误
    if (match(type)) return true;

    ErrorType code;
    switch (type) {
        case TokenType::SEMICN: code = ErrorType::i; break;
        case TokenType::RPARENT: code = ErrorType::j; break;
        case TokenType::RBRACK: code = ErrorType::k; break;
        default:
            throw runtime_error("[P07] Parser 遇到非预期的 Token: " + peek().lexeme);
    }

    // 缺失符号记在前一个 Token 所在行；虚拟补全，不消费当前 Token
    int line = current > 0 ? tokens[current - 1].line : peek().line;
    errors.push_back({line, code});
    return false;
}

void Parser::appendToken(AstNode& node, TokenType type) { // 匹配一种 token 并加入子树
    const Token& token = peek();
    // 缺少符号时记录错误，不把下一个真实 Token 错放进树中
    if (expect(type)) node.children.push_back(make_unique<AstNode>(token));
}
