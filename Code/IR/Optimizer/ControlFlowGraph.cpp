#include "IR/Optimizer/ControlFlowGraph.h"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace ir {
namespace {

bool endsBlock(Op op) { // 跳转语句强制结束基本块
    return op == Op::Branch || op == Op::Jump || op == Op::Return;
}

} // namespace

ControlFlowGraph::ControlFlowGraph(const Function& function) { // 构造函数
    const auto& instructions = function.instructions;

    // 划分基本块并登记标签
    std::size_t begin = 0; // 基本块起点
    while (begin < instructions.size()) {
        const auto& first = instructions[begin];
        if (first.op == Op::Label) { // 若以标签开头，要先记录标签
            const int label = first.result.value;
            if (!labelToBlock.emplace(label, blocks.size()).second) {
                throw std::logic_error("[IR22] 函数 " + function.name + " 的第 " +
                                       std::to_string(begin + 1) + " 条四元式重复定义标签 L" + std::to_string(label));
            }
        }

        std::size_t end = begin + 1;
        while (end < instructions.size() && !endsBlock(instructions[end - 1].op)
               && instructions[end].op != Op::Label) {
            // 还没到函数末尾；当前最后一条指令不是跳转；下一条指令不是标签
            ++end;
        }
        blocks.push_back({begin, end, {}, {}});
        begin = end;
    }

    // 添加有向边
    for (std::size_t id = 0; id < blocks.size(); ++id) {
        const auto& last = instructions[blocks[id].end - 1]; // 最后一条指令
        if (last.op == Op::Jump || last.op == Op::Branch) { // 是跳转指令 
            const int label = last.result.value;
            const auto target = labelToBlock.find(label); // 根据标签找后继
            if (target == labelToBlock.end()) {
                throw std::logic_error("[IR23] 函数 " + function.name + " 的第 " +
                                       std::to_string(blocks[id].end) + " 条四元式跳转到未定义标签 L" + std::to_string(label));
            }
            addEdge(id, target->second);
        }
        if (last.op != Op::Jump && last.op != Op::Return 
                                && id + 1 < blocks.size()) { // 顺序执行边
            addEdge(id, id + 1);
        }
    }
}

void ControlFlowGraph::addEdge(std::size_t from, std::size_t to) { // 添加有向边
    auto& succ = blocks[from].succ;
    if (std::find(succ.begin(), succ.end(), to) != succ.end()) return; // 检查重复
    succ.push_back(to);
    blocks[to].pred.push_back(from);
}

} // namespace ir
