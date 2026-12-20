#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "IR/IR.h"

namespace mips {

struct RegisterAllocator;

class FrameLayout { // 在编译时算出一个函数的栈帧布局（栈空间大小、各个偏移位置的含义）
public:
    static constexpr std::size_t registerArgumentCount = 4; // 规定前四个实参走 $a0~$a3

    explicit FrameLayout(const ir::Function& function, const RegisterAllocator* allocation = nullptr); // 构造函数

    const char* base() const { return saveFp ? "$fp" : "$sp"; } // 栈顶固定时直接作为寻址基址
    int size() const { return frameSize; } // 栈空间大小
    int savedFpOffset() const { return frameSize - 4 * (1 + saveRa); } // 保存旧 $fp
    int savedRaOffset() const { return frameSize - 4; } // 保存返回地址，仅在 saveRa 为真时使用
    int savedRegisterOffset(int color) const { return frameSize - 4 * (1 + saveFp + saveRa + color); } // 保存使用的 $s 寄存器
    std::optional<int> localOffset(int symbolId) const; // 按符号 id 查询偏移量
    int tempOffset(int id) const { return temporaries.at(id); } // 按 IR 临时值编号查询临时槽的偏移
    
    static int outgoingArgOffset(std::size_t position) { // 第k个（从0开始）参数的栈帧偏移
        return static_cast<int>((position - registerArgumentCount) * 4);
    }
    int incomingArgOffset(std::size_t position) const { // 第k个（从0开始）参数的实际读取位置
        return frameSize + outgoingArgOffset(position);
    }

private:
    int frameSize; // 栈空间大小
    bool saveFp; // 关闭优化时使用独立帧指针
    bool saveRa; // 非叶函数必须保存返回地址
    std::unordered_map<int, int> locals; // 形参和局部对象（符号 id → 偏移量）
    std::unordered_map<int, int> temporaries; // 该函数的临时值（IR 临时值编号 → 偏移量）
};

int elementSize(ir::Type type); // char 为 1 字节，int 为 4 字节
std::int64_t objectSize(const ir::Object& object); // 计算对象大小（字节量）

} // namespace mips
