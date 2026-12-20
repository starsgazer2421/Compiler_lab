#pragma once

#include <array>
#include <optional>

#include "IR/Optimizer/DataFlow.h"

namespace mips {

// 只缓存 IR 临时值。$t0–$t3 留给指令展开和大栈偏移寻址。
class RegisterPool {
public:
    struct Slot { // 池内一个寄存器的使用情况
        const char* reg; // 寄存器名
        std::optional<int> temp; // 当前保存的临时值编号，空表示可用
        bool dirty = false; // 栈槽中尚无最新的值
    };

    const char* find(int temp) const; // 查询临时值是否已在池中
    const char* cacheReload(int temp, const ir::InstructionFlow& info); // 为从栈中重新读取的值找一个空闲寄存器
    void releaseDead(const ir::InstructionFlow& info); // 释放当前指令执行后不再活跃的值
    Slot& select(const ir::InstructionFlow& info); // 为指令结果选择寄存器，旧值由调用者按需写回
    const std::array<Slot, 6>& entries() const { return slots; } // 遍历寄存器池时使用
    void clear(); // 清空寄存器与临时值的对应关系

private:
    std::array<Slot, 6> slots{{
        {"$t4", {}}, {"$t5", {}}, {"$t6", {}},
        {"$t7", {}}, {"$t8", {}}, {"$t9", {}}
    }};
};

} // namespace mips
