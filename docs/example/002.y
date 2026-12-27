package MyApplication;

import "user32.dll" {
    internal func DefWindowProc (hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64 as "DefWindowProcW";
    internal func RegisterClassEx(lpWce: handle): uint32 as "RegisterClassExW";
    internal func GetWindowText(hwnd: handle, title: string16, maxCount: int32):int32 as "GetWindowTextW";
    internal func SetWindowText(hwnd: handle, title: string16):uint32 as "SetWindowTextW";
}

// 構造体
internal struct WNDCLASSEXW {
  cbSize: uint32;
  style: uint32;
  lpfnWndProc: handle;
  cbClsExtra: int32;
  cbWndExtra: int32;
  hInstance: handle;
  hIcon: handle;
  hCursor: handle;
  hbrBackground: handle;
  lpszMenuName: string16;
  lpszClassName: string16;
  hIconSm: handle;
}

// 関数ポインタ
internal WNDPROC: func(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64;

// 列挙
public enum TextAlign {
    Left = 1,
    Center,
    Right
}


internal func WndProc(hwnd: handle, msg: uint32, wParam: uint64, lParam: uint64): uint64 {
    DefWindowProc(hwnd, msg, wParam, lParam)
}


// クラス
public class MyWindow {

    // プロパティ
	owner prop hwnd: handle = cast<handle>(0);

    // アクセサを持つプロパティ
    public prop caption: string {
        get {
            // 本来は取得する処理がある
            "caption"
        }
        set {
            // `value`で渡される
            SetWindowText(hwnd, value);
        }
    }

	// コンストラクタ
    public MyWindow() {

    }

	// デストラクタ
    public ~MyWindow() {

    }

    // メソッド
    private method registerClass(hInstance: handle) {
        const wce: WNDCLASSEXW = {
            cbSize = cast<uint32>(sizeof(WNDCLASSEXW)),
            lpfnWndProc = cast<handle>(addressof(WndProc)),   // addressofは関数のアドレスを取得する
            hInstance = hInstance,
        };

        RegisterClassEx(addressof(wce));  // addressofは変数のアドレスも取得できる。引数に対しては使用できない
    }

    // 関数（C#でいうstaticメソッド）
    private func myFunc(): int32 {
        100
    }
}

// インタフェース
public interface IDummy {
    method hoge (): int32;
    method foo (): bool;
}

// インタフェースを実装したクラス
public class DummyClass: IDummy {
    public method hoge (): int32{
        1000
    }

    public method foo (): bool {
        true
    }
}
