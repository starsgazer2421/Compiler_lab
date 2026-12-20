#pragma once

#include <iosfwd>

#include "IR/Optimizer/IROptimizer.h"

namespace mips {

class MipsGenerator {
public:
    // 将包含 main 的 IR 模块写成 MARS 汇编，返回输出流状态。
    // flows 与模块中的函数一一对应，关闭优化时传空数组
    static bool write(std::ostream& output, const ir::Module& module,
                      const std::vector<ir::FunctionFlow>& flows = {});
};

} // namespace mips
