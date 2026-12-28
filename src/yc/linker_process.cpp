// linker_process.cpp : 子プロセス側で行うリンク
// LLVM のヘッダーと windows.h のマクロが衝突するので、pch.h を使わない
#include "linker_process.h"

#include <stdlib.h>

#include "lld/Common/Driver.h"
#include "llvm/Support/raw_ostream.h"

LLD_HAS_DRIVER(coff)

namespace yc {

int runLinker(const std::string& responseFile)
{
	// link.exe 用の環境変数で、結果が変わらないようにする
	_putenv_s("LINK", "");
	_putenv_s("_LINK_", "");

	const std::string argument = "@" + responseFile;
	const char* arguments[] = { "lld-link", argument.c_str() };
	const lld::DriverDef drivers[] = { { lld::WinLink, &lld::coff::link } };
	return lld::lldMain(arguments, llvm::outs(), llvm::errs(), drivers).retCode;
}

} // namespace yc
