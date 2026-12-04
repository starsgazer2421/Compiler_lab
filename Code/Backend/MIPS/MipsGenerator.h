#pragma once

#include <iosfwd>

#include "IR/IR.h"

namespace mips {

class MipsGenerator {
public:
    // 将包含 main 的 IR 模块写成 MARS 汇编，返回输出流状态。
    static bool write(std::ostream& output, const ir::Module& module);
};

} // namespace mips
