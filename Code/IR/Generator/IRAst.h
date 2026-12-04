#pragma once

#include "Frontend/AST/AstNode.h"

namespace ir {

/* inline 可以让函数在 .h 文件中展开 */

inline const AstNode* findChild(const AstNode& node, NodeType type) { // 找非终结符
    for (const auto& child : node.children) {
        if (child->type == type) return child.get();
    }
    return nullptr;
}

inline const Token* findToken(const AstNode& node, TokenType type) { // 找终结符
    for (const auto& child : node.children) {
        if (child->type == NodeType::Terminal && child->token.type == type) return &child->token;
    }
    return nullptr;
}

inline int firstLine(const AstNode& node) { // 查询行号
    if (node.type == NodeType::Terminal) return node.token.line;
    for (const auto& child : node.children) {
        int line = firstLine(*child);
        if (line > 0) return line;
    }
    return 0;
}

} // namespace ir
