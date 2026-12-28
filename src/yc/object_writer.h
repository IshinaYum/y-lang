// object_writer.h : 最適化と、オブジェクトファイル・インポートライブラリの出力
#pragma once
#include <memory>
#include <set>
#include <string>

namespace llvm {
class Module;
}

namespace yc {

/// <summary>1 つのオブジェクトファイルになる LLVM のモジュール。</summary>
class ObjectModule {
public:
	/// <summary>空のモジュールを作る。</summary>
	/// <param name="optimize">最適化する場合は true（-O2）。</param>
	explicit ObjectModule(bool optimize);
	/// <summary>解放する。</summary>
	~ObjectModule();

	ObjectModule(const ObjectModule&) = delete;
	ObjectModule& operator=(const ObjectModule&) = delete;

	/// <summary>関数などを追加するモジュールを返す。</summary>
	llvm::Module& module() noexcept;

	/// <summary>モジュールの内容と、出力に影響する指定から求めたハッシュ値を返す。</summary>
	/// <remarks>モジュールに誤りがある場合は FatalError を投げる。compile より前に呼ぶ。</remarks>
	/// <returns>32 桁の 16 進数（小文字）。</returns>
	std::string fingerprint() const;

	/// <summary>最適化と機械語の生成を行い、オブジェクトファイルの内容を返す。1 回だけ呼べる。</summary>
	std::string compile();

private:
	/// <summary>LLVM のオブジェクト。</summary>
	struct Implementation;
	std::unique_ptr<Implementation> implementation_;
};

/// <summary>DLL の関数を Program::importSymbol の名前で呼び出すための、インポートライブラリを書く。</summary>
/// <param name="library">DLL の名前。</param>
/// <param name="functions">DLL 内の関数の名前。</param>
/// <param name="path">出力するファイルのパス（UTF-8）。</param>
void writeImportLibrary(const std::string& library, const std::set<std::string>& functions, const std::string& path);

} // namespace yc
