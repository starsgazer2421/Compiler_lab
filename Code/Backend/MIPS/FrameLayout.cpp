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
                   int id, const std::string& name, int alignment, std::int64_t bytes) { // 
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

FrameLayout::FrameLayout(const ir::Function& function) {
    // 给函数内部的函数调用的参数预留（交接参数）空间
    int maxArgs = static_cast<int>(registerArgumentCount); // 最大参数数量
    for (const auto& quad : function.instructions) {
        if (quad.op == ir::Op::Call) maxArgs = std::max(maxArgs, quad.arg2.value);
    }
    std::int64_t offset = (maxArgs - static_cast<int>(registerArgumentCount)) * 4LL;

    // 给形参和 local 变量预存空间
    for (const auto& param : function.parameters) {
        const int width = elementSize(param.type); // 数组形参占一个字，存入传入的地址
        allocateLocal(offset, locals, param.symbolId, param.name, width, width);
    }
    for (const auto& object : function.locals) {
        allocateLocal(offset, locals, object.symbolId, object.name,
                      elementSize(object.elementType), objectSize(object));
    }

    // 逐个四元式检查，给临时值分配空间（临时值均为 4 字节）
    offset = alignTo(offset, 4); // 先把起点对齐到 4 字节
    for (const auto& quad : function.instructions) {
        if (quad.result.kind != ir::OperandKind::Temporary || temporaries.count(quad.result.value)) {
            // 跳过不产生临时值的四元式；跳过已分配过编号的临时值
            continue;
        }
        if (offset > maxOffset - 4) {
            throw std::logic_error("[M02] 临时值栈槽超出 MIPS 地址范围：" + function.name);
        }
        temporaries.emplace(quad.result.value, static_cast<int>(offset));
        offset += 4;
    }

    // 给旧 $fp 和 $ra 留出 8 字节空间
    const auto size = alignTo(offset + 8, 8);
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
