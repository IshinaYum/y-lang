// code_generator.h : 構文木から LLVM IR を作る
#pragma once
#include <cstddef>

#include "program.h"

namespace llvm {
class Module;
}

namespace yc {

/// <summary>コード生成の指定。</summary>
struct CodeOptions {
	/// <summary>DLL を作る場合は true。public の関数をエクスポートする。</summary>
	bool isDll = false;
	/// <summary>コンパイル単位全体を 1 つのモジュールに入れる場合は true。エクスポートしない関数を外から見えなくする。</summary>
	bool isWholeProgram = false;
};

/// <summary>ソース 1 つの関数を、モジュールに追加する。</summary>
void generateSource(llvm::Module& module, const Program& program, size_t sourceIndex, const CodeOptions& options);

/// <summary>EXE の開始位置など、どのプログラムにも必要なものをモジュールに追加する。</summary>
void generateRuntime(llvm::Module& module, const Program& program, const CodeOptions& options);

} // namespace yc
