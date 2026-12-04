#include "Frontend/Semantic/SymbolTable.h"

#include <stdexcept>
#include <utility>

using namespace std;

SymbolTable::SymbolTable() : curScopeId(1) { // 符号表构造函数，并创建全局作用域
    Scope global;
    global.id = 1;
    scopes.push_back(move(global));
}

/************************** 作用域 ***************************/
int SymbolTable::getCurScopeId() const { // 获取当前作用域编号
    return curScopeId;
}

int SymbolTable::enterScope() { // 进入一个新作用域、返回新作用域编号
    Scope scope;
    scope.id = int(scopes.size()) + 1;
    scope.parentId = curScopeId;
    scopes.push_back(move(scope));
    curScopeId = scopes.back().id; // 更新当前作用域的编号
    return curScopeId;
}
void SymbolTable::leaveScope() { // 回到父作用域
    int parentId = scopes[curScopeId - 1].parentId;
    if (parentId == 0) { // 正常分析中进入/退出应配对；退出全局说明内部调用流程出错。
        throw logic_error("[S07] 不能退出全局作用域");
    }
    curScopeId = parentId;
}

/************************* 符号操作 ***************************/
bool SymbolTable::insert(Symbol symbol) { // 在当前作用域加入指定符号
    Scope& scope = scopes[curScopeId - 1];
    if (scope.symbols.find(symbol.name) != scope.symbols.end())
        return false; // 检查当前作用域是否已存在同名符号

    // 完善符号信息
    symbol.scopeId = curScopeId;
    size_t index = symbols.size();
    symbols.push_back(move(symbol));

    // 建立在当前作用域下的符号序列中的名字索引
    scope.symbols.emplace(symbols.back().name, index);
    scope.declOrder.push_back(index);

    return true;
}
const Symbol* SymbolTable::findCurrent(const string& name) const { // 仅在当前作用域中查找对应名字的符号，没有则返回空指针
    const Scope& scope = scopes[curScopeId - 1];
    auto it = scope.symbols.find(name);
    if (it == scope.symbols.end()) return nullptr;
    return &symbols[it->second];
}
const Symbol* SymbolTable::find(const string& name) const { // 从当前作用域逐层向外查找对应名字的符号，没有则返回空指针
    int scopeId = curScopeId;
    while (scopeId != 0) {
        const Scope& scope = scopes[scopeId - 1];
        auto it = scope.symbols.find(name);
        if (it != scope.symbols.end()) return &symbols[it->second];
        scopeId = scope.parentId;
    }
    return nullptr;
}

/********************** 返回语义分析结果 ***********************/
vector<Symbol> SymbolTable::getSymbols() const { // 整个符号表
    vector<Symbol> result;
    result.reserve(symbols.size());
    for (const Scope& scope : scopes) { // 按照作用域顺序加入元素
        for (size_t index : scope.declOrder) {
            result.push_back(symbols[index]);
        }
    }
    return result;
}
