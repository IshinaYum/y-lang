package system.text;

import "kernel32.dll" {
    internal func RtlMoveMemory(to: handle, from: handle, size: uint64);
}

// 文字列を繰り返しつなぐためのクラス（docs/specs/library.md）。
// 公開した後で大きさを変えられないので、プロパティは加えない。状態は、すべて StringBuilder16Impl に置く
public class StringBuilder16 {
    private prop $impl: StringBuilder16Impl;

    // 空の状態で作る
    public StringBuilder16() {
        impl = new();
    }

    // 今の長さ。単位は char16
    public prop length: int64 {
        get { impl.length }
    }

    // 末尾に文字列を加える。null は "" と同じ
    public method append(text: string16) {
        impl.append(text.handle, text.length);
    }

    // 末尾に文字を 1 つ加える
    public method appendChar(c: char16) {
        impl.appendChar(c);
    }

    // 空の状態に戻す
    public method clear() {
        impl.length = 0i64;
    }

    // 今の内容の文字列を作る。内容は残る
    public method $toString(): string16 {
        impl.$toString()
    }
}

// StringBuilder16 の実装。DLL の外からは使えないので、自由に変えられる
internal class StringBuilder16Impl {
    private prop $buffer: char16[] = new(16); // 先頭の length 文字が内容
    internal prop length: int64 = 0i64;

    // アドレスから、指定した長さの文字を加える
    internal method append(address: handle, count: int64) {
        if (count == 0i64) { return; }
        reserve(count);
        RtlMoveMemory(cast<handle>(cast<int64>(buffer.handle) + length * 2i64), address, cast<uint64>(count) * 2u64);
        length += count;
    }

    // 文字を 1 つ加える
    internal method appendChar(c: char16) {
        reserve(1i64);
        buffer[length] = c;
        ++length;
    }

    // 内容の文字列を作る
    internal method $toString(): string16 {
        new(buffer.handle, length)
    }

    // 指定した数の文字を加えられる大きさにする。メモリを確保できない場合は、内容を変えずに例外を送出する
    private method reserve(count: int64) {
        const needed = length + count;
        if (needed <= buffer.length) { return; }
        const doubled = buffer.length * 2i64;
        var $larger: char16[] = new(if (needed > doubled) needed else doubled);
        RtlMoveMemory(larger.handle, buffer.handle, cast<uint64>(length) * 2u64);
        buffer = $larger;
    }
}
