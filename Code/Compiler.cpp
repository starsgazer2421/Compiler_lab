#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iostream>
#include <optional>
#include <string_view>
#include <vector>

#include "Backend/MIPS/MipsGenerator.h"
#include "Frontend/Lexer/Lexer.h"
#include "Frontend/Parser/Parser.h"
#include "Frontend/Semantic/SemanticAnalyzer.h"
#include "IR/Generator/IRGenerator.h"
#include "IR/Optimizer/IROptimizer.h"
#include "IR/Writer/IRWriter.h"
#include "Output/OutputWriter.h"

using namespace std;

namespace {
constexpr char mipsFile[] = "mips.txt";
constexpr char temporaryMipsFile[] = "mips.txt.tmp";
constexpr char irBeforeFile[] = "ir_before.txt";
constexpr char irAfterFile[] = "ir_after.txt";

// 写完并成功关闭临时文件后，再发布正式输出。
bool writeMips(const ir::Module& module, const vector<ir::FunctionFlow>& flows) {
    ofstream output(temporaryMipsFile);
    if (!output) return false;
    try {
        const bool written = mips::MipsGenerator::write(output, module, flows);
        output.close();
        if (written && output && std::rename(temporaryMipsFile, mipsFile) == 0) return true;
    } catch (...) {
        output.close();
        std::remove(temporaryMipsFile);
        throw;
    }
    std::remove(temporaryMipsFile);
    return false;
}

int runCompiler(bool enableOptimize, bool outputIR) {
    // 评测输出开关：关闭输出不会影响 AST 的构建，后续编译阶段可继续使用 tree
    constexpr bool OUTPUT_PARSER = false;
    constexpr bool OUTPUT_LEXER = false;
    constexpr bool OUTPUT_SYMBOL = false;

    // 删除上一次运行可能留下的输出文件
    for (const char* file : {"lexer.txt", "parser.txt", "error.txt", "symbol.txt",
                             mipsFile, temporaryMipsFile, irBeforeFile, irAfterFile}) {
        if (std::remove(file) != 0 && errno != ENOENT) {
            cerr << "无法清理上次的输出文件: " << file << '\n';
            return 1;
        }
    }

    // 打开文件
    ifstream input("testfile.txt");
    if (!input.is_open()) {
        cerr << "无法打开输入文件: testfile.txt\n";
        return 1;
    }

    /***************************** 词法分析 *******************************/
    // 创建 Lexer 与 Token 序列
    Lexer lexer(input);
    vector<Token> tokens;

    // 收集全部 Token，末尾保留一个 EOF_TOKEN，供后续 Parser 判断结束
    while (true) {
        Token token = lexer.next();
        tokens.push_back(token);
        if (token.type == TokenType::EOF_TOKEN) break;
    }

    /***************************** 语法分析 *******************************/
    Parser parser(tokens);
    auto tree = parser.parseCompUnit();

    /***************************** 语义分析 *******************************/
    SemanticAnalyzer semantic;
    semantic.analyze(*tree);

    /***************************** 汇总前端诊断 *****************************/
    vector<CompileError> errors = lexer.getErrors();
    const auto& parserErrors = parser.getErrors();
    errors.insert(errors.end(), parserErrors.begin(), parserErrors.end());
    const auto& semanticErrors = semantic.getErrors();
    errors.insert(errors.end(), semanticErrors.begin(), semanticErrors.end());
    stable_sort(errors.begin(), errors.end(), [](const CompileError& a, const CompileError& b) {
        return a.line < b.line;
    });
    // 写入失败属于编译器 I/O 故障；与源程序的 a–n 错误分开说明。
    auto checkOutput = [](bool success, const char* file) {
        if (!success) cerr << "无法完整写入输出文件: " << file << '\n';
        return success;
    };
    if (!errors.empty()) {
        if (!checkOutput(OutputWriter::writeErrors("error.txt", errors), "error.txt")) return 1;
        return 0; // 保留评测错误正常写出后返回 0 的约定。
    }

    /***************************** IR 生成与优化 ****************************/
    auto module = ir::IRGenerator{}.generate(*tree, semantic.getInfo());
    optional<ir::Module> beforeOptimization;
    vector<ir::FunctionFlow> flows; // 各函数优化后的基本块和指令信息，供 MIPS 后端使用
    if (enableOptimize) {
        if (outputIR) beforeOptimization = module; // 优化会直接修改 module，只在需要输出 IR 时保留原副本
        flows = ir::IROptimizer::optimize(module);
    }

    /***************************** 目标代码与调试输出 ************************/
    if (!checkOutput(writeMips(module, flows), mipsFile)) return 1;
    if (OUTPUT_LEXER && !checkOutput(OutputWriter::writeTokens("lexer.txt", tokens), "lexer.txt")) return 1;
    if (OUTPUT_PARSER && !checkOutput(OutputWriter::writeParser("parser.txt", *tree), "parser.txt")) return 1;
    if (OUTPUT_SYMBOL && !checkOutput(OutputWriter::writeSymbols("symbol.txt", semantic.getSymbols()), "symbol.txt")) return 1;
    if (outputIR) {
        const auto& original = beforeOptimization ? *beforeOptimization : module;
        if (!checkOutput(IRWriter::write(irBeforeFile, original), irBeforeFile)) return 1;
        if (!checkOutput(IRWriter::write(irAfterFile, module), irAfterFile)) return 1;
    }
    return 0;
}
}

int main(int argc, char* argv[]) {
    bool enableOptimize = true; // 竞速平台无参数运行时使用优化版
    bool outputIR = false;
    for (int i = 1; i < argc; ++i) {
        const string_view option = argv[i];
        if (option == "--optimize") enableOptimize = true;
        else if (option == "--no-optimize") enableOptimize = false;
        else if (option == "--dump-ir") outputIR = true;
        else {
            cerr << "未知的编译选项: " << option << '\n';
            return 1;
        }
    }
    try {
        return runCompiler(enableOptimize, outputIR);
    }
    catch (const exception& error) {
        // throw 异常与评测错误码分开：仅写入标准错误，不生成 error.txt
        cerr << "Compiler 异常: " << error.what() << '\n';
        return 1;
    }
}
