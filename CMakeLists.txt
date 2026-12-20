cmake_minimum_required(VERSION 3.16) 

project(Compiler LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(Compiler
    Code/Compiler.cpp
    Code/Frontend/Token.cpp
    Code/Frontend/Lexer/Lexer.cpp
    Code/Frontend/Parser/Parser.cpp
    Code/Frontend/Semantic/SymbolTable.cpp
    Code/Frontend/Semantic/SemanticAnalyzer.cpp
    Code/IR/Optimizer/IROptimizer.cpp
    Code/IR/Optimizer/ControlFlowGraph.cpp
    Code/IR/Optimizer/DataFlow.cpp
    Code/IR/Optimizer/SSA.cpp
    Code/IR/Optimizer/ValueNumbering.cpp
    Code/IR/Optimizer/Loops.cpp
    Code/IR/Optimizer/Memory.cpp
    Code/IR/Optimizer/Dominance.cpp
    Code/IR/Optimizer/Calls.cpp
    Code/IR/Generator/ConstEvaluator.cpp
    Code/IR/Generator/IRGenerator.cpp
    Code/IR/Writer/IRWriter.cpp
    Code/Backend/MIPS/FrameLayout.cpp
    Code/Backend/MIPS/RegisterPool.cpp
    Code/Backend/MIPS/RegisterAllocator.cpp
    Code/Backend/MIPS/Arithmetic.cpp
    Code/Backend/MIPS/MipsGenerator.cpp
    Code/Output/OutputWriter.cpp
)

target_include_directories(Compiler PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Code
)

# 中文源码和异常消息统一使用 UTF-8；终端也需使用相同编码
if(MSVC)
    target_compile_options(Compiler PRIVATE /utf-8)
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(Compiler PRIVATE -finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()

# 编译命令：
# cmake -B build -S . -G Ninja   生成构建文件
# cmake --build build            执行编译
# ./build/Compiler               运行
# 
# 输入文件 testfile.txt 放在 Code 目录外侧 
