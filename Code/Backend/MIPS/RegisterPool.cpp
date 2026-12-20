#include "Backend/MIPS/RegisterPool.h"

#include <limits>

namespace mips {

const char* RegisterPool::find(int temp) const {
    for (const auto& slot : slots) {
        if (slot.temp == temp) return slot.reg;
    }
    return nullptr;
}

// 重新载入的值已有栈副本。只在块内还会用到且有空位时缓存，避免挤掉尚未读取的操作数。
const char* RegisterPool::cacheReload(int temp, const ir::InstructionFlow& info) {
    const auto it = info.liveAfter.find({ir::OperandKind::Temporary, temp});
    if (it == info.liveAfter.end() || !it->second) return nullptr; // 已死亡或只在后继块使用，本块无需缓存
    for (auto& slot : slots) {
        if (slot.temp) continue;
        slot.temp = temp;
        slot.dirty = false;
        return slot.reg;
    }
    return nullptr;
}

void RegisterPool::releaseDead(const ir::InstructionFlow& info) {
    for (auto& slot : slots) {
        if (slot.temp && !info.liveAfter.count({ir::OperandKind::Temporary, *slot.temp})) {
            slot.temp.reset(); // 旧值后续不会再用，即使是脏值也无需写回
            slot.dirty = false;
        }
    }
}

// 先释放死值，再选空位或下一次使用最远的寄存器。相同距离优先替换已有栈副本的值。
RegisterPool::Slot& RegisterPool::select(const ir::InstructionFlow& info) {
    releaseDead(info);
    // φ 降低后同一编号可在不同边被再次定义，旧副本不能遮住新结果。
    for (auto& slot : slots) {
        if (slot.temp && info.def && info.def->first == ir::OperandKind::Temporary &&
            info.def->second == *slot.temp) {
            slot.dirty = false;
            return slot; // 直接覆盖同一编号的旧值
        }
    }
    Slot* candidate = nullptr;
    std::size_t farthest = 0;
    for (auto& slot : slots) {
        if (!slot.temp) return slot;
        const auto next = info.liveAfter.at({ir::OperandKind::Temporary, *slot.temp});
        const auto position = next.value_or(std::numeric_limits<std::size_t>::max()); // 块内找不到下一次使用时，按最远处理
        if (!candidate || position > farthest || (position == farthest && candidate->dirty && !slot.dirty)) {
            candidate = &slot;
            farthest = position;
        }
    }
    return *candidate;
}

void RegisterPool::clear() { // 只清除记录，仍活跃的脏值由 flush 提前写回
    for (auto& slot : slots) {
        slot.temp.reset();
        slot.dirty = false;
    }
}

} // namespace mips
