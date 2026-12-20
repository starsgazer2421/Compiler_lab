#pragma once

#include <optional>
#include <string>
#include <vector>

namespace ir {

enum class Type { // 操作数 value 的类型
    Int, // 整数值
    Char, // 字符值
    IntAddr, // 指向整数的地址
    CharAddr, // 指向字符的地址
    Void // 无值类型（void 函数、标签等）
};

enum class OperandKind { // 操作数类型
    None, // 空位置 {}
    Immediate, // 立即数，直接使用该常量
    Symbol, // 符号，指向特定 id 的符号
    Temporary, // 临时数，类似临时的寄存器
    Label, // 标签，指向代码位置
    String // 字符串，类似字符串首地址
};

struct Operand { // 操作数
    OperandKind kind = OperandKind::None; // 操作数类型
    Type type = Type::Void; // 操作数 value 的类型
    int value = 0;

    // 构造函数（五种不同 kind）
    static Operand immediate(int value, Type type = Type::Int) { // 构造函数（立即数）
        return {OperandKind::Immediate, type, value};
    }
    static Operand symbol(int id, Type type = Type::Void) { // 构造函数（符号）
        return {OperandKind::Symbol, type, id};
    }
    static Operand temp(int id, Type type) { // 构造函数（临时数）
        return {OperandKind::Temporary, type, id};
    }
    static Operand label(int id) { // 构造函数（标签）
        return {OperandKind::Label, Type::Void, id}; 
    }
    static Operand string(int id) { // 构造函数（字符串）
        return {OperandKind::String, Type::CharAddr, id}; 
    }
};

enum class Op { // 操作码
    Copy, // 复制一个值
    Add, // 加法 +
    Sub, // 减法 -
    Mul, // 乘法 ×
    Div, // 除法 ÷
    Mod, // 取余 %
    Neg, // 对单个值取负
    Not, // 逻辑非，输入为零时得到 1，否则得到 0
    ToInt, // 转为整数
    ToChar, // 转为字符，保留低 8 位

    Eq, // 等于 =
    Ne, // 不等于 ≠
    Lt, // 小于 <
    Le, // 小于等于 ≤
    Gt, // 大于 > 
    Ge, // 大于等于 ≥

    Addr, // 获取对象的地址
    IndexAddr, // 根据数组基址和元素下标计算元素地址
    Load, // 从指定地址读取一个值
    Store, // 将一个值写入指定地址

    Label, // 标记一个可跳转到的指令位置
    Jump, // 无条件跳转到指定标签
    Branch, // 条件非零时跳转，为零时继续执行下一条

    Arg, // 为接下来的调用传递一个已算好的实参
    Call, // 调用函数，记录实参数量和可选的返回值位置
    Return, // 从当前函数返回，可以附带返回值

    ReadInt, // 读取一个整数并保存到结果位置
    ReadChar, // 读取一个字符并保存到结果位置
    ReadString, // 根据缓冲区地址和长度读取字符串
    PrintInt, // 输出一个整数
    PrintChar, // 输出一个字符
    PrintString // 根据字符地址输出字符串
};

struct Quad { // 四元式
    Op op;
    Operand arg1{};
    Operand arg2{};
    Operand result{};
    int byteOffset = 0; // 最终选指时，Load、Store 可直接携带相对基址的字节偏移
};

enum class Storage { // 对象的存储级别
    Global, // 全局变量
    StaticLocal, // 作用域内 static 变量
    Local // 作用域内普通局部变量
};

struct Object { // 对象的信息
    int symbolId; // 对应符号的 id
    std::string name; // 对应符号的名字
    Type elementType; // Int 或 Char
    Storage storage; // 存储类别
    std::optional<int> arrayLength; // 标量没有数组长度
    std::vector<int> initVals; // global 和 static 变量的初值
};

struct Parameter { // 形参信息
    int symbolId; // 对应符号的 id
    std::string name; // 对应符号的名字
    Type type; // 形参类型（数组形参使用 _Addr）
};

struct Function { // 函数定义的信息
    int symbolId; // 函数名对应符号的 id
    std::string name; // 函数名
    Type returnType; // 返回类型
    std::vector<Parameter> parameters; // 形参表
    std::vector<Object> locals; // 保存函数内部的所有对象
    std::vector<Quad> instructions; // 保存函数内容（四元式列表）
};

struct Module { // 保存整个 IR 内容
    std::vector<Object> staticObjects; // 保存 global 与 static 对象
    std::vector<std::string> strings; // 保存用于输出的固定文本
    std::vector<Function> functions; // 保存所有函数
};

} // namespace ir
