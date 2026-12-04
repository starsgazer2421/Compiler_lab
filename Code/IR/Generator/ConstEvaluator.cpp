#include "IR/Generator/ConstEvaluator.h"
#include "IR/Generator/IRAst.h"

#include <charconv>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace ir {
namespace {

constexpr int minInt = std::numeric_limits<std::int32_t>::min();
constexpr int maxInt = std::numeric_limits<std::int32_t>::max();

[[noreturn]] void fail(int line, const char* code, const std::string& reason) {
    throw std::runtime_error(std::string(code) + " 第 " + std::to_string(line) + " 行：" + reason);
}

int checkedInt(long long value, const AstNode& node) { // 检查整数是否在 int 范围内，输入 node 只是为了抛出错误行号
    if (value < minInt || value > maxInt) fail(firstLine(node), "[IR01]", "编译期求值超出 Int 范围");
    return static_cast<int>(value);
}

int wrapChar(long long value) { // 对整数取低八位（对应 char 值）
    return static_cast<unsigned long long>(value) & 255u;
}

} // namespace

long long ConstEvaluator::readInteger(const Token& token) { // 读取整数
    // 用 from_chars 将 字符串转换为整数
    long long value = 0;
    const char* end = token.lexeme.data() + token.lexeme.size(); // 字符串末尾
    const auto result = std::from_chars(token.lexeme.data(), end, value);

    // 保留 INT_MIN 的正数幅值，在外层处理负号。
    if (result.ec != std::errc{} || result.ptr != end || value < 0 || value > maxInt + 1LL) {
        fail(token.line, "[IR02]", "整数字面量超出支持范围");
    }
    return value;
}

std::vector<int> ConstEvaluator::decodeLiteral(const Token& token) { // 解码字符串
    const auto& text = token.lexeme;
    std::vector<int> bytes;
    for (std::size_t i = 1; i + 1 < text.size(); ++i) {
        unsigned char byte = text[i];
        if (byte == '\\' && i + 2 < text.size()) {
            byte = text[++i];
            switch (byte) {
                case 'n': byte = '\n'; break;
                case 't': byte = '\t'; break;
                case 'r': byte = '\r'; break;
                case '0': byte = 0; break;
                default: break; // 包括 \\、\' 和 \"
            }
        }
        bytes.push_back(byte);
    }
    return bytes;
}

int ConstEvaluator::evaluate(const AstNode& node) const { // 外部求值入口，把 eval 结果转换为 int 类型
    return checkedInt(eval(node), node);
}

void ConstEvaluator::remember(int symbolId, const std::vector<int>& values) { // 记录已求出的常量值
    constValues.emplace(symbolId, values);
}

long long ConstEvaluator::eval(const AstNode& node) const { // 求值主体
    switch (node.type) {
        case NodeType::Number: { // 整数/字符常量
            const Token& token = node.children.front()->token;
            if (token.type == TokenType::INTCON) return readInteger(token); // 读取整数
            const auto bytes = decodeLiteral(token); // 读取字符
            if (bytes.size() == 1) return bytes.front();
            fail(token.line, "[IR03]", "字符字面量需要恰好一个字节");
        }
        case NodeType::LVal: { // （等号右边的）左值
            // 获取该量的初值
            int id = info.resolvedSymbols.at(&node);
            auto entry = constValues.find(id); // 查找初值（初值以数组形式保存）
            if (entry == constValues.end()) {
                fail(firstLine(node), "[IR04]", "常量求值需要已初始化的常量 " + info.symbols.at(id).name);
            }

            // 数组先计算下标，标量下标即为 0
            const AstNode* index = findChild(node, NodeType::Exp); // 找下标
            ValueType type = info.symbols.at(id).type;
            if (!index && (type == ValueType::IntArray || type == ValueType::CharArray)) {
                fail(firstLine(node), "[IR05]", "常量数组需要元素下标");
            }
            int offset = index ? evaluate(*index) : 0;
            if (offset < 0 || static_cast<std::size_t>(offset) >= entry->second.size()) {
                fail(firstLine(node), "[IR06]", "编译期常量数组下标越界");
            }
            return entry->second[offset];
        }
        case NodeType::UnaryExp: { // 一元运算
            if (findToken(node, TokenType::IDENFR)) { // 忽略函数调用
                fail(firstLine(node), "[IR07]", "常量求值遇到函数调用");
            }

            // 若无递归一元表达式，则为基本表达式；若有则先求内部值，再处理一元运算
            const auto* operand = findChild(node, NodeType::UnaryExp);
            if (!operand) return eval(*node.children.front());
            long long value = eval(*operand);

            // 类型转换
            ValueType type = info.expTypes.at(&node);
            if (findChild(node, NodeType::BType)) {
                int source = checkedInt(value, node);
                return (type == ValueType::Char ? wrapChar(source) : source);
            }

            // 单目运算
            const auto& op = findChild(node, NodeType::UnaryOp)->children.front()->token;
            if (op.type == TokenType::MINU) { // 取负
                return type == ValueType::Char ? wrapChar(-value) : checkedInt(-value, node);
            }
            if (op.type == TokenType::NOT) { // 逻辑非
                return checkedInt(value, node) == 0;
            }
            return checkedInt(value, node); // 取正
        }
        case NodeType::AddExp:
        case NodeType::MulExp: { // 四则运算
            if (node.children.size() == 1) return eval(*node.children.front());
            long long left = evaluate(*node.children[0]);
            long long right = evaluate(*node.children[2]);
            const auto& op = node.children[1]->token;
            long long value = 0;
            switch (op.type) {
                case TokenType::PLUS: value = left + right; break;
                case TokenType::MINU: value = left - right; break;
                case TokenType::MULT: value = left * right; break;
                case TokenType::DIV:
                case TokenType::MOD:
                    if (right == 0) fail(op.line, "[IR08]", "编译期求值的除数为零");
                    value = op.type == TokenType::DIV ? left / right : left % right;
                    break;
                default: fail(op.line, "[IR09]", "不支持的常量运算");
            }
            return info.expTypes.at(&node) == ValueType::Char ? wrapChar(value) : checkedInt(value, node);
        }
        case NodeType::Exp:
        case NodeType::ConstExp:
        case NodeType::PrimaryExp: // 包装节点递归 eval
            for (const auto& child : node.children) {
                if (child->type != NodeType::Terminal) return eval(*child);
            }
            break;
        default: break;
    }
    fail(firstLine(node), "[IR10]", "无法求值的常量表达式");
}

} // namespace ir
