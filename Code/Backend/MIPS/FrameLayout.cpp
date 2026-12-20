#include "Backend/MIPS/RegisterAllocator.h"
#include "Backend/MIPS/FrameLayout.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace mips {
namespace {

constexpr auto maxOffset = std::numeric_limits<std::int32_t>::max();

std::int64_t alignTo(std::int64_t offset, int alignment) { // 对偏移向上取整，返回第一个能用的位置
    return (offset + alignment - 1) / alignment * alignment;
}

void allocateLocal(std::int64_t& offset, std::unordered_map<int, int>& locals,
                   int id, const std::string& name, int alignment, std::int64_t bytes) { // 按对齐要求为形参或局部对象分配空间
    offset = alignTo(offset, alignment); // 对齐地址
    if (bytes <= 0 || offset + bytes > maxOffset) {
        throw std::logic_error("[M01] 局部对象或形参超出 MIPS 地址范围：" + name);
    }
    locals.emplace(id, static_cast<int>(offset)); // 登记该 local 变量在栈桢中的偏移量
    offset += bytes;
}

}

int elementSize(ir::Type type) { // char 为 1 字节，int 为 4 字节
    return type == ir::Type::Char ? 1 : 4;
}
std::int64_t objectSize(const ir::Object& object) { // 计算对象大小（字节量）
    return static_cast<std::int64_t>(object.arrayLength.value_or(1)) * elementSize(object.elementType);
}

FrameLayout::FrameLayout(const ir::Function& function, const RegisterAllocator* allocation)
    : saveFp(!allocation), saveRa(!allocation || allocation->saveRa) {
    // 给函数内部的函数调用的参数预留（交接参数）空间
    int maxArgs = static_cast<int>(registerArgumentCount); // 最大参数数量
    for (const auto& quad : function.instructions) {
        if (quad.op == ir::Op::Call) maxArgs = std::max(maxArgs, quad.arg2.value);
    }
    std::int64_t offset = (maxArgs - static_cast<int>(registerArgumentCount)) * 4LL;

    // 给形参和 local 变量预存空间
    for (const auto& param : function.parameters) {
        if (allocation && !allocation->usedParams.count(param.symbolId)) continue; // 优化后不再用到的形参无需留槽
        const int width = elementSize(param.type); // 数组形参占一个字，存入传入的地址
        allocateLocal(offset, locals, param.symbolId, param.name, width, width);
    }
    for (const auto& object : function.locals) {
        allocateLocal(offset, locals, object.symbolId, object.name,
                      elementSize(object.elementType), objectSize(object));
    }

    // 未优化时每个临时值一槽，优化时仅按溢出槽编号分配。
    offset = alignTo(offset, 4); // 先把起点对齐到 4 字节
    std::unordered_map<int,int> slots; // 溢出槽编号 → 相对 $fp 的字节偏移
    for (const auto& quad : function.instructions) {
        if (quad.result.kind != ir::OperandKind::Temporary || temporaries.count(quad.result.value)) {
            // 跳过不产生临时值的四元式；跳过已分配过编号的临时值
            continue;
        }
        if (allocation) {
            const auto it = allocation->spillSlots.find(quad.result.value);
            if (it == allocation->spillSlots.end()) continue;
            if (slots.count(it->second)) { // 同一溢出槽只分配一次空间
                temporaries.emplace(quad.result.value,slots.at(it->second));
                continue;
            }
        }
        if (offset > maxOffset - 4) {
            throw std::logic_error("[M02] 临时值栈槽超出 MIPS 地址范围：" + function.name);
        }
        if (allocation) slots[allocation->spillSlots.at(quad.result.value)] = static_cast<int>(offset);
        temporaries.emplace(quad.result.value, static_cast<int>(offset));
        offset += 4;
    }

    // 从栈帧顶端依次保存可选的 $ra、未优化时的旧 $fp 和实际用到的 $s 寄存器。
    const int saved = allocation ? allocation->saved : 0;
    if (!saveRa && !saved && !offset) { // 叶函数没有栈上数据，也无需保存寄存器
        frameSize = 0;
        return;
    }
    const auto size = alignTo(offset + 4 * (saveFp + saveRa + saved), 8);
    const auto parameterCount = static_cast<std::int64_t>(function.parameters.size());
    const auto stackArgs = parameterCount - static_cast<std::int64_t>(registerArgumentCount);
    const auto lastIncomingOffset = std::max<std::int64_t>(0, stackArgs - 1) * 4;
    if (size + lastIncomingOffset > maxOffset) {
        throw std::logic_error("[M03] 函数栈帧超出 MIPS 地址范围：" + function.name);
    }
    frameSize = static_cast<int>(size);
}

std::optional<int> FrameLayout::localOffset(int symbolId) const { // 按符号 id 查询偏移量
    auto entry = locals.find(symbolId);
    if (entry == locals.end()) return std::nullopt;
    return entry->second;
}

} // namespace mips
