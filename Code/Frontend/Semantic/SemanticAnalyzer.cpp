#include "Frontend/Semantic/SemanticAnalyzer.h"

#include <charconv>
#include <optional>
#include <stdexcept>
#include <utility>

using namespace std;

/************************ 语义分析入口 *************************/
void SemanticAnalyzer::analyze(const AstNode& root) {
    table = SymbolTable(); // 建表
    info = SemanticInfo(); // 建立中间代码生成接口
    symbols.clear();
    errors.clear();
    builtins.clear();
    curFuncReturnType = ValueType::Void;
    whileDepth = 0;
    switches.clear();

    initializeBuiltins(); // 预置库函数
    analyzeNode(root);
    symbols = table.getSymbols();
}

const vector<Symbol>& SemanticAnalyzer::getSymbols() const { return symbols; }
const vector<CompileError>& SemanticAnalyzer::getErrors() const { return errors; }
const SemanticInfo& SemanticAnalyzer::getInfo() const { return info; }

/************************* 库函数预置 *************************/
void SemanticAnalyzer::initializeBuiltins() { // 登记库函数签名
    addBuiltin("get_int", ValueType::Int, {});
    addBuiltin("get_char", ValueType::Char, {});
    addBuiltin("get_string", ValueType::Void, {ValueType::CharArray, ValueType::Int});
    addBuiltin("put_int", ValueType::Void, {ValueType::Int});
    addBuiltin("put_char", ValueType::Void, {ValueType::Char});
    addBuiltin("put_string", ValueType::Void, {ValueType::CharArray});
}
void SemanticAnalyzer::addBuiltin(const string& name, ValueType returnType, vector<ValueType> parameters) { // 创建并保存一个库函数符号
    Symbol symbol;
    symbol.name = name;
    symbol.kind = SymbolKind::Function;
    symbol.type = returnType;
    symbol.paramType = move(parameters);
    symbol.SymbolId = int(info.symbols.size()); // 库函数也有 id
    info.symbols.push_back(symbol); // 库函数只进入内部信息，不进入用户作用域。
    builtins.emplace(name, move(symbol));
}

/************************* AST 遍历 **************************/
void SemanticAnalyzer::analyzeNode(const AstNode& node) { // 分析某一结点（分配到不同类型）
    switch (node.type) {
        case NodeType::ConstDecl:
        case NodeType::VarDecl:
            analyzeDecl(node); // 分析声明
            return;
        case NodeType::FuncDef:
        case NodeType::MainFuncDefDef:
            analyzeFunction(node); // 分析函数
            return;
        case NodeType::Block:
            analyzeBlock(node, true); // 分析语句块（作用域）
            return;
        case NodeType::Stmt:
            analyzeStmt(node); // 分析语句
            return;
        case NodeType::Exp:
        case NodeType::ConstExp:
        case NodeType::Cond:
            analyzeExp(node); // 分析表达式（普通表达式、常量表达式、条件表达式）
            return;
        default:
            // CompUnit（编译单元）、Decl（常量/变量）、BlockItem（声明/语句）等，分析子节点
            for (const auto& child : node.children) analyzeNode(*child);
    }
}
void SemanticAnalyzer::analyzeDecl(const AstNode& node) { // 分析声明
    const AstNode* baseType = findChild(node, NodeType::BType); // 找声明的类型
    if (!baseType) throw invalid_argument("[S01] 声明节点缺少 BType");
    ValueType type = readType(*baseType);

    for (const auto& child : node.children) { // 处理每一个常量/变量名
        if (child->type != NodeType::ConstDef && child->type != NodeType::VarDef) {
            continue;
        }
        Symbol symbol = makeSymbol(*child, type, SymbolKind::Variable);
        symbol.isConst = (node.type == NodeType::ConstDecl);
        symbol.isStatic = (findToken(node, TokenType::STATICTK) != nullptr);

        // 数组长度属于声明符的一部分，先按此前可见的名字检查
        const AstNode* length = findChild(*child, NodeType::ConstExp);
        if (length) {
            ValueType sizeType = analyzeExp(*length);
            checkType(sizeType, ValueType::Int, firstLine(*length));
        }

        // 登记该常量/变量的名字
        insertSymbol(symbol, *child);

        // 检查初值（名字登记后再检查，这样同条声明的前一个定义也已经可见）
        for (const auto& part : child->children) {
            if (part->type == NodeType::ConstInitVal || part->type == NodeType::InitVal) {
                analyzeInitializer(*part, symbol);
                break;
            }
        }
    }
}
void SemanticAnalyzer::analyzeFunction(const AstNode& node) { // 分析函数
    const AstNode* params = findChild(node, NodeType::FuncFParams); // 查找形参表
    vector<Symbol> parameters; // 形参表
    vector<const AstNode*> paramNodes; // 与形参逐一对应，用于记录声明节点绑定。
    if (params) {
        for (const auto& child : params->children) { // 逐个处理形参
            if (child->type != NodeType::FuncFParam) {
                continue;
            }
            const AstNode* baseType = findChild(*child, NodeType::BType);
            if (!baseType) throw invalid_argument("[S02] 形参节点缺少 BType");
            parameters.push_back(makeSymbol(*child, readType(*baseType), SymbolKind::Parameter));
            paramNodes.push_back(child.get());
        }
    }

    curFuncReturnType = ValueType::Int; // main 的返回类型
    if (node.type == NodeType::FuncDef) { // 若不是 main 函数，登记该函数到符号表中
        const AstNode* returnType = findChild(node, NodeType::FuncType);
        if (!returnType) throw invalid_argument("[S03] 函数节点缺少 FuncType");

        // 建立符号
        Symbol function = makeSymbol(node, readType(*returnType), SymbolKind::Function);
        curFuncReturnType = function.type; // 设置当前分析的函数的返回类型
        for (const Symbol& p : parameters) { // 补充形参表
            function.paramType.push_back(p.type);
        }
        insertSymbol(move(function), node);
    }
    else { // main 需要内部函数描述，要创建 symbol 并加入 info
        Symbol mainFunction;
        mainFunction.SymbolId = int(info.symbols.size());
        mainFunction.name = "main";
        const Token* name = findToken(node, TokenType::MAINTK);
        mainFunction.line = name ? name->line : firstLine(node);
        mainFunction.scopeId = table.getCurScopeId();
        mainFunction.kind = SymbolKind::Function;
        mainFunction.type = ValueType::Int;
        info.declSymbols[&node] = mainFunction.SymbolId;
        info.symbols.push_back(move(mainFunction));
    }

    // 分配函数内部作用域，分析内部内容
    table.enterScope();
    for (size_t i = 0; i < parameters.size(); ++i) { // 将形参逐个插入符号表，并绑定对应形参节点。
        insertSymbol(move(parameters[i]), *paramNodes[i]);
    }
    const AstNode* block = findChild(node, NodeType::Block);
    if (block) analyzeBlock(*block, false); // 形参与函数体最外层共用作用域
    if (block && curFuncReturnType != ValueType::Void && !endsWithReturn(*block)) {
        // 非 void 函数必须 return
        const Token* end = findToken(*block, TokenType::RBRACE);
        errors.push_back({end ? end->line : firstLine(*block), ErrorType::g});
    }
    table.leaveScope();
}
void SemanticAnalyzer::analyzeBlock(const AstNode& node, bool createScope) { // 分析语句块（作用域）
    if (createScope) table.enterScope();
    for (const auto& child : node.children) {
        analyzeNode(*child);
    }
    if (createScope) table.leaveScope();
}
void SemanticAnalyzer::analyzeStmt(const AstNode& node) { // 分析语句
    if (findToken(node, TokenType::RETURNTK)) { // 分析 return 语句
        analyzeReturn(node);
        return;
    }
    else if (findToken(node, TokenType::PRINTFTK)) { // 分析 printf 语句
        analyzePrintf(node);
        return;
    }
    else if (findToken(node, TokenType::SWITCHTK)) { // 分析 switch 语句
        analyzeSwitch(node);
        return;
    }
    else if (findToken(node, TokenType::WHILETK)) { // 分析 while 语句
        // 分析终止条件
        const AstNode* condition = findChild(node, NodeType::Cond);
        if (condition) analyzeExp(*condition);
        
        // 分析循环内部
        ++whileDepth;
        for (const auto& child : node.children) {
            if (child->type == NodeType::Stmt) analyzeStmt(*child);
        }
        --whileDepth;
        return;
    }

    // 检查 break 和 continue 的使用
    const Token* jump = findToken(node, TokenType::BREAKTK);
    if (jump && whileDepth == 0 && switches.empty()) { // 仅可在 while 或 switch 内使用 while
        errors.push_back({jump->line, ErrorType::m});
    }
    jump = findToken(node, TokenType::CONTINUETK);
    if (jump && whileDepth == 0) { // 仅可在 while 内使用 continue
        errors.push_back({jump->line, ErrorType::m});
    }

    // 分析赋值语句
    const AstNode* target = findChild(node, NodeType::LVal); // 找左值
    bool assignment = (target && findToken(node, TokenType::ASSIGN)); // 左值+等号→赋值
    if (assignment) {
        ValueType left = analyzeExp(*target);
        auto binding = info.resolvedSymbols.find(target); // 从 info 查找 symbol
        if (binding != info.resolvedSymbols.end() && info.symbols[binding->second].isConst) {
            // 常量不能赋值
            const Token* name = findToken(*target, TokenType::IDENFR);
            if (name) errors.push_back({name->line, ErrorType::h});
        }
        const AstNode* expression = findChild(node, NodeType::Exp); // 分析右侧
        if (expression) {
            ValueType right = analyzeExp(*expression);
            if (left != ValueType::Error && right != ValueType::Error &&
                (!isScalar(left) || left != right)) {
                // 仅可对标量赋值；两侧类型应该一致
                errors.push_back({findToken(node, TokenType::ASSIGN)->line, ErrorType::e});
            }
        }
        return;
    }

    // 分析其他语句（if、块语句、表达式语句）
    for (const auto& child : node.children) {
        analyzeNode(*child);
    }
}
ValueType SemanticAnalyzer::analyzeExp(const AstNode& node) { // 分析表达式
    ValueType result = ValueType::Error;
    switch (node.type) {
        case NodeType::Cond:
            result = analyzeCond(node); // 分析条件表达式
            break;
        case NodeType::LVal: 
            result = analyzeLVal(node); // 分析左值
            break;
        case NodeType::UnaryExp: 
            result = analyzeUnaryExp(node); // 分析一元表达式
            break;
        case NodeType::AddExp:
        case NodeType::MulExp:
        case NodeType::RelExp:
        case NodeType::EqExp:
        case NodeType::LAndExp:
        case NodeType::LOrExp:
            result = analyzeBinaryExp(node); // 分析二元表达式
            break;
        case NodeType::Number:
            result = analyzeNumber(node); // 分析整数/字符常量
            break;
        default:
            // Exp/ConstExp/PrimaryExp 等包装节点直接传递内部表达式的结果
            for (const auto& child : node.children) {
                if (child->type == NodeType::Terminal) continue; // 只找 AST 节点
                result = analyzeExp(*child);
                break;
            }
            break;
    }
    // 所有分支共用出口，包装节点和 Error 结果也记录，避免遗漏某一类表达式。
    info.expTypes[&node] = result;
    return result;
}

void SemanticAnalyzer::analyzeInitializer(const AstNode& node, const Symbol& symbol) { // 分析符号初值
    ValueType expected = elementType(symbol.type); // 目标类型
    const bool array = isArray(symbol.type);

    if (const Token* text = findToken(node, TokenType::STRCON)) { // 处理字符串
        if (expected != ValueType::Char) { // 字符串不能赋值给 int 变量
            errors.push_back({text->line, ErrorType::e});
        }
        else if (!array) { // 仅有单个字符的字符串可赋值给 char 变量
            const string& lexeme = text->lexeme;
            const bool singleByte = (lexeme.size() == 3 || (lexeme.size() == 4 && lexeme[1] == '\\'));
            if (!singleByte) {
                throw runtime_error("[S08] 第 " + to_string(text->line) + " 行：不能把数组赋值给标量");
            }
        }
        return;
    }

    for (const auto& child : node.children) { // 单值/数组初值，逐项检查类型匹配
        if (child->type != NodeType::Exp && child->type != NodeType::ConstExp) continue;
        ValueType actual = analyzeExp(*child);
        checkType(actual, expected, firstLine(*child));
    }

    const bool hasBraces = (findToken(node, TokenType::LBRACE) != nullptr);
    if (!array && hasBraces) {
        throw runtime_error("[S08] 第 " + to_string(firstLine(node)) + " 行：不能把数组赋值给标量");
    }
    if (array && !hasBraces) {
        throw runtime_error("[S09] 第 " + to_string(firstLine(node)) + " 行：数组需要列表或字符串初值");
    }
}

ValueType SemanticAnalyzer::analyzeCond(const AstNode& node) { // 分析条件表达式
    const AstNode* condExp = findChild(node, NodeType::LOrExp);
    if (!condExp) return ValueType::Error;

    ValueType result = analyzeExp(*condExp);
    if (result == ValueType::Error) return result;
    if (!isScalar(result)) { // 条件表达式返回值必须是标量
        errors.push_back({firstLine(node), ErrorType::e});
        return ValueType::Error;
    }

    return ValueType::Int;
}
ValueType SemanticAnalyzer::analyzeLVal(const AstNode& node) { // 分析左值
    const Token* name = findToken(node, TokenType::IDENFR); // 标识符
    const Symbol* symbol = (name ? checkName(*name) : nullptr); // 检查符号是否已定义，是则获取
    const AstNode* index = findChild(node, NodeType::Exp); // 可能存在的下标

    // 分析下标
    ValueType subscript = ValueType::Error;
    if (index) {
        subscript = analyzeExp(*index); // 数组名错误也不漏掉下标中的独立错误
        checkType(subscript, ValueType::Int, firstLine(*index)); // 下标必须是 int 类型
    }

    if (!symbol) return ValueType::Error;
    if (symbol->kind == SymbolKind::Function || (index && !isArray(symbol->type))) {
        // 函数名称不能作为左值；非数组元素不能使用下标
        errors.push_back({name->line, ErrorType::e});
        return ValueType::Error;
    }

    // 数组下标类型出错时也保留数组绑定，赋值检查仍可识别 const 数组。
    info.resolvedSymbols[&node] = symbol->SymbolId;
    if (!index) return symbol->type;
    if (subscript != ValueType::Int) return ValueType::Error;
    return elementType(symbol->type);
}
ValueType SemanticAnalyzer::analyzeUnaryExp(const AstNode& node) { // 分析一元运算
    // 分析函数调用
    if (findToken(node, TokenType::IDENFR)) return analyzeCall(node);

    // 查找单目运算的操作数
    const AstNode* operand = findChild(node, NodeType::UnaryExp);
    if (!operand) { // 没有递归操作数，就说明下一级为基本表达式
        const AstNode* primary = findChild(node, NodeType::PrimaryExp);
        return primary ? analyzeExp(*primary) : ValueType::Error;
    }

    // 分析操作数
    ValueType result = analyzeExp(*operand);
    if (result == ValueType::Error) return result;
    if (!isScalar(result)) { // 操作数必须是标量
        errors.push_back({firstLine(node), ErrorType::e});
        return ValueType::Error;
    }

    // 处理显式类型转换
    if (const AstNode* target = findChild(node, NodeType::BType)) { // 查找类型
        return readType(*target);
    }

    // 处理单目运算符
    const AstNode* op = findChild(node, NodeType::UnaryOp);
    if (op && findToken(*op, TokenType::NOT)) { // 处理逻辑非
        return ValueType::Int; // 逻辑非结果一定是 int
    }
    return result;
}
ValueType SemanticAnalyzer::analyzeBinaryExp(const AstNode& node) {
    // 找左操作数、右操作数、运算符
    const AstNode* leftNode = nullptr;
    const AstNode* rightNode = nullptr;
    const Token* op = nullptr;
    for (const auto& child : node.children) {
        if (child->type == NodeType::Terminal) op = &child->token;
        else if (!leftNode) leftNode = child.get();
        else rightNode = child.get();
    }
    if (!leftNode) return ValueType::Error;

    // 分析两个操作数
    ValueType left = analyzeExp(*leftNode);
    if (!rightNode || !op) return left; // 若只有一个操作数，直接返回
    ValueType right = analyzeExp(*rightNode);
    if (left == ValueType::Error || right == ValueType::Error) return ValueType::Error;

    // 判断运算类型（逻辑运算、比较大小、四则运算）
    bool logical = (node.type == NodeType::LAndExp || node.type == NodeType::LOrExp);
    bool comparison = (node.type == NodeType::RelExp || node.type == NodeType::EqExp);
    if (!isScalar(left) || !isScalar(right) || (!logical && left != right)) {
        // 两个操作数都必须是标量；比大小或四则运算时，两侧类型要求一致
        errors.push_back({op->line, ErrorType::e});
        return ValueType::Error;
    }
    return logical || comparison ? ValueType::Int : left;
}
ValueType SemanticAnalyzer::analyzeNumber(const AstNode& node) { // 分析整数/字符常量
    if (findToken(node, TokenType::INTCON)) return ValueType::Int;
    if (findToken(node, TokenType::CHARCON)) return ValueType::Char;
    return ValueType::Error;
}
ValueType SemanticAnalyzer::analyzeCall(const AstNode& node) { // 分析函数调用
    // 查找名字、查询符号
    const Token* name = findToken(node, TokenType::IDENFR);
    const Symbol* function = name ? checkName(*name) : nullptr;
    if (function) info.resolvedSymbols[&node] = function->SymbolId; // 登记调用的符号 id

    // 分析实参表
    vector<ValueType> arguments; // 实参类型表
    vector<int> lines; // 行号，用于在实参类型不匹配时指出错误位置
    if (const AstNode* params = findChild(node, NodeType::FuncRParams)) {
        for (const auto& child : params->children) {
            if (child->type == NodeType::Exp) {
                arguments.push_back(analyzeExp(*child));
                lines.push_back(firstLine(*child));
            }
        }
    }

    // 函数名错误时，实参也已各自检查，但不再产生由错误函数签名引起的 d/e。
    if (!function) return ValueType::Error;
    if (function->kind != SymbolKind::Function) { // 非函数的标识符不可调用
        errors.push_back({name->line, ErrorType::e});
        return ValueType::Error;
    }
    if (arguments.size() != function->paramType.size()) { // 实参个数不匹配
        errors.push_back({name->line, ErrorType::d});
        return ValueType::Error;
    }

    // 逐个比较实参类型，实参本身失效或类型不匹配则调用失效
    bool valid = true;
    for (size_t i = 0; i < arguments.size(); ++i) {
        if (arguments[i] == ValueType::Error) valid = false;
        else if (arguments[i] != function->paramType[i]) {
            errors.push_back({lines[i], ErrorType::e});
            valid = false;
        }
    }
    return valid ? function->type : ValueType::Error;
}

void SemanticAnalyzer::analyzeReturn(const AstNode& node) { // 分析 return 语句
    const Token* keyword = findToken(node, TokenType::RETURNTK);
    const AstNode* expression = findChild(node, NodeType::Exp);
    ValueType result = ValueType::Error;
    if (expression) result = analyzeExp(*expression);

    // 分析返回类型是否匹配
    if (curFuncReturnType == ValueType::Void) {
        if (expression) errors.push_back({keyword->line, ErrorType::f});
    }
    else if (!expression) errors.push_back({keyword->line, ErrorType::e});
    else checkType(result, curFuncReturnType, firstLine(*expression));
}
void SemanticAnalyzer::analyzePrintf(const AstNode& node) { // 分析 printf 语句
    // 从格式字符串提取期望类型（只看 % 及其后第一个字母）
    vector<ValueType> formats;
    if (const Token* text = findToken(node, TokenType::STRCON)) {
        for (size_t i = 1; i < text->lexeme.size()-1; i++) { // 跳过引号
            if (text->lexeme[i] != '%') continue;
            char format = text->lexeme[++i];
            if (format == 'd') formats.push_back(ValueType::Int);
            else if (format == 'c') formats.push_back(ValueType::Char);
            else if (format == 's') formats.push_back(ValueType::CharArray);
        }
    }

    // 分析每个实参
    vector<ValueType> arguments;
    vector<int> lines;
    for (const auto& child : node.children) {
        if (child->type == NodeType::Exp) {
            arguments.push_back(analyzeExp(*child));
            lines.push_back(firstLine(*child));
        }
    }

    // 参数数量不一致，报错
    if (arguments.size() != formats.size()) {
        errors.push_back({findToken(node, TokenType::PRINTFTK)->line, ErrorType::l});
        return;
    }

    // 逐个分析实参是否类型一致
    for (size_t i = 0; i < arguments.size(); ++i) {
        checkType(arguments[i], formats[i], lines[i]);
    }
}
void SemanticAnalyzer::analyzeSwitch(const AstNode& node) { // 分析 switch 语句
    // 分析控制表达式
    const AstNode* expression = findChild(node, NodeType::Exp);
    ValueType control = expression ? analyzeExp(*expression) : ValueType::Error;
    if (control != ValueType::Error && !isScalar(control)) {
        // 控制表达式必须是标量
        errors.push_back({firstLine(*expression), ErrorType::e});
        control = ValueType::Error;
    }

    // 为当前 switch 建立上下文（使用栈结构，因为 switch 可嵌套）
    switches.push_back({control, {}, false});
    for (const auto& child : node.children) {
        // 分析 case/default 分支
        if (child->type == NodeType::CaseStmt) analyzeCaseStmt(*child);
    }
    switches.pop_back();
}
void SemanticAnalyzer::analyzeCaseStmt(const AstNode& node) { // 分析 case 分支
    // analyzeSwitch 应先入栈；空栈属于内部调用错误，不是源程序的评测错误。
    if (switches.empty()) {
        throw logic_error("[S06] 分析 case/default 时缺少 switch 上下文");
    }

    // 分析 case/default 分支
    if (const Token* keyword = findToken(node, TokenType::CASETK)) {
        // case 值必须是整数/字符常量（Number）
        const AstNode* number = findChild(node, NodeType::Number);
        ValueType label = number ? analyzeExp(*number) : ValueType::Error;

        // 检查类型是否一致
        checkType(label, switches.back().type, number ? firstLine(*number) : keyword->line);
        
        if (label != ValueType::Error &&
            (switches.back().type == ValueType::Error || label == switches.back().type)) {
            TokenType tokenType = (label == ValueType::Int ? TokenType::INTCON : TokenType::CHARCON);
            const Token* literal = findToken(*number, tokenType);
            if (literal) {
                auto value = readCaseValue(*literal); // 读取值
                if (value && !switches.back().caseValues.insert(*value).second) { // 判断重复
                    errors.push_back({keyword->line, ErrorType::n});
                }
            }
        }
    }
    else if (const Token* keyword = findToken(node, TokenType::DEFAULTTK)) {
        if (switches.back().hasDefault) { // default 不能重复
            errors.push_back({keyword->line, ErrorType::n});
        }
        switches.back().hasDefault = true;
    }

    // 分析分支内容
    for (const auto& child : node.children) {
        if (child->type == NodeType::Stmt) analyzeStmt(*child);
    }
}

optional<int> SemanticAnalyzer::readCaseValue(const Token& token) { // 读取 case 值
    const string& text = token.lexeme;
    if (token.type == TokenType::INTCON) { // 读取整数
        int value;
        const char* end = text.data() + text.size(); // 字符串结束位置
        auto result = from_chars(text.data(), end, value);
        if (result.ec == errc{} && result.ptr == end) return value;
        return nullopt;
    }

    if (text.size() < 3) return nullopt;
    if (text[1] != '\\' || text.size() < 4) return static_cast<unsigned char>(text[1]);
    switch (text[2]) {
        case 'n': return '\n';
        case 't': return '\t';
        case 'r': return '\r';
        case '0': return 0;
        default: return static_cast<unsigned char>(text[2]); // 包括 \\ 和 \'
    }
}

bool SemanticAnalyzer::endsWithReturn(const AstNode& block) const { // 检查函数是否 return
    // 找最后一个 BlockItem
    const AstNode* last = nullptr;
    for (const auto& child : block.children) {
        if (child->type == NodeType::BlockItem) last = child.get();
    }

    // 检查最后一个 BlockItem 是不是语句，是则再判断是不是直接的 return 语句（不能包含在 {} 中）
    const AstNode* statement = last ? findChild(*last, NodeType::Stmt) : nullptr;
    return statement && findToken(*statement, TokenType::RETURNTK);
}

/*************************** 工具函数 ***************************/
const AstNode* SemanticAnalyzer::findChild(const AstNode& node, NodeType type) const { // 查找直接的非终结符子节点
    for (const auto& child : node.children) {
        if (child->type == type) return child.get(); // 返回该指针，不转移所有权
    }
    return nullptr;
}
const Token* SemanticAnalyzer::findToken(const AstNode& node, TokenType type) const { // 查找直接的终结符子节点
    for (const auto& child : node.children) {
        if (child->type == NodeType::Terminal && child->token.type == type) return &child->token;
    }
    return nullptr;
}
const Symbol* SemanticAnalyzer::findSymbol(const string& name) const { // 查找符号或库函数
    const Symbol* symbol = table.find(name);
    if (symbol) return symbol; // 能在符号表里找到符号就返回，否则到库函数找

    auto it = builtins.find(name);
    if (it == builtins.end()) return nullptr;
    return &it->second;
}

ValueType SemanticAnalyzer::readType(const AstNode& node) const { // 把 int/char/void 转换为语义类型
    if (findToken(node, TokenType::INTTK)) return ValueType::Int;
    if (findToken(node, TokenType::CHARTK)) return ValueType::Char;
    if (findToken(node, TokenType::VOIDTK)) return ValueType::Void;
    throw invalid_argument("[S04] 类型节点缺少类型关键字");
}
Symbol SemanticAnalyzer::makeSymbol(const AstNode& node, ValueType type, SymbolKind kind) const { // 创建并返回符号
    const Token* name = findToken(node, TokenType::IDENFR);
    if (!name) throw invalid_argument("[S05] 符号节点缺少标识符");

    Symbol symbol;
    symbol.name = name->lexeme;
    symbol.line = name->line;
    symbol.kind = kind;
    symbol.type = type;
    if (findToken(node, TokenType::LBRACK)) {
        symbol.type = type == ValueType::Int ? ValueType::IntArray : ValueType::CharArray;
    }
    return symbol;
}
void SemanticAnalyzer::insertSymbol(Symbol symbol, const AstNode& declaration) { // 插入符号并记录声明绑定
    symbol.SymbolId = int(info.symbols.size()); // 设置 id
    symbol.scopeId = table.getCurScopeId();
    int line = symbol.line;
    if (table.insert(symbol)) { // 若 symbol 加入成功，加入 info
        info.declSymbols[&declaration] = symbol.SymbolId;
        info.symbols.push_back(move(symbol));
        return;
    }
    errors.push_back({line, ErrorType::b});
}
const Symbol* SemanticAnalyzer::checkName(const Token& token) { // 检查符号是否已定义，是则返回该符号
    const Symbol* symbol = findSymbol(token.lexeme);
    if (!symbol) errors.push_back({token.line, ErrorType::c});
    return symbol;
}

int SemanticAnalyzer::firstLine(const AstNode& node) const { // 找到该子树的起始行号
    if (node.type == NodeType::Terminal) return node.token.line;
    for (const auto& child : node.children) {
        int line = firstLine(*child);
        if (line > 0) return line;
    }
    return 0;
}
void SemanticAnalyzer::checkType(ValueType actual, ValueType expected, int line) { // 检查类型是否匹配
    // 若两个类型都不是 Error 类型，且不匹配，就记录错误
    if (actual != ValueType::Error && expected != ValueType::Error && actual != expected) {
        errors.push_back({line, ErrorType::e});
    }
}
bool SemanticAnalyzer::isScalar(ValueType type) { // 判断是不是 int/char（标量）类型
    return (type == ValueType::Int || type == ValueType::Char);
}
bool SemanticAnalyzer::isArray(ValueType type) { // 判断是不是 数组 类型
    return (type == ValueType::IntArray || type == ValueType::CharArray);
}
ValueType SemanticAnalyzer::elementType(ValueType type) { // 获取数组元素的类型（标量返回自身类型）
    if (type == ValueType::IntArray) return ValueType::Int;
    if (type == ValueType::CharArray) return ValueType::Char;
    return type;
}
