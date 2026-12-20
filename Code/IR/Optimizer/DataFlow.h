#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "IR/Optimizer/ControlFlowGraph.h"

namespace ir {

struct InstructionFlow { // 单条四元式的数据流分析
    std::optional<std::pair<OperandKind, int>> def; // 当前四元式的定义
    std::set<std::pair<OperandKind, int>> use; // 当前四元式的使用
    std::map<std::pair<OperandKind, int>, 
             std::optional<std::size_t>> liveAfter; // 当前指令的 out 与下一次使用位置
    /* 键值对 t0 → nullopt 表示当前基本块已找不到下一次使用位置，但后续块可能还要用 */
};

struct BlockFlow { // 基本块的数据流分析
    bool reachable = false; // 是否可达
    std::set<std::pair<OperandKind, int>> use; // 块内先使用、后定义或未定义的值
    std::set<std::pair<OperandKind, int>> def; // 块内定义过的值
    std::set<std::pair<OperandKind, int>> liveIn, liveOut; // 活跃变量分析的 in & out
    std::vector<bool> reachIn, reachOut; // 到达定义分析的 in & out（下标为定义点）
};

struct DataFlow { // 整个函数的数据流分析
    DataFlow(const Function& function, const ControlFlowGraph& cfg); // 构造函数

    std::vector<InstructionFlow> instructions; // 与 Function::instructions 下标一致
    std::vector<BlockFlow> blocks; // 与 cfg.blocks 下标一致

    struct Definition { // 一次定义
        std::pair<OperandKind, int> value; // 定义的对象
        std::optional<std::size_t> instruction; // 定义的位置（指令）
    };
    std::vector<Definition> definitions; // 保存整个函数的所有定义点
};

} // namespace ir
