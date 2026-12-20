#include "IR/Optimizer/IROptimizer.h"
#include "IR/Optimizer/SSA.h"

#include <algorithm>
#include <utility>

namespace ir {
namespace {

// 循环头原来每轮执行一次条件分支和一次回跳。把判断放到循环体后，首次先跳到判断处。
void rotateLoops(Function& function) {
    auto& code = function.instructions;
    std::map<int,std::size_t> labels;
    for (std::size_t i = 0; i < code.size(); ++i) {
        if (code[i].op == Op::Label) labels[code[i].result.value] = i;
    }

    // 只移动“比较、分支、跳到出口”这一种布局。入口仍执行判断，保留零次迭代语义。
    // 倒序先处理内层，移动的区间长度不变，外层出口的下标仍然有效。
    for (std::size_t i = code.size(); i-- > 0;) {
        if (i + 6 >= code.size()) continue;
        if (code[i].op != Op::Label || code[i+1].op < Op::Eq || code[i+1].op > Op::Ge ||
            code[i+2].op != Op::Branch || !same(code[i+1].result,code[i+2].arg1) ||
            code[i+3].op != Op::Jump || code[i+4].op != Op::Label ||
            !same(code[i+2].result,code[i+4].result)) continue;
        const auto exit = labels.at(code[i+3].result.value);
        if (exit < i+6 || code[exit].op != Op::Label || !same(code[exit].result,code[i+3].result) ||
            code[exit-1].op != Op::Jump || !same(code[exit-1].result,code[i].result)) {
            continue; // 循环体末尾不是返回当前判断点的跳转
        }

        // 复用原回跳作为入口跳转。条件为假时顺序进入出口，无需额外的 j。
        const Quad label = code[i], compare = code[i+1], branch = code[i+2];
        code[i] = code[exit-1];
        std::move(code.begin()+i+4,code.begin()+exit-1,code.begin()+i+1);
        code[exit-4] = label;
        code[exit-3] = compare;
        code[exit-2] = branch;
        code[exit-1] = {Op::Jump, {}, {}, code[exit].result};
    }
}

// 消除并行复制展开后的中转值，例如 t = i + 1、i = t 合成 i = i + 1。
void mergeCopies(Function& function) {
    auto& code = function.instructions;
    std::map<int,int> uses, defs;
    for (const auto& q : code) {
        if (temporary(q.result)) ++defs[q.result.value];
        for (auto a : {q.arg1,q.arg2}) if (temporary(a)) ++uses[a.value];
    }

    // 只在同一基本块内回看。目的值在两条指令之间被读写时，不能提前覆盖。
    const ControlFlowGraph cfg(function);
    std::vector<bool> removed(code.size());
    for (const auto& block : cfg.blocks) {
        std::map<int,std::size_t> last;
        for (auto i = block.begin; i < block.end; ++i) {
            const auto& q = code[i];
            if (q.op == Op::Copy && temporary(q.arg1) && q.arg1.type == q.result.type &&
                uses[q.arg1.value] == 1 && defs[q.arg1.value] == 1 && last.count(q.arg1.value)) {
                const auto pos = last.at(q.arg1.value);
                auto& producer = code[pos];
                if (!removed[pos] && same(producer.result,q.arg1) && producer.op <= Op::Load &&
                    producer.op != Op::Addr && producer.op != Op::Div && producer.op != Op::Mod &&
                    !same(q.arg1,q.result) &&
                    (!last.count(q.result.value) || last.at(q.result.value) <= pos)) {
                    // 商和余数可能共用一次除法，保留它们的原操作数和结果位置。
                    producer.result = q.result;
                    removed[i] = true;
                }
            }
            for (auto a : {q.arg1,q.arg2,q.result}) {
                if (temporary(a)) last[a.value] = i;
            }
        }
    }

    std::size_t kept = 0;
    for (std::size_t i = 0; i < code.size(); ++i) {
        if (!removed[i]) code[kept++] = code[i];
    }
    code.resize(kept);
}

} // namespace

std::vector<FunctionFlow> IROptimizer::optimize(Module& module) {
    std::vector<FunctionFlow> result;
    result.reserve(module.functions.size());
    foldReadOnlyGlobals(module); // 将只读静态标量替换为初值
    const auto pure = optimizeCalls(module); // 处理函数调用，记录纯函数的符号编号
    int budget = 2000000; // 整个模块的编译期循环求值上限，按执行的基本块、四元式和 φ 数量计
    for (auto& function : module.functions) {
        SSA graph(function); // 将可跟踪的标量提升到 SSA
        graph.simplify(pure); // 常量传播、公共子表达式消除和死代码删除
        graph.forwardMemory(pure); // 复用已知的内存值，删除被覆盖的写入
        graph.simplify(pure); // 消去 Load 改写后产生的多余复制
        // 内层消去后重新传播常量，最多处理四层，避免反复展开同一循环。
        for (int round = 0; round < 4 && graph.optimizeLoops(budget,false,pure); ++round)
            graph.simplify(pure);
        graph.optimizeLoops(budget,true,pure); // 仅对剩余循环做强度削弱和展开
        graph.simplify(pure); // 化简展开后新增的表达式
        if (graph.reuseLoads(pure)) graph.simplify(pure); // 传播动态地址上已知的值
        graph.sinkExpressions(); // 将计算移到使用它的分支
        graph.foldOffsets(); // 合并地址后按实际基址重新计算活跃信息
        graph.lower(function); // 消去 φ，恢复四元式序列
        mergeCopies(function);

        // 数组形参传递的是不变的首地址，入口只读一次，之后按普通临时值分配寄存器。
        std::map<int,Operand> arrays;
        std::vector<Quad> incoming;
        for (const auto& param : function.parameters) {
            if (param.type == Type::IntAddr || param.type == Type::CharAddr)
                arrays.emplace(param.symbolId,Operand{});
        }
        if (!arrays.empty()) {
            for (auto& q : function.instructions) {
                for (auto* arg : {&q.arg1,&q.arg2}) {
                    if (arg->kind != OperandKind::Symbol || !arrays.count(arg->value)) continue;
                    auto& address = arrays.at(arg->value);
                    if (!temporary(address)) {
                        address = graph.temp(arg->type);
                        incoming.push_back({Op::Copy,*arg,{},address});
                    }
                    *arg = address;
                }
            }
            function.instructions.insert(function.instructions.begin(),incoming.begin(),incoming.end());
        }
        rotateLoops(function);
        simplifyJumps(function);
        // 指令位置和跳转关系已改变，重新建图供后端分配寄存器
        ControlFlowGraph cfg(function);
        DataFlow flow(function, cfg);
        result.push_back({std::move(cfg.blocks), std::move(flow.instructions)});
    }
    return result;
}

} // namespace ir
