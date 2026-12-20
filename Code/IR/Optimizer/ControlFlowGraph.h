#pragma once

#include <cstddef>
#include <unordered_map>
#include <vector>

#include "IR/IR.h"

namespace ir {

struct BasicBlock { // 基本块
    std::size_t begin; // 在 Function::instructions 中的范围为 [begin, end)
    std::size_t end; // 在 Function::instructions 中的范围为 [begin, end)
    std::vector<std::size_t> pred; // 前驱
    std::vector<std::size_t> succ; // 后继
};

struct ControlFlowGraph { // 流图
    explicit ControlFlowGraph(const Function& function); // 针对函数切分基本块

    std::vector<BasicBlock> blocks; // 基本块序列
    std::unordered_map<int, std::size_t> labelToBlock; // 函数内的标签编号 → 基本块编号

private:
    void addEdge(std::size_t from, std::size_t to); // 在基本块之间添加有向边
};

} // namespace ir
