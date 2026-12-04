#pragma once

#include "Frontend/Semantic/SemanticInfo.h"
#include "IR/IR.h"

namespace ir {

class IRGenerator {
public:
    // 输入须已通过前端检查。支持声明、表达式、函数和常用控制流。
    Module generate(const AstNode& root, const SemanticInfo& info) const;
};

} // namespace ir
