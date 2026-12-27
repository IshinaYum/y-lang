package ExternC;
using otherPackage.name;

// line-comment

/*
 * block-comment
 */

import "user32.dll" {
    public func MessageBoxW(hWnd: handle, text: string16, caption: string16, type: uint32): int32;

    // y-lang 側の名前（messageBox）と DLL 内の名前（MessageBoxW）を変える
    public func messageBox(hWnd: handle, text: string16, caption: string16, type: uint32): int32 as "MessageBoxW";
}


import "kernel32.dll" {
    public func GetLastError(): uint32;
    internal func GetModuleHandleW(name: string16): handle;
}


// 関数定義
internal func addInt(a :const int32, b :const int32) :int32 {
	a + b
}

public func hoge(a :const int32, b :const int32, c: int16) :int32 {
	(a + b) * a / c
}

// プロパティの大きい方の値を返す
public func greater(a :uint32, b: uint32): uint32 {
	if ( a > b ){
		a
	} else {
		b
	}
}

public func loopExample01(a: int32, b: int32): int32 {
	var i = 0;
	var ret = 0;
	while(i < a){
		++i;

		if( i == b ) {
			continue;
		}
		ret += 3;
	}
	ret
}

// ループ例2
public func loopExample02(a: int32) {
	var i = 0;
	loop {
		++i;
	} while(i < a);

	i = 0;
	loop {
		++i;
		if(i >= a) break;
	}
}

// ループ例3
public func loopExample03(arg01:int32, arg02:int32): int32 {
	var k: int32 = 0;
	for( var i:int32 = arg01; i < arg02; i += 3) {
		k += i;
	}
	k
}


// プログラム開始位置
public func entrypoint() :int32 {
	const x: int32 = 10;
	const y: int32 = addInt(x, 11);

	messageBox(cast<handle>(0), "メッセージ", "AAAA", 0u32);

	0	// 末尾のセミコロンなしは戻り値
}


