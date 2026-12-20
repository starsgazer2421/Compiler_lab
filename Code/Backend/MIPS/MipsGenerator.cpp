#include "Backend/MIPS/MipsGenerator.h"
#include "Backend/MIPS/FrameLayout.h"
#include "Backend/MIPS/RegisterPool.h"
#include "Backend/MIPS/RegisterAllocator.h"
#include "Backend/MIPS/Arithmetic.h"
#include "IR/Optimizer/SSA.h"

#include <algorithm>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <unordered_set>
#include <vector>
#include <string_view>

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
    explicit Emitter(std::ostream& out) : out(out) {}

    void write(const Module& module, const std::vector<FunctionFlow>& flows) {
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
        // 启动代码调用 main 后直接退出，只有程序内部也调用 main 时才需要恢复它的 $s 寄存器。
        bool callsMain = false;
        for (const auto& f : module.functions)
            for (const auto& q : f.instructions)
                if (q.op == Op::Call && q.arg1.value == main->symbolId) callsMain = true;
        for (std::size_t i = 0; i < module.functions.size(); ++i) {
            writeFunction(module.functions[i], flows.empty() ? nullptr : &flows.at(i),
                          !callsMain && module.functions[i].symbolId == main->symbolId);
        }
        if (needsReadString) writeReadString();
    }

private:
    std::ostream& out; // 输出流
    RegisterPool pool; // 基本块内缓存临时值的 $t4 ~ $t9
    const RegisterAllocator* allocation = nullptr; // 当前函数的寄存器和溢出槽分配结果
    bool skipJump = false; // 反转分支后是否跳过紧邻的 Jump
    const InstructionFlow* info = nullptr; // 关闭优化时不使用寄存器池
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
    void writeBack(const FrameLayout& frame, const RegisterPool::Slot& slot) { // 只把栈中没有最新副本的值写回
        if (slot.temp && slot.dirty) stackAccess("sw", slot.reg, frame.base(), frame.tempOffset(*slot.temp));
    }
    void flush(const FrameLayout& frame) { // 在控制转移或调用之前保存仍需使用的临时值
        if (!info) return;
        pool.releaseDead(*info); // 先释放死值，避免无效的 sw
        for (const auto& slot : pool.entries()) writeBack(frame, slot);
        pool.clear();
    }
    // 只读操作数可直接使用池内寄存器。需要改写操作数时由 loadOperand 复制到工作寄存器。
    const char* source(const FrameLayout& frame, const Operand& operand, const char* scratch) {
        if (info && immediate(operand) && operand.value == 0) { // 零常量直接读取 $zero
            return "$zero";
        }
        if (info && operand.kind == OperandKind::Temporary) {
            if (const auto reg = allocation->assigned(operand.value)) return reg; // 优先使用全函数分配的寄存器
            if (allocation->addresses.count(operand.value)) { // 地址可直接重算，无需从栈中读取
                const auto addr = allocation->addresses.at(operand.value);
                if (!addr.offset && allocation->bases.count(addr.symbol))
                    return allocation->reg(allocation->bases.at(addr.symbol));
                loadOperand(frame,operand,scratch);
                return scratch;
            }
            if (const auto reg = pool.find(operand.value)) return reg;
            if (const auto reg = pool.cacheReload(operand.value, *info)) { // 本块还会使用且池中有空位，直接读到池内
                stackAccess("lw", reg, frame.base(), frame.tempOffset(operand.value));
                return reg;
            }
        }
        loadOperand(frame, operand, scratch);
        return scratch;
    }
    void loadOperand(const FrameLayout& frame, const Operand& operand, const char* reg) { // 把一个操作数放进指定寄存器
        switch (operand.kind) {
            case OperandKind::Immediate: // 立即数
                out << "\tli " << reg << ", " << operand.value << '\n';
                return;
            case OperandKind::Temporary: // 临时数
                if (info) {
                    if (const auto assigned = allocation->assigned(operand.value)) {
                        out << "\tmove " << reg << ", " << assigned << '\n';
                        return;
                    }
                    if (allocation->addresses.count(operand.value)) { // 根据对象基址和常量偏移恢复地址
                        const auto addr = allocation->addresses.at(operand.value);
                        if (allocation->bases.count(addr.symbol)) {
                            const auto base = allocation->reg(allocation->bases.at(addr.symbol));
                            addOffset(reg,base,addr.offset);
                            return;
                        }
                        if (const auto offset = frame.localOffset(addr.symbol)) addOffset(reg, frame.base(), *offset);
                        else out << "\tla " << reg << ", " << objectLabel(addr.symbol) << '\n';
                        if (addr.offset) addOffset(reg,reg,addr.offset);
                        return;
                    }
                    if (const auto cached = pool.find(operand.value)) {
                        out << "\tmove " << reg << ", " << cached << '\n';
                        return;
                    }
                }
                stackAccess("lw", reg, frame.base(), frame.tempOffset(operand.value));
                return;
            case OperandKind::String: // 字符串
                out << "\tla " << reg << ", " << stringLabel(operand.value) << '\n';
                return;
            case OperandKind::Symbol: // 数组形参槽里存的是调用者传进来的首地址
                if (operand.type == Type::IntAddr || operand.type == Type::CharAddr) {
                    if (const auto offset = frame.localOffset(operand.value)) {
                        stackAccess("lw", reg, frame.base(), *offset);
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
            addOffset("$t0", frame.base(), *offset);
        } 
        else if (staticObjects.count(object.value)) { // global/static 对象
            out << "\tla $t0, " << objectLabel(object.value) << '\n';
        } 
        else throw std::logic_error("[M07] 无法定位对象符号 #" + std::to_string(object.value));
    }
    // 两个源寄存器都确定后再选目的寄存器，允许最后一次使用的源与结果共用位置。
    const char* destination(const FrameLayout& frame, Operand result) {
        if (!info || !info->liveAfter.count({OperandKind::Temporary, result.value})) {
            return "$t0"; // 未优化或结果不再使用，沿用工作寄存器
        }
        if (const auto reg = allocation->assigned(result.value)) { // 跨块值已分配全局寄存器
            return reg;
        }

        // 写回即将被覆盖的脏值，再把新结果登记到寄存器池。
        auto& slot = pool.select(*info);
        writeBack(frame,slot);
        slot.temp = result.value;
        slot.dirty = true;
        return slot.reg;
    }

    void saveResult(const FrameLayout& frame, const Operand& result, const char* reg) { // 保存临时值
        if (result.type == Type::Char) {
            out << "\tandi " << reg << ", " << reg << ", 255\n";
        }
        if (!info) { // 未开启优化，计算结果直接写入栈槽
            stackAccess("sw", reg, frame.base(), frame.tempOffset(result.value));
            return;
        }
        if (!info->liveAfter.count({OperandKind::Temporary,result.value})) return;
        const auto dest = destination(frame,result);
        if (std::string_view(dest) != reg) { // 寄存器不同才需要复制
            out << "\tmove " << dest << ", " << reg << '\n';
        }
    }
    void saveParameters(const FrameLayout& frame, const std::vector<Parameter>& parameters) { // 保存函数传进来的参数
        for (std::size_t i = 0; i < parameters.size(); ++i) {
            const auto& param = parameters[i];
            if (allocation && !allocation->usedParams.count(param.symbolId)) continue; // 与栈帧布局一致，跳过未使用的形参
            const char* reg = "$t0";
            if (i < FrameLayout::registerArgumentCount) { // 前四个参数，从 $a0 ~ $a3 找
                reg = argumentRegisters[i];
            }
            else { // 更多参数，从栈帧找
                stackAccess("lw", reg, frame.base(), frame.incomingArgOffset(i));
            }
            stackAccess(param.type == Type::Char ? "sb" : "sw", reg, frame.base(),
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
                stackAccess("sw", "$t0", frame.base(), frame.outgoingArgOffset(i));
            }
        }
        flush(frame); // 全部 Arg 搬运完毕后才能释放实参
        out << "\tjal " << functionLabel(call.arg1.value) << '\n';
        if (call.result.kind != OperandKind::None) { // 保存返回值
            saveResult(frame, call.result, "$v0");
        }
    }
    // 入口若只检查一个整型形参并直接返回，可在建立栈帧之前完成这条路径。
    bool earlyReturn(const Function& function, const RegisterAllocator& plan, const std::string& label) {
        const auto& code = function.instructions;
        if (!plan.saveRa || function.returnType != Type::Int || code.size() < 8 ||
            !plan.incoming.count(1) || !plan.comparisons.count(2)) return false;
        const auto pos = plan.incoming.at(1);
        if (pos >= FrameLayout::registerArgumentCount || function.parameters[pos].type != Type::Int ||
            code[0].op != Op::Addr || code[1].op != Op::Load || !same(code[1].result,code[2].arg1) ||
            !immediate(code[2].arg2) || !fitsImmediate(code[2].arg2.value) ||
            code[4].op != Op::Jump || code[5].op != Op::Label || !same(code[3].result,code[5].result) ||
            code[6].op != Op::Return || code[7].op != Op::Label || !same(code[4].result,code[7].result))
            return false;

        // 只能移走入口独占的返回块，不能破坏后续分支对该标签的引用。
        const auto result = code[6].arg1;
        if (!immediate(result) && !same(result,code[1].result)) return false;
        for (std::size_t i = 8; i < code.size(); ++i) {
            if ((code[i].op == Op::Branch || code[i].op == Op::Jump) && same(code[i].result,code[5].result))
                return false;
        }

        // 条件不成立时，参数寄存器保持不变，继续走原函数的建帧和取参流程。
        const auto src = argumentRegisters[pos];
        const auto op = code[2].op;
        const auto bound = code[2].arg2.value;
        if (op == Op::Eq || op == Op::Ne) { // 相等判断可直接用分支指令
            if (bound) out << "\tli $t0, " << bound << '\n';
            out << (op == Op::Eq ? "\tbne " : "\tbeq ") << src << ", " << (bound ? "$t0" : "$zero");
        } else { // 把 <= 和 > 转换成与下一整数的比较
            const int limit = bound + (op == Op::Le || op == Op::Gt);
            if (!fitsImmediate(limit)) return false;
            out << "\tslti $t0, " << src << ", " << limit << '\n'
                << (op == Op::Lt || op == Op::Le ? "\tbeq" : "\tbne") << " $t0, $zero";
        }
        out << ", " << label << "_enter\n";
        if (immediate(result)) out << "\tli $v0, " << result.value << '\n';
        else out << "\tmove $v0, " << src << '\n';
        out << "\tjr $ra\n" << label << "_enter:\n";
        return true;
    }

    void writeFunction(const Function& function, const FunctionFlow* flow, bool entry) { // 写一个完整函数
        RegisterAllocator plan(function,flow); // 先分配寄存器，才能确定溢出槽和保存区大小
        if (flow && entry) plan.saved = 0; // 保留寄存器分配，只省去保存区
        allocation = flow ? &plan : nullptr;
        const FrameLayout frame(function,allocation);
        const auto label = functionLabel(function.symbolId);
        const auto exit = label + "_return";

        // 建立栈帧
        out << '\n' << label << ":\n";
        const bool early = flow && earlyReturn(function,plan,label);
        if (frame.size()) { // 有栈上数据或待保存的寄存器时才建立栈帧
            addOffset("$sp", "$sp", -frame.size()); // 移动栈顶，留出空间
            if (!flow) stackAccess("sw", "$fp", "$sp", frame.savedFpOffset()); // 保存当前帧指针
            if (plan.saveRa) stackAccess("sw", "$ra", "$sp", frame.savedRaOffset()); // 优化后叶函数可省去 $ra 的保存和恢复
            for (int i = 0; i < plan.saved; ++i) // 只保存本函数用到的 $s 寄存器
                stackAccess("sw", plan.reg(i), "$sp", frame.savedRegisterOffset(i));
            if (!flow) out << "\tmove $fp, $sp\n"; // 移动 $fp，让其指向当前函数栈帧的地址
            saveParameters(frame, function.parameters);
        }

        // 首次进入函数时统一加载，循环回跳和普通函数调用都不会破坏这些寄存器。
        for (auto [divisor,color] : plan.multipliers)
            out << "\tli " << plan.reg(color) << ", " << divisionConstants(divisor).first << '\n';
        for (auto [symbol,color] : plan.bases)
            out << "\tla " << plan.reg(color) << ", " << objectLabel(symbol) << '\n';

        // 处理函数体
        std::size_t block = 0;
        std::vector<Operand> args; // 下一条 Call 要用的实参操作数
        for (std::size_t i = 0; i < function.instructions.size(); ++i) {
            const auto& quad = function.instructions[i];
            if (flow) {
                info = &flow->instructions[i];
                if (early && i >= 2 && i <= 6) { // 判断和直接返回已经在入口生成，保留原块边界
                    if (i == 3) flush(frame);
                    if (i + 1 == flow->blocks[block].end) ++block;
                    continue;
                }
                // 比较操作的输入必须保留到紧邻的 Branch 才能释放。
                if (plan.comparisons.count(i)) continue;
            }
            if (quad.op == Op::Arg) { // 处理 Arg 四元式，保存实参
                args.push_back(quad.arg1);
                continue; // 延迟到 Call 统一读取，不能按单条 Arg 释放寄存器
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
            if (flow) {
                if (i + 1 == flow->blocks[block].end) {
                    // 跳转前已经清空寄存器池，这里处理顺序进入下一块的情况。
                    if (quad.op != Op::Branch && quad.op != Op::Jump && quad.op != Op::Return) flush(frame);
                    ++block;
                } else {
                    pool.releaseDead(*info); // 基本块内部只释放死值，其余值留在池中
                }
            }
        }
        info = nullptr;
        allocation = nullptr;
        if (!args.empty()) invalidCall(function, function.instructions.size() - 1);

        // 恢复栈帧并返回
        out << exit << ":\n";
        if (frame.size()) { // 与入口配对，未建帧时直接返回
            if (plan.saveRa) stackAccess("lw", "$ra", "$sp", frame.savedRaOffset());
            for (int i = 0; i < plan.saved; ++i)
                stackAccess("lw", plan.reg(i), "$sp", frame.savedRegisterOffset(i));
            if (!flow) stackAccess("lw", "$fp", "$sp", frame.savedFpOffset()); // 读取函数调用时的帧指针
            addOffset("$sp", "$sp", frame.size()); // 恢复栈顶
        }
        out << "\tjr $ra\n"; // 返回
    }
    bool writeBinary(const FrameLayout& frame, const Quad& quad) { // 返回值表示结果是否已写入最终寄存器
        // 先取得操作数，再选择结果位置。常量乘除只在最后一次用完源值后覆盖它。
        const bool direct = info && quad.result.type != Type::Char;
        auto target = [&]() { return direct ? destination(frame,quad.result) : "$t0"; };
        const auto left = source(frame, quad.arg1, "$t0");
        if (info && immediate(quad.arg2)) {
            const int n = quad.arg2.value;
            if (quad.op == Op::Mul) { constantMultiply(out,left,n,target()); return direct; }
            if ((quad.op == Op::Div || quad.op == Op::Mod) && n != 0 && n != -1) { // 除数为 0 或 -1 时保留原除法，避免改变异常行为
                if (n > 0 && temporary(quad.arg1) && allocation->upper.count(quad.arg1.value)) { // 已知 0 ≤ 被除数 ≤ bound，且除数为正
                    const int bound = allocation->upper.at(quad.arg1.value);
                    if (bound < n) { // 商为 0，余数为被除数本身
                        out << "\tmove $t0, " << (quad.op == Op::Mod ? left : "$zero") << '\n';
                        return false;
                    }
                    if (quad.op == Op::Mod && (n & (n-1)) == 0 && n <= 65536) { // 非负数对 2 的幂取余，只需保留低位
                        out << "\tandi $t0, " << left << ", " << n-1 << '\n';
                        return false;
                    }
                    if (quad.op == Op::Mod && n <= 32767 && bound < 2*n) { // 商只可能是 0 或 1，根据比较结果减去 0 或 n
                        out << "\tslti $t1, " << left << ", " << n
                            << "\n\taddiu $t1, $t1, -1\n\tandi $t1, $t1, " << n
                            << "\n\tsubu $t0, " << left << ", $t1\n";
                        return false;
                    }
                }
                const auto found = allocation->multipliers.find(n);
                const auto multiplier = found == allocation->multipliers.end() ? nullptr : allocation->reg(found->second);
                constantDivide(out,left,n,quad.op == Op::Mod,target(),multiplier);
                return direct;
            }
            // 减法改用加法时，检查取负后的立即数能否用 16 位表示
            if ((quad.op == Op::Add && fitsImmediate(n)) ||
                (quad.op == Op::Sub && n >= -32767 && n <= 32768)) {
                const auto dest = target();
                out << "\taddiu " << dest << ", " << left << ", " << (quad.op == Op::Add ? n : -n) << '\n';
                return direct;
            }
            if (quad.op == Op::Lt && fitsImmediate(n)) {
                const auto dest = target();
                out << "\tslti " << dest << ", " << left << ", " << n << '\n';
                return direct;
            }
        }
        const auto right = source(frame, quad.arg2, "$t1");
        const auto dest = target();
        switch (quad.op) {
            case Op::Add: out << "\taddu " << dest << ", " << left << ", " << right << '\n'; break;
            case Op::Sub: out << "\tsubu " << dest << ", " << left << ", " << right << '\n'; break;
            case Op::Mul:
                if (direct) out << "\tmul " << dest << ", " << left << ", " << right << '\n';
                else out << "\tmult " << left << ", " << right << "\n\tmflo " << dest << "\n";
                break;
            case Op::Div: out << "\tdiv " << left << ", " << right << "\n\tmflo " << dest << "\n"; break;
            case Op::Mod: out << "\tdiv " << left << ", " << right << "\n\tmfhi " << dest << "\n"; break;
            case Op::Eq: out << "\txor " << dest << ", " << left << ", " << right << "\n\tsltiu " << dest << ", " << dest << ", 1\n"; break;
            case Op::Ne: out << "\txor " << dest << ", " << left << ", " << right << "\n\tsltu " << dest << ", $zero, " << dest << "\n"; break;
            case Op::Lt: out << "\tslt " << dest << ", " << left << ", " << right << '\n'; break;
            case Op::Le: out << "\tslt " << dest << ", " << right << ", " << left << "\n\txori " << dest << ", " << dest << ", 1\n"; break;
            case Op::Gt: out << "\tslt " << dest << ", " << right << ", " << left << '\n'; break;
            case Op::Ge: out << "\tslt " << dest << ", " << left << ", " << right << "\n\txori " << dest << ", " << dest << ", 1\n"; break;
            default: throw std::logic_error("[M09] 四元式没有对应的二元指令");
        }
        return direct;
    }
    bool directMemory(const FrameLayout& frame, const Quad& q) { // 将已知的地址偏移直接并入访存指令
        if (!info || !temporary(q.arg1) || !allocation->addresses.count(q.arg1.value)) return false;
        const auto addr = allocation->addresses.at(q.arg1.value);
        const auto local = frame.localOffset(addr.symbol);
        const auto offset = std::int64_t(local.value_or(0)) + addr.offset + q.byteOffset; // 局部对象还需加上相对栈帧基址 的偏移
        if (offset < std::numeric_limits<int>::min() || offset > std::numeric_limits<int>::max()) return false;
        const bool load = q.op == Op::Load;
        const bool byte = q.arg1.type == Type::CharAddr;
        const auto reg = load ? destination(frame,q.result) : source(frame,q.arg2,"$t1");
        const auto cached = allocation->bases.find(addr.symbol);
        const auto base = cached == allocation->bases.end() ? "$t0" : allocation->reg(cached->second);
        if (!local && cached == allocation->bases.end()) out << "\tla $t0, " << objectLabel(addr.symbol) << '\n';
        stackAccess(load ? (byte ? "lbu" : "lw") : (byte ? "sb" : "sw"),
                    reg,local ? frame.base() : base,static_cast<int>(offset));
        return true;
    }

    void branch(const Function& function, const FrameLayout& frame, std::size_t i) {
        const auto& code = function.instructions;
        const auto& q = code[i];
        // 真分支紧邻 Jump 时反转条件，直接让真路径顺序执行。
        skipJump = info && i+2 < code.size() && code[i+1].op == Op::Jump &&
                   code[i+2].op == Op::Label && same(q.result,code[i+2].result);
        int target = skipJump ? code[i+1].result.value : q.result.value;
        const char* left = "$t0";
        const char* right = "$zero";
        bool nonzero = !skipJump;
        if (info && i && allocation->comparisons.count(i-1)) { // 将前一条比较与本条分支合并
            const auto& cmp = code[i-1];
            auto a = source(frame,cmp.arg1,"$t0");
            const bool reverse = cmp.op == Op::Gt || cmp.op == Op::Le; // 将 a > b 和 a ≤ b 统一用 b < a 判断，再选择跳转方向
            if (cmp.op == Op::Eq || cmp.op == Op::Ge || cmp.op == Op::Le) nonzero = !nonzero;
            if (cmp.op == Op::Eq || cmp.op == Op::Ne) { // 直接比较两个操作数，省去单独生成布尔值
                left = a;
                right = immediate(cmp.arg2) && !cmp.arg2.value ? "$zero" : source(frame,cmp.arg2,"$t1");
            } else if (immediate(cmp.arg2) && cmp.arg2.value == 0) { // 与零比较时，直接按符号分支
                const auto op = reverse ? (nonzero ? "bgtz" : "blez") : (nonzero ? "bltz" : "bgez");
                flush(frame);
                out << '\t' << op << ' ' << a << ", " << functionLabel(function.symbolId) << "_L" << target << '\n';
                return;
            } else if (reverse && immediate(cmp.arg2) && cmp.arg2.value >= -32769 && cmp.arg2.value < 32767) {
                // x > k 等价于 !(x < k+1)，省去将 k 装入寄存器的指令。
                out << "\tslti $t0, " << a << ", " << cmp.arg2.value+1 << '\n';
                nonzero = !nonzero;
            } else if (!reverse && immediate(cmp.arg2) && fitsImmediate(cmp.arg2.value)) {
                out << "\tslti $t0, " << a << ", " << cmp.arg2.value << '\n';
            } else {
                auto b = source(frame,cmp.arg2,"$t1");
                out << "\tslt $t0, " << (reverse ? b : a) << ", " << (reverse ? a : b) << '\n';
            }
        } else left = source(frame,q.arg1,"$t0");
        flush(frame);
        out << (nonzero ? "\tbne " : "\tbeq ") << left << ", " << right << ", "
            << functionLabel(function.symbolId) << "_L" << target << '\n';
    }

    void writeQuad(const Function& function, const FrameLayout& frame, 
                   const std::string& exit, std::size_t index) { // 写一条四元式指令
        const auto& quad = function.instructions[index];
        if (info && allocation->incoming.count(index)) { // 在入口直接接收形参，省去先存再取
            const auto pos = allocation->incoming.at(index);
            const auto dest = destination(frame,quad.result);
            const bool byte = quad.result.type == Type::Char;
            if (pos < FrameLayout::registerArgumentCount) { // 前四个参数来自寄存器
                const auto src = argumentRegisters[pos];
                if (byte) out << "\tandi " << dest << ", " << src << ", 255\n";
                else out << "\tmove " << dest << ", " << src << '\n';
            } else { // 栈上传入的是整字，字符形参只保留低八位
                stackAccess("lw",dest,"$sp",frame.incomingArgOffset(pos));
                if (byte) out << "\tandi " << dest << ", " << dest << ", 255\n";
            }
            return;
        }

        // 可重算的地址留到使用时处理
        if (info && (quad.op == Op::Addr || quad.op == Op::IndexAddr) &&
            allocation->addresses.count(quad.result.value)) return;
        switch (quad.op) {
            case Op::Copy:
            case Op::ToInt:
            case Op::ToChar:
                if (info) { // 复制源可能仍然活跃，截断时只改写目的寄存器
                    if (immediate(quad.arg1)) {
                        const auto dest = destination(frame,quad.result);
                        const int value = quad.result.type == Type::Char ? quad.arg1.value & 255 : quad.arg1.value;
                        out << "\tli " << dest << ", " << value << '\n';
                    } else {
                        const auto src = source(frame,quad.arg1,"$t0");
                        const auto dest = destination(frame,quad.result);
                        if (quad.result.type == Type::Char && quad.arg1.type != Type::Char) {
                            out << "\tandi " << dest << ", " << src << ", 255\n";
                        } else if (std::string_view(src) != dest) {
                            out << "\tmove " << dest << ", " << src << '\n';
                        }
                    }
                    return;
                }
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
                if (info && (quad.op == Op::Div || quad.op == Op::Mod) &&
                    (!immediate(quad.arg2) || quad.arg2.value == 0 || quad.arg2.value == -1)) { // 除数不适合常量化简时，相邻的商和余数共用一次 div
                    auto pair = [&](const Quad& other) {
                        return other.op == (quad.op == Op::Div ? Op::Mod : Op::Div) &&
                               same(quad.arg1,other.arg1) && same(quad.arg2,other.arg2);
                    };
                    if (index && pair(function.instructions[index-1])) { // 前一条已做除法，直接从 LO 取商或从 HI 取余数
                        out << (quad.op == Op::Div ? "\tmflo $t0\n" : "\tmfhi $t0\n");
                        break;
                    }
                    if (index+1 < function.instructions.size() && pair(function.instructions[index+1])) {
                        const auto a = source(frame,quad.arg1,"$t0");
                        const auto b = source(frame,quad.arg2,"$t1");
                        out << "\tdiv " << a << ", " << b << '\n'
                            << (quad.op == Op::Div ? "\tmflo $t0\n" : "\tmfhi $t0\n");
                        break;
                    }
                }
                if (writeBinary(frame, quad)) return;
                break;
            case Op::Addr:
                loadObjectAddress(frame, quad.arg1); // 获取对象地址
                break;
            case Op::IndexAddr:
                if (info && immediate(quad.arg2)) { // 下标已知，在编译时算出字节偏移
                    const auto bytes = std::int64_t(quad.arg2.value) * (quad.arg1.type == Type::IntAddr ? 4 : 1);
                    if (bytes >= -32768 && bytes <= 32767) {
                        const auto base = source(frame,quad.arg1,"$t0");
                        addOffset(destination(frame,quad.result),base,static_cast<int>(bytes));
                        return;
                    }
                }
                if (info) { // 动态下标直接使用已分配的基址和下标，仅整数数组需要左移两位
                    const auto base = source(frame,quad.arg1,"$t0");
                    auto offset = source(frame,quad.arg2,"$t1");
                    if (quad.arg1.type == Type::IntAddr) {
                        out << "\tsll $t1, " << offset << ", 2\n";
                        offset = "$t1";
                    }
                    const auto dest = destination(frame,quad.result);
                    out << "\taddu " << dest << ", " << base << ", " << offset << '\n';
                    return;
                }
                loadOperand(frame, quad.arg1, "$t0");
                loadOperand(frame, quad.arg2, "$t1");
                if (quad.arg1.type == Type::IntAddr) { // 计算偏移量
                    out << "\tsll $t1, $t1, 2\n";
                }
                out << "\taddu $t0, $t0, $t1\n"; // 基址+偏移=地址
                break;
            case Op::Load: {
                if (directMemory(frame,quad)) return;
                const auto address = source(frame, quad.arg1, "$t0");
                const auto dest = destination(frame,quad.result);
                out << (quad.arg1.type == Type::CharAddr ? "\tlbu" : "\tlw") << ' ' << dest << ", " << quad.byteOffset << "(" << address << ")\n";
                if (info) return; // lbu 已完成零扩展
                break;
            }
            case Op::Store: {
                if (directMemory(frame,quad)) return;
                const auto address = source(frame, quad.arg1, "$t0");
                const auto value = source(frame, quad.arg2, "$t1");
                out << (quad.arg1.type == Type::CharAddr ? "\tsb" : "\tsw") << ' ' << value << ", " << quad.byteOffset << "(" << address << ")\n";
                return;
            }
            case Op::Label: // 建立一个标签
                out << functionLabel(function.symbolId) << "_L" << quad.result.value << ":\n";
                return;
            case Op::Jump: // 无条件跳转
                if (skipJump) { skipJump = false; return; }
                flush(frame);
                out << "\tj " << functionLabel(function.symbolId) << "_L" << quad.result.value << '\n';
                return;
            case Op::Branch:
                branch(function,frame,index);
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
                flush(frame);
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
                flush(frame);
                if (info && index+1 == function.instructions.size()) return; // 最后一条返回可顺序进入恢复栈帧的代码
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

bool MipsGenerator::write(std::ostream& output, const ir::Module& module,
                          const std::vector<ir::FunctionFlow>& flows) {
    Emitter(output).write(module, flows);
    return static_cast<bool>(output); // 若中途抛出异常，write 就返回 false
}

} // namespace mips
