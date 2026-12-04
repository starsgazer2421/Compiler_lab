#include "IR/Generator/IRGenerator.h"
#include "IR/Generator/ConstEvaluator.h"
#include "IR/Generator/IRAst.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ir {
namespace {

std::string errorMessage(int line, const char* code, const std::string& reason) {
    return std::string(code) + " 第 " + std::to_string(line) + " 行：" + reason;
}

[[noreturn]] void fail(const AstNode& node, const char* code, const std::string& reason) { // IRGen 报错窗口
    throw std::runtime_error(errorMessage(firstLine(node), code, reason));
}

Type toIRType(ValueType type, const AstNode& node) { // 把 ValueType 转换为 IR 的 Type
    switch (type) {
        case ValueType::Int: return Type::Int;
        case ValueType::Char: return Type::Char;
        case ValueType::IntArray: return Type::IntAddr;
        case ValueType::CharArray: return Type::CharAddr;
        case ValueType::Void: return Type::Void;
        case ValueType::Error: break;
    }
    throw std::logic_error(errorMessage(firstLine(node), "[IR18]", "代码生成需要有效的语义类型"));
}
Type addressType(Type elementType) { // 根据值类型获取对应地址类型
    return elementType == Type::Char ? Type::CharAddr : Type::IntAddr;
}
Op binaryOp(const Token& token) { // 根据 token 内容获取 Op 类型（二元）
    switch (token.type) {
        case TokenType::PLUS: return Op::Add;
        case TokenType::MINU: return Op::Sub;
        case TokenType::MULT: return Op::Mul;
        case TokenType::DIV: return Op::Div;
        case TokenType::MOD: return Op::Mod;
        case TokenType::EQL: return Op::Eq;
        case TokenType::NEQ: return Op::Ne;
        case TokenType::LSS: return Op::Lt;
        case TokenType::LEQ: return Op::Le;
        case TokenType::GRE: return Op::Gt;
        case TokenType::GEQ: return Op::Ge;
        default:
            throw std::logic_error(errorMessage(token.line, "[IR19]", "未知的二元运算符：" + token.lexeme));
    }
}

const Token* integerLiteral(const AstNode& node) { // 判断一棵表达式子树去掉括号和语法包装后，是否只剩一个整数字面量
    switch (node.type) {
        case NodeType::Number: // 常量节点：找整数常量子节点
            return findToken(node, TokenType::INTCON);
        case NodeType::PrimaryExp: // 基本表达式：去除括号
            if (const auto* exp = findChild(node, NodeType::Exp)) return integerLiteral(*exp);
            break;
        case NodeType::Exp:
        case NodeType::AddExp:
        case NodeType::MulExp:
        case NodeType::UnaryExp: 
            break;
        default: 
            return nullptr;
    }

    if (node.children.size() == 1) { // 检查是否为包装节点
        return integerLiteral(*node.children.front());
    }
    return nullptr;
}

class Generator {
public:
    explicit Generator(const SemanticInfo& info) : info(info), evaluator(info) {}

    // 分析整个 AST，并基于 info 生成 IR module（内部入口）
    Module generate(const AstNode& root) {
        for (const auto& child : root.children) {
            // 全局包括 声明 和 函数
            if (child->type == NodeType::Decl) genDecl(*child);
            else if (child->type == NodeType::FuncDef || child->type == NodeType::MainFuncDefDef) {
                genFunction(*child);
            }
        }
        return std::move(module);
    }

private:
    const SemanticInfo& info; // 语义分析结果 info
    ConstEvaluator evaluator; // 编译期求值器（非 local 对象、const 对象）
    Module module; // IR 结果
    Function* curFunction = nullptr; // 当前生成的函数
    int nextTemp = 0; // 下一个临时值编号（每进入一个函数就从 0 开始）
    int nextLabel = 0; // 下一个跳转标签的编号（每进入一个函数就从 0 开始）
    std::vector<Operand> breakTargets; // 最近的 while 或 switch 出口
    std::vector<Operand> continueTargets; // 最近的 while 条件入口

    void emit(Op op, Operand arg1 = {}, Operand arg2 = {}, Operand result = {}) { // 记录一条四元式
        curFunction->instructions.push_back({op, arg1, arg2, result});
    }
    Operand emitResult(Op op, Type type, Operand arg1 = {}, Operand arg2 = {}) { // 记录一条会产生新值的四元式，并返回新值 operand
        Operand result = Operand::temp(nextTemp++, type);
        emit(op, arg1, arg2, result);
        return result;
    }
    void emitPrintText(std::string& text) { // 记录一条打印字符串的四元式
        if (text.empty()) return;
        const int id = static_cast<int>(module.strings.size());
        module.strings.push_back(std::move(text)); // 把该字符串加入 IR 字符串池
        text.clear();
        emit(Op::PrintString, Operand::string(id));
    }

    const Symbol& declared(const AstNode& node) const { // 查询节点声明对应的符号
        return info.symbols.at(info.declSymbols.at(&node));
    }
    const Symbol& resolved(const AstNode& node) const { // 查询节点使用用到的符号
        return info.symbols.at(info.resolvedSymbols.at(&node));
    }

    void addObject(Object object) { // 记录一个建立好的对象
        if (object.storage == Storage::Local) { // 局部对象归属对应函数
            curFunction->locals.push_back(std::move(object));
        }
        else module.staticObjects.push_back(std::move(object)); // 否则由 IR 直接记录
    }

    void genDecl(const AstNode& decl) { // 处理一整条声明
        const AstNode& group = *decl.children.front(); // 从 Decl 到 VarDecl/ConstDecl
        for (const auto& child : group.children) {
            if (child->type == NodeType::ConstDef || child->type == NodeType::VarDef) {
                genDefinition(*child); // 处理单个声明
            }
        }
    }
    void genDefinition(const AstNode& node) { // 处理单个声明
        const Symbol& symbol = declared(node);

        // 建立对象
        Type type = (symbol.type == ValueType::Char || symbol.type == ValueType::CharArray
                    ? Type::Char : Type::Int); // 元素类型
        Storage storage = (!curFunction ? Storage::Global : (symbol.isStatic 
                    ? Storage::StaticLocal : Storage::Local)); // 存储级别
        Object object{symbol.SymbolId, symbol.name, type, storage, {}, {}};
        if (const auto* length = findChild(node, NodeType::ConstExp)) { // 根据定义求数组长度
            object.arrayLength = evaluator.evaluate(*length);
            if (*object.arrayLength <= 0) fail(*length, "[IR11]", "数组长度必须为正数");
        }

        // 判断是否有初值
        const auto* initVal = findChild(node, NodeType::ConstInitVal);
        if (!initVal) initVal = findChild(node, NodeType::InitVal);
        if (!initVal) { // 没找到初值，就先暂时记录，结束操作
            addObject(std::move(object));
            return;
        }

        // 查找并处理初值
        const auto* str = findToken(*initVal, TokenType::STRCON);
        const std::size_t count = object.arrayLength.value_or(1); // 对象的元素数量
        const bool needsConstEval = (storage != Storage::Local) || symbol.isConst; // 是否编译期求值
        std::vector<int> values; // 记录已确定的初值
        std::vector<const AstNode*> expressions; // 记录未求初值的表达式
        if (str) { // 处理字符串的初值
            values = ConstEvaluator::decodeLiteral(*str);
        } 
        else { // 处理单值/数组初值
            for (const auto& child : initVal->children) { // 先记录表达式
                if (child->type == NodeType::Exp || child->type == NodeType::ConstExp) {
                    expressions.push_back(child.get());
                }
            }
            if (needsConstEval) { // 只计算编译器确定的初值
                const std::size_t used = std::min(expressions.size(), count);
                for (std::size_t i = 0; i < used; ++i) {
                    values.push_back(evaluator.evaluate(*expressions[i]));
                }
            }
        }
        if (object.arrayLength) { // 对象是数组时，确定实际长度，截断或补零
            if (str || needsConstEval) values.resize(count, 0);
            else expressions.resize(count, nullptr); // 空位置在生成 Store 时写入 0
        }
        if (needsConstEval) { // 若编译时已求出初值，记录下来供运行时使用
            if (symbol.isConst) { // 按符号 ID 缓存初值，供后续常量表达式引用
                evaluator.remember(symbol.SymbolId, values);
            }
            if (storage != Storage::Local) { // 将全局和 static 局部对象的初值存入对象记录，然后结束处理
                object.initVals = std::move(values);
                addObject(std::move(object));
                return;
            }
        }

        // 生成四元式
        Operand base = objectAddress(symbol, node); // 获取对象地址
        for (std::size_t i = 0; i < count; ++i) {
            Operand value; // 初值结果

            // 计算初值，（在内部函数）记录对应四元式
            if (!values.empty()) value = Operand::immediate(values[i], type); // 编译时求值、字符串赋值
            else if (expressions[i]) value = genExp(*expressions[i]); // 运行时求值
            else value = Operand::immediate(0, type); // 数组补零
            
            // 保存初值
            Operand address = base;
            if (object.arrayLength) { // 对于数组，先用一个四元式计算地址偏移
                address = emitResult(Op::IndexAddr, base.type, base, Operand::immediate(static_cast<int>(i)));
            }
            emit(Op::Store, address, value); // 生成 store 四元式
        }

        // 记录该声明对象
        addObject(std::move(object));
    }
    void genFunction(const AstNode& node) { // 处理一个函数
        // 将当前函数记录到 IR，
        const Symbol& symbol = declared(node);
        module.functions.push_back({symbol.SymbolId, symbol.name, toIRType(symbol.type, node), {}, {}, {}});
        curFunction = &module.functions.back(); // 确定当前分析的函数
        nextTemp = 0; // 重置临时值编号
        nextLabel = 0; // 重置标签编号
        
        // 登记形参
        if (const auto* params = findChild(node, NodeType::FuncFParams)) {
            for (const auto& child : params->children) {
                if (child->type == NodeType::FuncFParam) {
                    const auto& param = declared(*child);
                    curFunction->parameters.push_back({param.SymbolId, param.name, toIRType(param.type, *child)});
                }
            }
        }

        // 处理函数体
        genBlock(*findChild(node, NodeType::Block));
        if (curFunction->returnType == Type::Void &&
            (curFunction->instructions.empty() || curFunction->instructions.back().op != Op::Return)) {
            // 若 void 函数没写 return 语句，就补一条 
            emit(Op::Return);
        }
        curFunction = nullptr;
    }
    void genBlock(const AstNode& node) { // 处理一个语句块
        for (const auto& item : node.children) { // 逐句处理
            if (item->type != NodeType::BlockItem) continue;
            const auto& child = *item->children.front();
            if (child.type == NodeType::Decl) genDecl(child); // 处理声明
            else genStmt(child); // 处理语句
        }
    }
    void genStmt(const AstNode& node) { // 处理一个语句
        if (const auto* block = findChild(node, NodeType::Block)) { // 语句块
            genBlock(*block);
        }
        else if (findToken(node, TokenType::RETURNTK)) { // return 语句
            const auto* value = findChild(node, NodeType::Exp); // 找返回值
            emit(Op::Return, value ? genExp(*value) : Operand{});
        }
        else if (findToken(node, TokenType::WHILETK)) { // while 语句
            /********************************************************
            test:
                判断，成立跳到 body，否则跳到 end
            body:
                [Block]
                Jump test
            end:
            ********************************************************/
            Operand test = Operand::label(nextLabel++);
            Operand body = Operand::label(nextLabel++);
            Operand end = Operand::label(nextLabel++);
            emit(Op::Label, {}, {}, test);
            genCond(*findChild(node, NodeType::Cond), body, end);
            emit(Op::Label, {}, {}, body);
            breakTargets.push_back(end);
            continueTargets.push_back(test);
            genStmt(*findChild(node, NodeType::Stmt));
            continueTargets.pop_back();
            breakTargets.pop_back();
            emit(Op::Jump, {}, {}, test);
            emit(Op::Label, {}, {}, end);
        }
        else if (findToken(node, TokenType::IFTK)) { // if-else 语句
            /*******************************************************
                判断条件，成立跳到 yes，否则跳到 no
            yes:
                [Block]
            no:
                [Block]
            end:
            *******************************************************/
            Operand yes = Operand::label(nextLabel++);
            Operand no = Operand::label(nextLabel++);
            genCond(*findChild(node, NodeType::Cond), yes, no);
            emit(Op::Label, {}, {}, yes);
            genStmt(*findChild(node, NodeType::Stmt));
            if (findToken(node, TokenType::ELSETK)) {
                Operand end = Operand::label(nextLabel++);
                emit(Op::Jump, {}, {}, end);
                emit(Op::Label, {}, {}, no);
                genStmt(*node.children.back());
                emit(Op::Label, {}, {}, end);
            }
            else emit(Op::Label, {}, {}, no);
        }
        else if (findToken(node, TokenType::SWITCHTK)) { // switch 语句
            genSwitch(node);
        }
        else if (bool isBreak = findToken(node, TokenType::BREAKTK) != nullptr;
                 isBreak || findToken(node, TokenType::CONTINUETK)) { // brk/contn 语句
            const auto& targets = isBreak ? breakTargets : continueTargets;
            if (targets.empty()) {
                fail(node, "[IR14]", "跳转缺少对应的 while 或 switch 上下文");
            }
            emit(Op::Jump, {}, {}, targets.back());
        }
        else if (findToken(node, TokenType::PRINTFTK)) { // printf 语句
            genPrintf(node);
        }
        else if (const auto* exp = findChild(node, NodeType::Exp)) { // 赋值语句/函数调用
            if (const auto* target = findChild(node, NodeType::LVal)) {
                Operand address = objectAddress(resolved(*target), *target); // 获取左值的地址
                emit(Op::Store, address, genExp(*exp));
            }
            else genExp(*exp);
        }
    }
    void genPrintf(const AstNode& node) {
        const auto* format = findToken(node, TokenType::STRCON);
        if (!format) fail(node, "[IR20]", "printf 缺少格式字符串");

        // 保留所有实参的求值结果
        std::vector<Operand> args;
        for (const auto& child : node.children) {
            if (child->type == NodeType::Exp) args.push_back(genExp(*child));
        }

        // 输出内容
        const auto bytes = ConstEvaluator::decodeLiteral(*format); // 要输出的内容
        std::string text;
        std::size_t argIndex = 0;
        for (std::size_t i = 0; i < bytes.size(); i++) {
            if (bytes[i] != '%' || i + 1 == bytes.size()) { // 收集普通字符
                text.push_back(static_cast<char>(bytes[i]));
                continue;
            }
            Op op;
            switch (bytes[++i]) {
                case 'd': op = Op::PrintInt; break;
                case 'c': op = Op::PrintChar; break;
                case 's': op = Op::PrintString; break;
                default:
                    text.push_back('%');
                    text.push_back(static_cast<char>(bytes[i]));
                    continue;
            }
            if (argIndex == args.size()) {
                fail(node, "[IR21]", "printf 格式符与实参数量不一致");
            }
            emitPrintText(text); // 输出占位符之前的内容
            emit(op, args[argIndex++]); // 输出占位符对应的内容
        }
        if (argIndex != args.size()) {
            fail(node, "[IR21]", "printf 格式符与实参数量不一致");
        }
        emitPrintText(text); // 输出占位符之后的内容
    }
    void genSwitch(const AstNode& node) { // 处理 switch 语句
        const Operand control = genExp(*findChild(node, NodeType::Exp)); // 控制变量
        const Operand end = Operand::label(nextLabel++);
        Operand fallback = end;
        std::vector<std::pair<const AstNode*, Operand>> cases; // 分支值

        // 先给分支值的比较生成四元式
        for (const auto& child : node.children) {
            if (child->type != NodeType::CaseStmt) continue;
            const Operand label = Operand::label(nextLabel++); // 建立标签
            cases.emplace_back(child.get(), label); // 保存该分支值
            if (const auto* number = findChild(*child, NodeType::Number)) { // 有分支值
                const Operand equal = emitResult(Op::Eq, Type::Int, control, genExp(*number));
                emit(Op::Branch, equal, {}, label);
            } 
            else fallback = label; // default 分支
        }
        emit(Op::Jump, {}, {}, fallback);

        // 再按源码顺序处理分支体，未跳出的分支会顺序执行到下一个标签。
        breakTargets.push_back(end);
        for (const auto& [branch, label] : cases) {
            emit(Op::Label, {}, {}, label); // 放置标签
            for (const auto& stmt : branch->children) {
                if (stmt->type == NodeType::Stmt) genStmt(*stmt);
            }
        }
        breakTargets.pop_back();
        emit(Op::Label, {}, {}, end);
    }
    void genCond(const AstNode& node, Operand yes, Operand no) { // 处理条件表达式
        if (node.children.size() == 1 && node.children.front()->type != NodeType::Terminal) {
            // 只有一个孩子的包装节点，递归判断
            genCond(*node.children.front(), yes, no);
        }
        else if (node.type == NodeType::LOrExp || node.type == NodeType::LAndExp) {
            // 多个条件表达式（与/或），遵守逻辑短路原则，只在需要时执行右侧判断
            Operand next = Operand::label(nextLabel++);
            
            if (node.type == NodeType::LOrExp) genCond(*node.children[0], yes, next);
            else genCond(*node.children[0], next, no);
            
            emit(Op::Label, {}, {}, next); // 放置 next 标签
            genCond(*node.children[2], yes, no);
        }
        else if (const auto* paren = node.type == NodeType::PrimaryExp ? findChild(node, NodeType::Exp) : nullptr) {
            // 括号，递归判断
            genCond(*paren, yes, no);
        }
        else if (const auto* op = findChild(node, NodeType::UnaryOp); op && findToken(*op, TokenType::NOT)) {
            // 逻辑非，递归判断
            genCond(*findChild(node, NodeType::UnaryExp), no, yes);
        }
        else { // 单个条件表达式，直接处理表达式
            emit(Op::Branch, genExp(node), {}, yes);
            emit(Op::Jump, {}, {}, no);
        }
    }
    Operand genExp(const AstNode& node) { // 处理单个表达式
        Type type = toIRType(info.expTypes.at(&node), node);
        switch (node.type) {
            case NodeType::Number: // 整数/字符常量
                return Operand::immediate(evaluator.evaluate(node), type);
            case NodeType::LVal: { // 左值
                Operand address = objectAddress(resolved(node), node);
                if (type == Type::IntAddr || type == Type::CharAddr) return address;
                return emitResult(Op::Load, type, address);
            }
            case NodeType::UnaryExp: { // 一元表达式
                // 函数调用
                if (findToken(node, TokenType::IDENFR)) { 
                    return genCall(node);
                }

                // 若无递归一元表达式，则为基本表达式
                const auto* operand = findChild(node, NodeType::UnaryExp);
                if (!operand) return genExp(*node.children.front());

                // 类型转换
                if (findChild(node, NodeType::BType)) {
                    return emitResult(type == Type::Char ? Op::ToChar : Op::ToInt, type, genExp(*operand));
                }

                // 处理单目运算
                TokenType op = findChild(node, NodeType::UnaryOp)->children.front()->token.type;
                if (op == TokenType::MINU) { // 取负
                    if (const auto* literal = integerLiteral(*operand)) {
                        constexpr int min = std::numeric_limits<std::int32_t>::min();
                        if (ConstEvaluator::readInteger(*literal) == -static_cast<long long>(min)) {
                            return Operand::immediate(min);
                        }
                    }
                    return emitResult(Op::Neg, type, genExp(*operand));
                }
                if (op == TokenType::NOT) { // 逻辑非
                    return emitResult(Op::Not, type, genExp(*operand));
                }
                return genExp(*operand); // 取正
            }
            case NodeType::AddExp:
            case NodeType::MulExp:
            case NodeType::RelExp:
            case NodeType::EqExp:
                if (node.children.size() == 3) { // 二元运算
                    Operand left = genExp(*node.children[0]);
                    Operand right = genExp(*node.children[2]);
                    return emitResult(binaryOp(node.children[1]->token), type, left, right);
                }
                return genExp(*node.children.front());
            default: // 包装节点
                for (const auto& child : node.children) {
                    if (child->type != NodeType::Terminal) return genExp(*child);
                }
        }
        fail(node, "[IR16]", "不支持的运行时初值表达式");
    }
    Operand genCall(const AstNode& node) { // 处理函数调用
        // 处理实参
        const Symbol& target = resolved(node); // 函数对应符号
        std::vector<Operand> args; // 实参表
        if (const auto* params = findChild(node, NodeType::FuncRParams)) {
            for (const auto& param : params->children) {
                if (param->type == NodeType::Exp) { // 逐个分析实参
                    args.push_back(genExp(*param));
                }
            }
        }

        // 预置库函数的 scopeId 为 0。直接映射到已有 I/O 操作码。
        if (target.scopeId == 0) { // 库函数
            if (target.name == "get_int") return emitResult(Op::ReadInt, Type::Int);
            else if (target.name == "get_char") return emitResult(Op::ReadChar, Type::Char);
            else if (target.name == "get_string") emit(Op::ReadString, args.at(0), args.at(1));
            else if (target.name == "put_int") emit(Op::PrintInt, args.at(0));
            else if (target.name == "put_char") emit(Op::PrintChar, args.at(0));
            else if (target.name == "put_string") emit(Op::PrintString, args.at(0));
            else fail(node, "[IR17]", "未知的库函数 " + target.name);
            return {};
        }
        for (Operand arg : args) emit(Op::Arg, arg);
        Operand callee = Operand::symbol(target.SymbolId); // 函数名称
        Operand count = Operand::immediate(static_cast<int>(args.size())); // 实参数量
        if (target.type != ValueType::Void) { // 非 void 函数
            return emitResult(Op::Call, toIRType(target.type, node), callee, count);
        }
        else emit(Op::Call, callee, count); // void 函数
        return {};
    }

    Operand objectAddress(const Symbol& symbol, const AstNode& node) {
        Type type = toIRType(symbol.type, node);
        const bool array = (type == Type::IntAddr || type == Type::CharAddr);
        Operand base;
        if (array && symbol.kind == SymbolKind::Parameter) { // 数组形参，直接用传进来的地址
            base = Operand::symbol(symbol.SymbolId, type);
        }
        else { // 否则要取地址
            Type addr = array ? type : addressType(type);
            base = emitResult(Op::Addr, addr, Operand::symbol(symbol.SymbolId, addr));
        }

        // 根据基址返回地址
        const auto* index = (node.type == NodeType::LVal ? findChild(node, NodeType::Exp) : nullptr);
        if (index) { // 若为数组元素（左值+下标），计算偏移
            return emitResult(Op::IndexAddr, base.type, base, genExp(*index));
        }
        return base;
    }
};

} // namespace

Module IRGenerator::generate(const AstNode& root, const SemanticInfo& info) const {
    return Generator(info).generate(root);
}

} // namespace ir
