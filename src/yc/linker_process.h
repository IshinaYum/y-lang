// linker_process.h : 子プロセス側で行うリンク
#pragma once
#include <string>

namespace yc {

/// <summary>組み込んだ LLD でリンクする。</summary>
/// <remarks>LLD は、失敗したときにプロセスを終了させる場合があるので、リンク専用の子プロセスだけで呼び出す。</remarks>
/// <param name="responseFile">リンクの引数を書いたファイルのパス（UTF-8）。</param>
/// <returns>プロセスの終了コード。成功した場合は 0。</returns>
int runLinker(const std::string& responseFile);

} // namespace yc
