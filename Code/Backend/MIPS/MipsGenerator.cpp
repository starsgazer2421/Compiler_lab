#include "Backend/MIPS/MipsGenerator.h"
#include "Backend/MIPS/FrameLayout.h"

#include <algorithm>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace mips {
namespace {

using namespace ir;

// 前四个参数寄存器（$a0 ~ $a3）
constexpr const char* argumentRegisters[FrameLayout::registerArgumentCount] = {"$a0", "$a1", "$a2", "$a3"};

std::string functionLabel(int id) { // 给函数起标签名字
    return "fn_" + std::to_string(id); 
}
std::string objectLabel(int id) { // 给（global/static）对象起标签名字
    return "obj_" + std::to_string(id); 
}
std::string stringLabel(std::size_t id) { // 给字符串建立标签
    return "str_" + std::to_string(id); 
}

bool fitsImmediate(int value) { // MIPS 指令立即数 16 位限制（32767）
    return value >= std::numeric_limits<std::int16_t>::min() &&
           value <= std::numeric_limits<std::int16_t>::max();
}

class Emitter { // 把汇编文本写进输出流 
public:
    explicit Emitter(std::ostream& out) : out(out) {} // 构造函数

    void write(const Module& module) {
        // 找到 main 函数
        const auto main = std::find_if(module.functions.begin(), module.functions.end(),
                      [](const Function& function) { return function.name == "main"; });
        if (main == module.functions.end()) {
            throw std::logic_error("[M04] IR 缺少 main 函数");
        }

        // 写 .data 数据段（全局对象、static 对象）
        out << ".data\n";
        for (const auto& object : module.staticObjects) { // 写 global/static 对象
            writeStaticObject(object);
        }
        for (std::size_t id = 0; id < module.strings.size(); ++id) { // 写所有字符串
            out << stringLabel(id) << ":\n";
            for (unsigned char byte : module.strings[id]) {
                writeByte(byte);
            }
            writeByte(0); // 末尾的 0 让字符串输出知道在哪里停止
        }

        // 写 .text 数据段
        out << "\n.text\n.globl main\nmain:\n"
            << "\tjal " << functionLabel(main->symbolId) << '\n'
            << "\tli $v0, 10\n"
            << "\tsyscall\n";
        for (const auto& function : module.functions) { // 写所有函数
            writeFunction(function);
        }
        if (needsReadString) writeReadString();
    }

private:
    std::ostream& out; // 输出流
    std::unordered_set<int> staticObjects; // global/static 对象
    bool needsReadString = false;

    void writeSyscall(int service) { // 写一个完整的 syscall 操作
        out << "\tli $v0, " << service << "\n\tsyscall\n";
    }
    void writeReadString() {  // 生成 __read_string 
        // $a0 为缓冲区地址，$a1 为容量。服务 12 每次只消耗一个字符。
        out << "\n__read_string:\n"
            << "\tblez $a1, __read_string_return\n"
            << "\tmove $t0, $a0\n"
            << "\taddiu $t1, $a1, -1\n"
            << "\tli $t2, 10\n"
            << "__read_string_loop:\n"
            << "\tbeq $t1, $zero, __read_string_end\n";
        writeSyscall(12);
        out << "\tbltz $v0, __read_string_end\n"
            << "\tsb $v0, 0($t0)\n"
            << "\taddiu $t0, $t0, 1\n"
            << "\taddiu $t1, $t1, -1\n"
            << "\tbne $v0, $t2, __read_string_loop\n"
            << "__read_string_end:\n"
            << "\tsb $zero, 0($t0)\n"
            << "__read_string_return:\n"
            << "\tjr $ra\n";
    }

    void writeByte(int value) { // 输出一行 .byte 声明
        const int byte = static_cast<unsigned>(value) & 255u; // 取低八位
        out << "\t.byte " << (byte < 128 ? byte : byte - 256) << '\n';
    }
    void writeStaticObject(const Object& object) { // 输出 global/static 对象 .data 声明
        const int width = elementSize(object.elementType); // 对象类型大小（字节量）
        const auto size = objectSize(object); // 整个对象大小
        if (size <= 0 || size > std::numeric_limits<std::int32_t>::max() ||
            object.initVals.size() > static_cast<std::size_t>(size / width)) {
            throw std::logic_error("[M05] 静态对象大小或初值数量无效：" + object.name);
        }

        // 登记符号 id，写入标签
        staticObjects.insert(object.symbolId);
        if (width == 4) { // int 对象要把起始地址对齐到 2^2 = 4 字节边界。
            out << "\t.align 2\n";
        }
        out << objectLabel(object.symbolId) << ":\n";

        // 
        for (int value : object.initVals) {
            if (width == 1) writeByte(value); // char 就输出 .byte
            else out << "\t.word " << value << '\n'; // int 就输出 .word
        }
        const auto remaining = size - static_cast<std::int64_t>(object.initVals.size()) * width;
        if (remaining > 0) { // 输出剩余字节量 .space
            out << "\t.space " << remaining << '\n';
        }
    }
    void addOffset(const char* dest, const char* base, int offset) { // 给基址加上偏移，存进寄存器
        if (fitsImmediate(offset)) {
            out << "\taddiu " << dest << ", " << base << ", " << offset << '\n';
        } 
        else { // $t3 是后端专门留给这类地址计算的临时寄存器
            out << "\tli $t3, " << offset << '\n'
                << "\taddu "  << dest << ", " << base << ", $t3\n";
        }
    }
    void stackAccess(const char* op, const char* reg, const char* base, int offset) { // 用指定指令读写栈槽
        if (!fitsImmediate(offset)) {
            addOffset("$t3", base, offset);
            base = "$t3";
            offset = 0;
        }
        out << "\t" << op << ' ' << reg << ", " << offset << '(' << base << ")\n";
    }
    void loadOperand(const FrameLayout& frame, const Operand& operand, const char* reg) { // 把一个操作数放进指定寄存器
        switch (operand.kind) {
            case OperandKind::Immediate: // 立即数
                out << "\tli " << reg << ", " << operand.value << '\n';
                return;
            case OperandKind::Temporary: // 临时数
                stackAccess("lw", reg, "$fp", frame.tempOffset(operand.value));
                return;
            case OperandKind::String: // 字符串
                out << "\tla " << reg << ", " << stringLabel(operand.value) << '\n';
                return;
            case OperandKind::Symbol: // 数组形参槽里存的是调用者传进来的首地址
                if (operand.type == Type::IntAddr || operand.type == Type::CharAddr) {
                    if (const auto offset = frame.localOffset(operand.value)) {
                        stackAccess("lw", reg, "$fp", *offset);
                        return;
                    }
                }
                break;
            default: break;
        }
        throw std::logic_error("[M06] 此处需要可读取的值操作数");
    }
    void loadObjectAddress(const FrameLayout& frame, const Operand& object) { // 把一个对象地址放进 $t0 寄存器
        if (const auto offset = frame.localOffset(object.value)) { // 局部对象
            addOffset("$t0", "$fp", *offset);
        } 
        else if (staticObjects.count(object.value)) { // global/static 对象
            out << "\tla $t0, " << objectLabel(object.value) << '\n';
        } 
        else throw std::logic_error("[M07] 无法定位对象符号 #" + std::to_string(object.value));
    }
    void saveResult(const FrameLayout& frame, const Operand& result, const char* reg) { // 保存临时值
        if (result.type == Type::Char) {
            out << "\tandi " << reg << ", " << reg << ", 255\n";
        }
        stackAccess("sw", reg, "$fp", frame.tempOffset(result.value));
    }
    void saveParameters(const FrameLayout& frame, const std::vector<Parameter>& parameters) { // 保存函数传进来的参数
        for (std::size_t i = 0; i < parameters.size(); ++i) {
            const auto& param = parameters[i];
            const char* reg = "$t0";
            if (i < FrameLayout::registerArgumentCount) { // 前四个参数，从 $a0 ~ $a3 找
                reg = argumentRegisters[i];
            }
            else { // 更多参数，从栈帧找
                stackAccess("lw", reg, "$fp", frame.incomingArgOffset(i));
            }
            stackAccess(param.type == Type::Char ? "sb" : "sw", reg, "$fp",
                        frame.localOffset(param.symbolId).value());
        }
    }
    void writeCall(const FrameLayout& frame, const Quad& call, const std::vector<Operand>& args) { // 写一个函数调用
        for (std::size_t i = 0; i < args.size(); ++i) {
            if (i < FrameLayout::registerArgumentCount) {
                loadOperand(frame, args[i], argumentRegisters[i]);
            }
            else {
                loadOperand(frame, args[i], "$t0");
                stackAccess("sw", "$t0", "$fp", frame.outgoingArgOffset(i));
            }
        }
        out << "\tjal " << functionLabel(call.arg1.value) << '\n';
        if (call.result.kind != OperandKind::None) { // 保存返回值
            saveResult(frame, call.result, "$v0");
        }
    }
    void writeFunction(const Function& function) { // 写一个完整函数
        const FrameLayout frame(function); // 
        const auto label = functionLabel(function.symbolId);
        const auto exit = label + "_return";

        // 建立栈帧
        out << '\n' << label << ":\n";
        addOffset("$sp", "$sp", -frame.size()); // 移动栈顶，留出空间
        stackAccess("sw", "$fp", "$sp", frame.savedFpOffset()); // 保存当前帧指针
        stackAccess("sw", "$ra", "$sp", frame.savedRaOffset()); // 保存返回地址
        out << "\tmove $fp, $sp\n"; // 移动 $fp，让其指向当前函数栈帧的地址
        saveParameters(frame, function.parameters);

        // 处理函数体
        std::vector<Operand> args; // 下一条 Call 要用的实参操作数
        for (std::size_t i = 0; i < function.instructions.size(); ++i) {
            const auto& quad = function.instructions[i];
            if (quad.op == Op::Arg) { // 处理 Arg 四元式，保存实参
                args.push_back(quad.arg1);
            } 
            else if (quad.op == Op::Call) { // 处理函数调用
                if (quad.arg1.kind != OperandKind::Symbol || quad.arg2.kind != OperandKind::Immediate ||
                    quad.arg2.value < 0 || args.size() != static_cast<std::size_t>(quad.arg2.value)) {
                    invalidCall(function, i);
                }
                writeCall(frame, quad, args);
                args.clear();
            } 
            else { // 其他四元式
                if (!args.empty()) invalidCall(function, i);
                writeQuad(function, frame, exit, i);
            }
        }
        if (!args.empty()) invalidCall(function, function.instructions.size() - 1);

        // 恢复栈帧并返回
        out << exit << ":\n";
        stackAccess("lw", "$ra", "$sp", frame.savedRaOffset()); // 读取返回地址
        stackAccess("lw", "$fp", "$sp", frame.savedFpOffset()); // 读取函数调用时的帧指针
        addOffset("$sp", "$sp", frame.size()); // 恢复栈顶
        out << "\tjr $ra\n"; // 返回
    }
    void writeBinary(const FrameLayout& frame, const Quad& quad) { // 写二元运算
        loadOperand(frame, quad.arg1, "$t0");
        loadOperand(frame, quad.arg2, "$t1");
        switch (quad.op) {
            case Op::Add: out << "\taddu $t0, $t0, $t1\n"; break;
            case Op::Sub: out << "\tsubu $t0, $t0, $t1\n"; break;
            case Op::Mul: out << "\tmult $t0, $t1\n\tmflo $t0\n"; break;
            case Op::Div: out << "\tdiv $t0, $t1\n\tmflo $t0\n"; break;
            case Op::Mod: out << "\tdiv $t0, $t1\n\tmfhi $t0\n"; break;
            case Op::Eq: out << "\txor $t0, $t0, $t1\n\tsltiu $t0, $t0, 1\n"; break;
            case Op::Ne: out << "\txor $t0, $t0, $t1\n\tsltu $t0, $zero, $t0\n"; break;
            case Op::Lt: out << "\tslt $t0, $t0, $t1\n"; break;
            case Op::Le: out << "\tslt $t0, $t1, $t0\n\txori $t0, $t0, 1\n"; break;
            case Op::Gt: out << "\tslt $t0, $t1, $t0\n"; break;
            case Op::Ge: out << "\tslt $t0, $t0, $t1\n\txori $t0, $t0, 1\n"; break;
            default: throw std::logic_error("[M09] 四元式没有对应的二元指令");
        }
    }
    void writeQuad(const Function& function, const FrameLayout& frame, 
                   const std::string& exit, std::size_t index) { // 写一条四元式指令
        const auto& quad = function.instructions[index];
        switch (quad.op) {
            case Op::Copy:
            case Op::ToInt:
            case Op::ToChar:
                loadOperand(frame, quad.arg1, "$t0");
                break;
            case Op::Neg:
                loadOperand(frame, quad.arg1, "$t0");
                out << "\tsubu $t0, $zero, $t0\n"; // 取负（0-x）
                break;
            case Op::Not:
                loadOperand(frame, quad.arg1, "$t0");
                out << "\tsltiu $t0, $t0, 1\n"; // 取反（x==0?）
                break;
            case Op::Add: case Op::Sub: case Op::Mul: case Op::Div: case Op::Mod:
            case Op::Eq: case Op::Ne: case Op::Lt: case Op::Le: case Op::Gt: case Op::Ge:
                writeBinary(frame, quad); // 二元运算
                break;
            case Op::Addr:
                loadObjectAddress(frame, quad.arg1); // 获取对象地址
                break;
            case Op::IndexAddr:
                loadOperand(frame, quad.arg1, "$t0");
                loadOperand(frame, quad.arg2, "$t1");
                if (quad.arg1.type == Type::IntAddr) { // 计算偏移量
                    out << "\tsll $t1, $t1, 2\n";
                }
                out << "\taddu $t0, $t0, $t1\n"; // 基址+偏移=地址
                break;
            case Op::Load:
                loadOperand(frame, quad.arg1, "$t0"); // 读取特定地址对应的值
                out << (quad.arg1.type == Type::CharAddr ? "\tlbu" : "\tlw") << " $t0, 0($t0)\n";
                break;
            case Op::Store:
                loadOperand(frame, quad.arg1, "$t0");
                loadOperand(frame, quad.arg2, "$t1"); // 将一个值写入特定地址
                out << (quad.arg1.type == Type::CharAddr ? "\tsb" : "\tsw") << " $t1, 0($t0)\n";
                return;
            case Op::Label: // 建立一个标签
                out << functionLabel(function.symbolId) << "_L" << quad.result.value << ":\n";
                return;
            case Op::Jump: // 无条件跳转
                out << "\tj " << functionLabel(function.symbolId) << "_L" << quad.result.value << '\n';
                return;
            case Op::Branch:
                loadOperand(frame, quad.arg1, "$t0"); // bne：条件非零（为真）时跳转
                out << "\tbne $t0, $zero, " << functionLabel(function.symbolId) << "_L" << quad.result.value << '\n';
                return;
            case Op::ReadInt:
            case Op::ReadChar: // 输入标量
                writeSyscall(quad.op == Op::ReadInt ? 5 : 12);
                saveResult(frame, quad.result, "$v0");
                return;
            case Op::ReadString: // 输入字符串
                needsReadString = true;
                loadOperand(frame, quad.arg1, "$a0");
                loadOperand(frame, quad.arg2, "$a1");
                out << "\tjal __read_string\n";
                return;
            case Op::PrintInt:
            case Op::PrintChar:
            case Op::PrintString: { // 输出
                loadOperand(frame, quad.arg1, "$a0");
                const int service = (quad.op == Op::PrintInt ?
                                1 : (quad.op == Op::PrintChar ? 11 : 4));
                writeSyscall(service);
                return;
            }
            case Op::Return:
                if (quad.arg1.kind != OperandKind::None) {
                    loadOperand(frame, quad.arg1, "$v0"); // 保存返回值
                    if (function.returnType == Type::Char) out << "\tandi $v0, $v0, 255\n";
                }
                out << "\tj " << exit << '\n'; // 无条件跳转
                return;
            default:
                throw std::logic_error("[M10] 本阶段尚未翻译函数 " + function.name +
                                       " 的第 " + std::to_string(index + 1) + " 条四元式");
        }
        saveResult(frame, quad.result, "$t0");
    }

    [[noreturn]] static void invalidCall(const Function& function, std::size_t index) {
        throw std::logic_error("[M11] 函数 " + function.name + " 的第 " +
                               std::to_string(index + 1) + " 条四元式的 Arg/Call 序列无效");
    }
};

} // namespace

bool MipsGenerator::write(std::ostream& output, const ir::Module& module) {
    Emitter(output).write(module);
    return static_cast<bool>(output); // 若中途抛出异常，write 就返回 false
}

} // namespace mips
