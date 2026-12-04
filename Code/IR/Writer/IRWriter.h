#pragma once

#include <iosfwd>
#include <string>

#include "IR/IR.h"

class IRWriter {
public:
    // 将中间代码模块写为可读文本。
    static bool write(std::ostream& output, const ir::Module& module);
    static bool write(const std::string& fileName, const ir::Module& module);
};
