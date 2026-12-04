#pragma once

// 实验规定的错误类别；枚举值对应 error.txt 中输出的字符，不是 throw 异常编号。
enum class ErrorType : char {
    a = 'a', // Lexer：非法单个 & 或 |：按 && 或 || 恢复处理

    i = 'i', // Parser：缺少分号 ;
    j = 'j', // Parser：缺少右小括号 )
    k = 'k', // Parser：缺少右中括号 ]

    b = 'b', // SemanticAnalyzer：名字在当前作用域重定义
    c = 'c', // SemanticAnalyzer：使用未定义的名字
    d = 'd', // SemanticAnalyzer：函数调用的实参数量与形参数量不匹配
    e = 'e', // SemanticAnalyzer：类型不匹配，包括运算、赋值、传参、返回和符号种类误用等
    f = 'f', // SemanticAnalyzer：void 函数出现带值的 return
    g = 'g', // SemanticAnalyzer：非 void 函数缺少 return
    h = 'h', // SemanticAnalyzer：修改 const 元素
    l = 'l', // SemanticAnalyzer：printf 格式符数量与实参数量不匹配
    m = 'm', // SemanticAnalyzer：break 不在 while/switch 中，或 continue 不在 while 中
    n = 'n'  // SemanticAnalyzer：同一个 switch 中 case 值重复或 default 重复
};

struct CompileError {
    int line;
    ErrorType code;
};
