#include "IR/Optimizer/SSA.h"

#include <algorithm>

namespace ir {
namespace {

Operand addressOf(Operand value, int& next, std::vector<Quad>& out) { // 为标量生成取址四元式
    Type type = value.type == Type::Char ? Type::CharAddr : Type::IntAddr;
    auto address = Operand::temp(next++, type);
    out.push_back({Op::Addr, Operand::symbol(value.value, type), {}, address});
    return address;
}

// 仅 main 使用的静态标量在程序入口初始化一次，之后可与普通局部变量一起提升到 SSA。
void localizeGlobals(Module& module) {
    auto main = std::find_if(module.functions.begin(),module.functions.end(),
                             [](const Function& f) { return f.name == "main"; });
    if (main == module.functions.end()) return;

    // 其他函数也可能观察写入，或 main 本身会再次被调用时，保留原有存储方式。
    std::set<int> used, shared;
    int next = 0;
    for (const auto& f : module.functions) {
        for (const auto& q : f.instructions) {
            if (q.op == Op::Call && q.arg1.value == main->symbolId) return;
            if (q.op == Op::Addr) (&f == &*main ? used : shared).insert(q.arg1.value);
            if (&f == &*main && temporary(q.result)) next = std::max(next,q.result.value+1);
        }
    }

    // 保留原符号编号，把静态初值显式写入函数入口，循环回跳不会重新执行初始化。
    std::vector<Quad> init;
    std::vector<Object> retained;
    for (auto& obj : module.staticObjects) {
        if (obj.arrayLength || shared.count(obj.symbolId) || !used.count(obj.symbolId)) {
            retained.push_back(std::move(obj));
            continue;
        }
        const int value = obj.initVals.empty() ? 0 : obj.initVals.front();
        const auto addr = addressOf(Operand::symbol(obj.symbolId,obj.elementType),next,init);
        init.push_back({Op::Store,addr,Operand::immediate(value)});
        obj.storage = Storage::Local;
        obj.initVals.clear();
        main->locals.push_back(std::move(obj));
    }
    module.staticObjects.swap(retained);
    main->instructions.insert(main->instructions.begin(),init.begin(),init.end());
}

void expand(const Function& callee, Function& caller, const Quad& call, std::vector<Quad>& out,
            int& symbol, int& temp, int& label) { // 将被调函数展开到调用点
    std::map<int,Operand> arrays; // 数组形参符号编号 → 实参地址
    std::map<int,int> symbols, temps, labels; // 内联前后的符号、临时值和标签编号映射
    const int exit = label++; // 多个 return 共用一个出口
    const auto begin = out.size() - callee.parameters.size();
    std::vector<Operand> args;
    for (auto i = begin; i < out.size(); ++i) args.push_back(out[i].arg1);
    out.resize(begin); // 移除原调用对应的 Arg，保留之前的实参求值过程
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& p = callee.parameters[i];
        if (p.type == Type::IntAddr || p.type == Type::CharAddr) {
            arrays[p.symbolId] = args[i];
            continue;
        }
        const auto local = Operand::symbol(symbol++, p.type); // 标量形参按值传递，在调用者中另建局部变量
        symbols[p.symbolId] = local.value;
        caller.locals.push_back({local.value, p.name, p.type, Storage::Local, {}, {}});
        const auto address = addressOf(local, temp, out);
        out.push_back({Op::Store, address, args[i]});
    }
    for (auto obj : callee.locals) {
        symbols[obj.symbolId] = symbol;
        obj.symbolId = symbol++;
        caller.locals.push_back(obj);
    }
    Operand result;
    if (temporary(call.result)) {
        const auto local = Operand::symbol(symbol++, call.result.type); // 用同一个局部变量接收各返回路径的结果
        caller.locals.push_back({local.value, "retval", local.type, Storage::Local, {}, {}});
        result = addressOf(local, temp, out);
    }
    auto rename = [&](Operand& a) { // 只重编号被调函数内部的对象，保留外部符号
        if (temporary(a)) {
            if (!temps.count(a.value)) temps[a.value] = temp++;
            a.value = temps.at(a.value);
        } else if (a.kind == OperandKind::Label) {
            if (!labels.count(a.value)) labels[a.value] = label++;
            a.value = labels.at(a.value);
        } else if (a.kind == OperandKind::Symbol) {
            if (arrays.count(a.value)) a = arrays.at(a.value);
            else if (symbols.count(a.value)) a.value = symbols.at(a.value);
        }
    };
    for (auto q : callee.instructions) {
        rename(q.arg1); rename(q.arg2); rename(q.result);
        if (q.op == Op::Return) {
            if (temporary(result)) out.push_back({Op::Store, result, q.arg1});
            out.push_back({Op::Jump, {}, {}, Operand::label(exit)});
        } else out.push_back(q);
    }
    out.push_back({Op::Label, {}, {}, Operand::label(exit)});
    if (temporary(result)) out.push_back({Op::Load, result, {}, call.result});
}

// 只改写无数组形参且直接返回递归调用结果的尾位置。所有实参在更新形参前已求值。
void tailRecursion(Function& f, int& temp, int& label) {
    for (const auto& p : f.parameters) if (p.type != Type::Int && p.type != Type::Char) return;
    for (const auto& obj : f.locals) if (obj.arrayLength) return;
    std::vector<Quad> out;
    const auto start = Operand::label(label++);
    out.push_back({Op::Label, {}, {}, start});
    bool changed = false;
    for (std::size_t i = 0; i < f.instructions.size(); ++i) {
        const auto& q = f.instructions[i];
        if (q.op != Op::Call || q.arg1.value != f.symbolId || i+1 == f.instructions.size() ||
            f.instructions[i+1].op != Op::Return || !same(q.result, f.instructions[i+1].arg1)) {
            out.push_back(q);
            continue;
        }
        const auto begin = out.size() - f.parameters.size();
        std::vector<Operand> args;
        for (auto j = begin; j < out.size(); ++j) args.push_back(out[j].arg1);
        out.resize(begin);
        for (std::size_t j = 0; j < args.size(); ++j) {
            const auto& p = f.parameters[j];
            auto addr = addressOf(Operand::symbol(p.symbolId, p.type), temp, out);
            out.push_back({Op::Store, addr, args[j]});
        }
        out.push_back({Op::Jump, {}, {}, start}); // 用跳回函数开头代替再次调用
        ++i; // 跳过紧跟在 Call 后的 Return
        changed = true;
    }
    if (changed) f.instructions.swap(out);
}

// 对未内联的热点常量实参组合生成有上限的副本，保留原函数处理其他调用。
// 副本沿用原调用约定，入口写入确定的参数。递归边仍调用原函数，避免无限克隆。
void specialize(Module& module, const std::map<int,std::size_t>& indices, int& symbol, std::set<int>& pure) {
    std::map<std::pair<int,std::vector<std::pair<int,int>>>,int> variants;
    std::vector<Function> clones;
    int budget = 600; // 所有特化副本可复制的原始四元式总数
    for (auto& caller : module.functions) {
        auto& code = caller.instructions;
        for (std::size_t i = 0; i < code.size(); ++i) {
            auto& call = code[i];
            if (call.op != Op::Call || call.arg1.value == caller.symbolId || !indices.count(call.arg1.value)) continue;
            const auto& callee = module.functions[indices.at(call.arg1.value)];
            std::vector<std::pair<int,int>> constants; // 常量实参的位置及对应的值
            for (std::size_t j = 0; j < callee.parameters.size(); ++j) {
                const auto arg = code[i-callee.parameters.size()+j].arg1;
                if (immediate(arg)) constants.emplace_back(static_cast<int>(j),arg.value);
            }
            if (constants.empty()) continue;
            const auto key = std::make_pair(callee.symbolId,constants); // 同一函数的相同常量组合共用一个副本
            if (!variants.count(key)) {
                const int cost = static_cast<int>(callee.instructions.size());
                if (cost > budget || cost > 180 || variants.size() >= 8) continue;
                budget -= cost;
                auto clone = callee;
                clone.symbolId = symbol++;
                clone.name += "_specialized_" + std::to_string(clone.symbolId);
                int temp = 0;
                for (const auto& q : clone.instructions) if (temporary(q.result)) temp = std::max(temp,q.result.value+1);
                std::vector<Quad> entry;
                for (auto [position,n] : constants) {
                    const auto& p = clone.parameters[position];
                    auto addr = addressOf(Operand::symbol(p.symbolId,p.type),temp,entry);
                    entry.push_back({Op::Store,addr,Operand::immediate(n)});
                }
                clone.instructions.insert(clone.instructions.begin(),entry.begin(),entry.end());
                variants[key] = clone.symbolId;
                if (pure.count(callee.symbolId)) pure.insert(clone.symbolId);
                clones.push_back(std::move(clone));
            }
            call.arg1.value = variants.at(key);
        }
    }
    for (auto& f : clones) module.functions.push_back(std::move(f)); // 遍历结束后再追加，避免扩容使原函数引用失效
}

} // namespace

std::set<int> optimizeCalls(Module& module) {
    std::map<int,std::size_t> indices; // 函数符号编号 → 在模块中的下标
    std::set<int> pure; // 可能为纯函数的符号编号集合
    int symbol = 0;
    for (const auto& obj : module.staticObjects) symbol = std::max(symbol, obj.symbolId + 1);
    for (std::size_t i = 0; i < module.functions.size(); ++i) {
        const auto& f = module.functions[i];
        indices[f.symbolId] = i;
        symbol = std::max(symbol, f.symbolId + 1);
        bool local = true;
        std::set<int> owned; // 当前函数的形参和局部对象
        for (const auto& p : f.parameters) {
            if (p.type != Type::Int && p.type != Type::Char) local = false;
            owned.insert(p.symbolId);
        }
        for (const auto& obj : f.locals) owned.insert(obj.symbolId);
        for (int id : owned) symbol = std::max(symbol, id+1);
        for (const auto& q : f.instructions) {
            if ((q.op == Op::Addr && !owned.count(q.arg1.value)) || q.op >= Op::ReadInt) local = false;
        }
        if (local) pure.insert(f.symbolId);
    }
    // 将外部读写和 I/O 的影响沿调用图反传，递归调用也迭代至稳定。
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& f : module.functions) {
            for (const auto& q : f.instructions) {
                if (q.op == Op::Call && !pure.count(q.arg1.value) && pure.erase(f.symbolId)) changed = true;
            }
        }
    }
    for (auto& f : module.functions) {
        int temp = 0, label = 0;
        for (const auto& q : f.instructions) {
            if (temporary(q.result)) temp = std::max(temp, q.result.value + 1);
            if (q.op == Op::Label) label = std::max(label, q.result.value + 1);
        }
        tailRecursion(f, temp, label);
        std::vector<Quad> out;
        int budget = 320; // 当前调用者剩余的内联预算，按四元式条数计算
        for (const auto& q : f.instructions) {
            if (q.op == Op::Call && q.arg1.value != f.symbolId && indices.count(q.arg1.value)) {
                const auto& callee = module.functions[indices.at(q.arg1.value)];
                const int cost = static_cast<int>(callee.instructions.size());
                bool constant = false;
                for (int i = 0; i < q.arg2.value; ++i) constant |= immediate(out[out.size()-1-i].arg1);
                // 常量实参允许较大的内联副本，后续 SSA 只在该调用点传播常量。
                bool eligible = cost <= budget && cost <= (constant ? 72 : 36);
                // 只展开无局部数组且不再调用其他函数的函数
                for (const auto& obj : callee.locals) if (obj.arrayLength) eligible = false;
                for (const auto& op : callee.instructions) if (op.op == Op::Call) eligible = false;
                if (eligible) {
                    expand(callee, f, q, out, symbol, temp, label);
                    budget -= cost;
                    continue;
                }
            }
            out.push_back(q);
        }
        f.instructions.swap(out);
    }
    specialize(module,indices,symbol,pure);
    for (auto& f : module.functions) splitArrays(f,symbol);
    localizeGlobals(module);
    return pure;
}

} // namespace ir
