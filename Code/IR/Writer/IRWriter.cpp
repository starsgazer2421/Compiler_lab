#include "IR/Writer/IRWriter.h"

#include <fstream>
#include <ostream>
#include <unordered_map>

namespace {

using namespace ir;

std::string typeName(Type type) { // 转换 value 类型
    switch (type) {
        case Type::Int: return "int";
        case Type::Char: return "char";
        case Type::IntAddr: return "int*";
        case Type::CharAddr: return "char*";
        case Type::Void: return "void";
    }
    return "?";
}

std::string symbolName(const std::string& name, int id) { // 拼接名字和编号
    return name + '#' + std::to_string(id);
}

std::string operandText(const Operand& operand, const std::unordered_map<int, std::string>& names) { // 生成操作数名字
    const std::string number = std::to_string(operand.value);
    switch (operand.kind) {
        case OperandKind::None: return "_";
        case OperandKind::Immediate: return number;
        case OperandKind::Symbol: {
            auto name = names.find(operand.value);
            return name == names.end() ? "s#" + number : symbolName(name->second, operand.value);
        }
        case OperandKind::Temporary: return "t" + number;
        case OperandKind::Label: return "L" + number;
        case OperandKind::String: return "str" + number;
    }
    return "?";
}

void writeInstruction(std::ostream& out, const Quad& quad, const std::unordered_map<int, std::string>& names) { // 输出四元数
    auto a = operandText(quad.arg1, names);
    if (quad.byteOffset) a += "[" + std::to_string(quad.byteOffset) + "B]";
    const auto b = operandText(quad.arg2, names);
    const auto r = operandText(quad.result, names);
    if (quad.op == Op::Label) {
        out << r << ":\n";
        return;
    }
    out << "  ";
    switch (quad.op) {
        case Op::Copy: out << r << " = " << a; break;
        case Op::Add: out << r << " = " << a << " + " << b; break;
        case Op::Sub: out << r << " = " << a << " - " << b; break;
        case Op::Mul: out << r << " = " << a << " * " << b; break;
        case Op::Div: out << r << " = " << a << " / " << b; break;
        case Op::Mod: out << r << " = " << a << " % " << b; break;
        case Op::Neg: out << r << " = -" << a; break;
        case Op::Not: out << r << " = !" << a; break;
        case Op::ToInt: out << r << " = (int) " << a; break;
        case Op::ToChar: out << r << " = (char) " << a; break;
        case Op::Eq: out << r << " = " << a << " == " << b; break;
        case Op::Ne: out << r << " = " << a << " != " << b; break;
        case Op::Lt: out << r << " = " << a << " < " << b; break;
        case Op::Le: out << r << " = " << a << " <= " << b; break;
        case Op::Gt: out << r << " = " << a << " > " << b; break;
        case Op::Ge: out << r << " = " << a << " >= " << b; break;
        case Op::Addr: out << r << " = addr " << a; break;
        case Op::IndexAddr: out << r << " = index_addr " << a << ", " << b; break;
        case Op::Load: out << r << " = load " << a; break;
        case Op::Store: out << "store " << a << ", " << b; break;
        case Op::Jump: out << "jump " << r; break;
        case Op::Branch: out << "branch " << a << ", " << r; break;
        case Op::Arg: out << "arg " << a; break;
        case Op::Call:
            if (quad.result.kind != OperandKind::None) out << r << " = ";
            out << "call " << a << ", " << b;
            break;
        case Op::Return:
            out << "ret";
            if (quad.arg1.kind != OperandKind::None) out << ' ' << a;
            break;
        case Op::ReadInt: out << r << " = read_int"; break;
        case Op::ReadChar: out << r << " = read_char"; break;
        case Op::ReadString: out << "read_string " << a << ", " << b; break;
        case Op::PrintInt: out << "print_int " << a; break;
        case Op::PrintChar: out << "print_char " << a; break;
        case Op::PrintString: out << "print_string " << a; break;
        case Op::Label: break;
    }
    out << '\n';
}

void writeObject(std::ostream& out, const Object& object) { // 输出一条对象记录
    switch (object.storage) {
        case Storage::Global: out << "global "; break;
        case Storage::StaticLocal: out << "static "; break;
        case Storage::Local: out << "  local "; break;
    }
    out << typeName(object.elementType) << ' ' << symbolName(object.name, object.symbolId);
    if (object.arrayLength) out << '[' << *object.arrayLength << ']';
    if (!object.initVals.empty()) {
        out << " = {";
        for (std::size_t i = 0; i < object.initVals.size(); ++i) {
            if (i != 0) out << ", ";
            out << object.initVals[i];
        }
        out << '}';
    }
    out << '\n';
}

void writeString(std::ostream& out, const std::string& text) { // 输出纯文本形式的字符串内容
    constexpr char hex[] = "0123456789ABCDEF";
    out << '"';
    for (unsigned char byte : text) {
        switch (byte) {
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            default:
                if (byte >= 32 && byte <= 126) out << static_cast<char>(byte);
                else out << "\\x" << hex[byte >> 4] << hex[byte & 15];
        }
    }
    out << '"';
}

}

bool IRWriter::write(std::ostream& output, const ir::Module& module) {
    // 建立符号 id → 名字 的查找表
    std::unordered_map<int, std::string> names;
    for (const auto& object : module.staticObjects) { // 插入全部对象
        names.emplace(object.symbolId, object.name);
    }
    for (const auto& function : module.functions) { // 插入全部函数
        names.emplace(function.symbolId, function.name); // 函数名
        for (const auto& parameter : function.parameters) { // 函数形参表
            names.emplace(parameter.symbolId, parameter.name);
        }
        for (const auto& object : function.locals) { // 函数内部对象
            names.emplace(object.symbolId, object.name);
        }
    }

    // 输出 static 对象 和 固定输出的 string 池
    for (const auto& object : module.staticObjects) writeObject(output, object);
    for (std::size_t i = 0; i < module.strings.size(); ++i) {
        output << "str" << i << " = ";
        writeString(output, module.strings[i]);
        output << '\n';
    }

    // 逐个输出函数（函数头 → 形参 → 函数内部对象 → 函数体内容 → 函数结束符）
    for (const auto& function : module.functions) {
        output << "func " << typeName(function.returnType) << ' '
               << symbolName(function.name, function.symbolId) << ":\n";
        for (const auto& parameter : function.parameters) {
            output << "  param " << typeName(parameter.type) << ' '
                   << symbolName(parameter.name, parameter.symbolId) << '\n';
        }
        for (const auto& object : function.locals) writeObject(output, object);
        for (const auto& quad : function.instructions) writeInstruction(output, quad, names);
        output << "endfunc\n";
    }

    return static_cast<bool>(output);
}
bool IRWriter::write(const std::string& fileName, const ir::Module& module) {
    std::ofstream output(fileName);
    if (!output) return false;
    const bool written = write(output, module);
    output.close();
    return written && static_cast<bool>(output);
}
