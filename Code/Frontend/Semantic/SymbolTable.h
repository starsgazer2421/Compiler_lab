#pragma once

#include <deque>
#include <string>
#include <vector>

#include "Frontend/Semantic/Symbol.h"

class SymbolTable { // 符号表工具类
public:
    SymbolTable(); // 符号表构造函数，并创建全局作用域 1

    /************************** 作用域 ***************************/
    int getCurScopeId() const; // 获取当前作用域编号

    int enterScope(); // 进入新作用域，返回新编号
    void leaveScope(); // 回到父作用域；已在全局时抛出内部异常

    /************************* 符号操作 ***************************/
    bool insert(Symbol symbol); // 在当前作用域加入指定符号
    const Symbol* findCurrent(const std::string& name) const; // 只在当前作用域查找特定符号
    const Symbol* find(const std::string& name) const; // 从当前作用域向外查找特定符号

    /********************** 返回语义分析结果 ***********************/
    std::vector<Symbol> getSymbols() const; // 返回全部符号的副本

private:
    int curScopeId; // 当前作用域编号，全局为 1，库函数的作用域编号为 0 
    std::vector<Scope> scopes; // 保存所有作用域，编号 id 对应下标 id - 1
    std::deque<Symbol> symbols; // 保存所有符号的实际内容
    /* deque：尾部新增符号不会使已有元素的指针失效（不搬动已有元素），与 vector 不一样 */
};
