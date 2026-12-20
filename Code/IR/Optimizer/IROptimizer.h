#pragma once

#include "IR/Optimizer/DataFlow.h"

namespace ir {

// 只向后端传递最终 IR 的基本块和指令信息，定义点位向量在函数分析完成后释放。
struct FunctionFlow {
    std::vector<BasicBlock> blocks; // 优化后的基本块序列
    std::vector<InstructionFlow> instructions; // 与优化后的四元式一一对应
};

class IROptimizer {
public:
    static std::vector<FunctionFlow> optimize(Module& module); // 原地修改 IR，返回各函数的数据流分析结果
};

} // namespace ir
