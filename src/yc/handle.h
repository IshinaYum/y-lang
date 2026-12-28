// handle.h : Windows のハンドルの所有
#pragma once
#include <memory>

#include <windows.h>

namespace yc {

/// <summary>CloseHandle で閉じる削除子。</summary>
struct HandleCloser {
	/// <summary>unique_ptr で使うハンドルの型。</summary>
	using pointer = HANDLE;

	/// <summary>ハンドルを閉じる。</summary>
	void operator()(HANDLE handle) const noexcept
	{
		CloseHandle(handle);
	}
};

/// <summary>ハンドルを所有する。</summary>
using UniqueHandle = std::unique_ptr<HANDLE, HandleCloser>;

} // namespace yc
