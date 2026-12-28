// main.cpp : yc のエントリポイント
#include "pch.h"
#include "compiler.h"
#include "linker.h"
#include "linker_process.h"
#include "text.h"

/// <summary>プログラムの開始位置。</summary>
int wmain(int argc, wchar_t* argv[])
{
	if (argc == 3 && argv[1] == yc::internalLinkOption) return yc::runLinker(yc::toUtf8(argv[2]));

	const std::vector<std::wstring> arguments(argv + (argc > 0 ? 1 : 0), argv + argc);
	return static_cast<int>(yc::run(arguments));
}
