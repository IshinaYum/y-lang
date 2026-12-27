// main.cpp : yc のエントリポイント
#include "pch.h"
#include "compiler.h"

/// <summary>プログラムの開始位置。</summary>
int wmain(int argc, wchar_t* argv[])
{
	const std::vector<std::wstring> arguments(argv + (argc > 0 ? 1 : 0), argv + argc);
	return static_cast<int>(yc::run(arguments));
}
