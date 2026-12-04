#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Common/CompileError.h"
#include "Frontend/AST/AstNode.h"
#include "Frontend/Semantic/SemanticInfo.h"
#include "Frontend/Semantic/SymbolTable.h"

class SemanticAnalyzer {
public:
    void analyze(const AstNode& root); // 重置状态，遍历 AST 并整理符号列表

    const std::vector<Symbol>& getSymbols() const;
    const std::vector<CompileError>& getErrors() const;
    const SemanticInfo& getInfo() const; // 完整内部符号、节点绑定和表达式类型，供后续 IR 使用。

private:
    // switch 上下文
    struct SwitchContext {
        ValueType type; // 控制表达式的类型，检查 case 是否匹配
        std::unordered_set<int> caseValues; // 记录出现过的 case，避免重复
        bool hasDefault = false; // 记录 default 是否出现过
    };

    /******************************* 变量 *********************************/
    SymbolTable table; // 用户符号及作用域
    SemanticInfo info; // 语义分析产生的代码生成接口
    std::vector<Symbol> symbols; // 按作用域及声明顺序整理的输出列表
    std::vector<CompileError> errors; // b/c/d/e/f/g/h/l/m/n 语义错误
    std::unordered_map<std::string, Symbol> builtins; // 库函数，不占用用户作用域

    ValueType curFuncReturnType = ValueType::Void; // 当前正在分析的函数的返回类型（用于 return 检查）
    int whileDepth = 0; // 当前进入 while 循环的层数
    std::vector<SwitchContext> switches; // switch 上下文

    /***************************** 库函数分析 ******************************/
    void initializeBuiltins(); // 登记库函数签名
    void addBuiltin(const std::string& name, ValueType returnType,
                    std::vector<ValueType> parameters); // 创建并保存一个库函数符号
    
    /***************************** 语义分析 ******************************/
    void analyzeNode(const AstNode& node); // 按节点类别分发，其余节点递归遍历
    void analyzeDecl(const AstNode& node); // 分析声明
    void analyzeFunction(const AstNode& node); // 分析函数
    void analyzeBlock(const AstNode& node, bool createScope); // 分析语句块（作用域）
    void analyzeStmt(const AstNode& node); // 分析语句
    ValueType analyzeExp(const AstNode& node); // 分析表达式并记录类型

    void analyzeInitializer(const AstNode& node, const Symbol& symbol); // 检查各项初值的类型

    ValueType analyzeCond(const AstNode& node); // 检查条件为标量，记录条件的 int 类型
    ValueType analyzeNumber(const AstNode& node); // 根据 Token 区分整数和字符常量
    ValueType analyzeLVal(const AstNode& node); // 解析变量、数组或数组元素
    ValueType analyzeUnaryExp(const AstNode& node); // 单目运算、显式转换、函数调用
    ValueType analyzeBinaryExp(const AstNode& node); // 二元运算
    ValueType analyzeCall(const AstNode& node); // 检查函数种类及实参数量/类型，出错时仍分析每个实参。

    void analyzeReturn(const AstNode& node); // 分析 return 语句
    void analyzePrintf(const AstNode& node); // 分析 printf 语句
    void analyzeSwitch(const AstNode& node); // 分析 switch 语句
    void analyzeCaseStmt(const AstNode& node); // 分析 switch 分支
    
    static std::optional<int> readCaseValue(const Token& token); // 读取 case 值
    bool endsWithReturn(const AstNode& block) const; // 检查函数是否 return

    /***************************** 工具函数 ******************************/
    const AstNode* findChild(const AstNode& node, NodeType type) const; // 查找非终结符
    const Token* findToken(const AstNode& node, TokenType type) const; // 查找终结符
    const Symbol* findSymbol(const std::string& name) const; // 先查符号表的符号，再查库函数

    ValueType readType(const AstNode& node) const; // 根据 NodeType 返回 ValueType 
    Symbol makeSymbol(const AstNode& node, ValueType type, SymbolKind kind) const; // 创建符号
    void insertSymbol(Symbol symbol, const AstNode& declaration); // 成功时分配 ID 并绑定声明，失败时记录 b。
    const Symbol* checkName(const Token& token); // 检查名字是否已定义，名字不存在时记录 c
    
    int firstLine(const AstNode& node) const; // 查找子树中第一个 Token 的行号
    void checkType(ValueType actual, ValueType expected, int line); // 检查类型是否匹配
    static bool isScalar(ValueType type); // 判断是不是 int/char（标量）类型
    static bool isArray(ValueType type); // 判断是不是数组
    static ValueType elementType(ValueType type); // 获取数组元素的类型（标量返回自身类型）
};
