// code_generator.h : 構文木から LLVM IR を作る
#pragma once
#include <cstddef>
#include <set>
#include <string>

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
	/// <summary>作る DLL の ABI ID。小文字の UUID。無い場合は空。</summary>
	std::string abiId;
};

/// <summary>デバッグ情報に使う、ソースの情報。</summary>
struct DebugSource {
	/// <summary>絶対パス（UTF-8）。</summary>
	std::string path;
	/// <summary>ファイルの内容。</summary>
	std::string content;
};

/// <summary>ソース 1 つの関数を、モジュールに追加する。</summary>
/// <param name="debugSource">デバッグ情報を付けるソース。付けない場合は nullptr。</param>
void generateSource(llvm::Module& module, const Program& program, size_t sourceIndex, const CodeOptions& options, const DebugSource* debugSource);

/// <summary>EXE の開始位置など、どのプログラムにも必要なものをモジュールに追加する。</summary>
void generateRuntime(llvm::Module& module, const Program& program, const CodeOptions& options);

/// <summary>モジュールが使う DLL の ABI ID の変数を、プログラムから使わなくても必ずインポートするようにする。</summary>
/// <remarks>ABI ID の違う DLL は、変数が見つからないので、Windows が読み込まない。モジュールの内容をすべて追加した後に呼ぶ。</remarks>
/// <returns>モジュールが使う、ABI ID のある DLL の名前（Program::abis のキー）。</returns>
std::set<std::string> importAbis(llvm::Module& module, const Program& program);

} // namespace yc
