#include "Output/OutputWriter.h"

#include <fstream>

using namespace std;

namespace {
// 空字符串表示该节点只遍历子节点，不输出语法成分名称
const char* nodeTypeToString(NodeType type) {
    switch (type) {
        case NodeType::CompUnit: return "CompUnit";
        case NodeType::ConstDecl: return "ConstDecl";
        case NodeType::ConstDef: return "ConstDef";
        case NodeType::ConstInitVal: return "ConstInitVal";
        case NodeType::VarDecl: return "VarDecl";
        case NodeType::VarDef: return "VarDef";
        case NodeType::InitVal: return "InitVal";
        case NodeType::FuncDef: return "FuncDef";
        case NodeType::MainFuncDefDef: return "MainFuncDef";
        case NodeType::FuncType: return "FuncType";
        case NodeType::FuncFParams: return "FuncFParams";
        case NodeType::FuncFParam: return "FuncFParam";
        case NodeType::Block: return "Block";
        case NodeType::Stmt: return "Stmt";
        case NodeType::CaseStmt: return "CaseStmt";
        case NodeType::Exp: return "Exp";
        case NodeType::Cond: return "Cond";
        case NodeType::LVal: return "LVal";
        case NodeType::PrimaryExp: return "PrimaryExp";
        case NodeType::Number: return "Number";
        case NodeType::UnaryExp: return "UnaryExp";
        case NodeType::UnaryOp: return "UnaryOp";
        case NodeType::FuncRParams: return "FuncRParams";
        case NodeType::MulExp: return "MulExp";
        case NodeType::AddExp: return "AddExp";
        case NodeType::RelExp: return "RelExp";
        case NodeType::EqExp: return "EqExp";
        case NodeType::LAndExp: return "LAndExp";
        case NodeType::LOrExp: return "LOrExp";
        case NodeType::ConstExp: return "ConstExp";
        case NodeType::Terminal:
        case NodeType::Decl:
        case NodeType::BType:
        case NodeType::BlockItem:
            return "";
    }
    return "";
}

void writeNode(ostream& output, const AstNode& node) { // 后序遍历、输出 AST
    // 终结符直接输出
    if (node.type == NodeType::Terminal) {
        const Token& token = node.token;
        if (token.type != TokenType::EOF_TOKEN) {
            output << tokenTypeToString(token.type) << ' ' << token.lexeme << '\n';
        }
        return;
    }

    // 非终结符先按顺序输出子节点
    for (const auto& child : node.children) writeNode(output, *child); // 递归
    const char* name = nodeTypeToString(node.type);
    if (name[0] != '\0') output << '<' << name << ">\n";
}
}

bool OutputWriter::writeTokens(const string& fileName, const vector<Token>& tokens) {
    ofstream output(fileName);
    if (!output.is_open()) return false;

    for (const Token& token : tokens) {
        if (token.type == TokenType::EOF_TOKEN) continue;
        output << tokenTypeToString(token.type) << ' ' << token.lexeme << '\n';
    }

    output.flush();
    return output.good();
}

bool OutputWriter::writeParser(const string& fileName, const AstNode& tree) {
    ofstream output(fileName);
    if (!output.is_open()) return false;

    writeNode(output, tree); // 后序遍历、输出 AST
    output.flush();
    return output.good();
}

bool OutputWriter::writeSymbols(const string& fileName, const vector<Symbol>& symbols) {
    ofstream output(fileName);
    if (!output.is_open()) return false;

    for (const Symbol& symbol : symbols) {
        string type = symbolTypeToString(symbol);
        if (type == "Error") return false; // 内部错误类型不能作为评测类型输出
        output << symbol.scopeId << ' ' << symbol.name << ' ' << type << '\n';
    }
    output.flush();
    return output.good();
}

bool OutputWriter::writeErrors(const string& fileName, const vector<CompileError>& errors) {
    ofstream output(fileName);
    if (!output.is_open()) return false;

    for (const CompileError& error : errors) {
        output << error.line << ' ' << char(error.code) << '\n';
    }

    output.flush();
    return output.good();
}
