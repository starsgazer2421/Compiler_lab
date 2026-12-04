#pragma once

#include <string>
#include <vector>

#include "Common/CompileError.h"
#include "Frontend/AST/AstNode.h"
#include "Frontend/Token.h"
#include "Frontend/Semantic/Symbol.h"

class OutputWriter {
public:
    // 将 Token 序列写入 lexer.txt 格式的文件
    static bool writeTokens(const std::string& fileName, const std::vector<Token>& tokens);

    // 后序遍历 AST，写入终结符及要求输出的语法成分
    static bool writeParser(const std::string& fileName, const AstNode& tree);

    // 输入列表已按作用域编号及声明顺序排列，仅输出用户符号
    static bool writeSymbols(const std::string& fileName, const std::vector<Symbol>& symbols);

    // 将错误写入 error.txt 格式的文件
    static bool writeErrors(const std::string& fileName, const std::vector<CompileError>& errors);
};
