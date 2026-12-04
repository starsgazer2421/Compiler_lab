#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "Frontend/Semantic/SemanticInfo.h"

namespace ir {

class ConstEvaluator { // 编译期求值器
public:
    explicit ConstEvaluator(const SemanticInfo& info) : info(info) {} // 构造函数

    int evaluate(const AstNode& node) const; // 外部求值入口
    void remember(int symbolId, const std::vector<int>& values); // 保存常量初值

    static long long readInteger(const Token& token); // 读取整数
    static std::vector<int> decodeLiteral(const Token& token); // 解码字符串

private:
    const SemanticInfo& info; // 语义分析生成的 info
    std::unordered_map<int, std::vector<int>> constValues; // 常量初值表

    long long eval(const AstNode& node) const;
};

} // namespace ir
