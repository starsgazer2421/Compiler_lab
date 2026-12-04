#pragma once

#include "IR/IR.h"

namespace ir {

class IROptimizer {
public:
    // 在原模块上执行优化。目前仅保留接口。
    static void optimize(Module& module);
};

} // namespace ir
