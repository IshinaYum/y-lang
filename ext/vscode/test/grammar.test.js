/**
 * TextMate 文法のテスト。
 * VSCode に入っている TextMate エンジンを使うため、Code.exe を Node.js として起動し直して実行する。
 */
"use strict";
const assert = require("node:assert");
const childProcess = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");

/** 拡張機能のフォルダ */
const extensionRoot = path.join(__dirname, "..");
/** リポジトリのルート */
const repositoryRoot = path.join(extensionRoot, "..", "..");

/** インストール済みの Code.exe のパスを返す。見つからない場合は例外を投げる。 */
function findVSCode() {
    const candidates = [
        process.env.VSCODE_EXE,
        path.join(process.env.LOCALAPPDATA ?? "", "Programs", "Microsoft VS Code", "Code.exe"),
        path.join(process.env.ProgramFiles ?? "", "Microsoft VS Code", "Code.exe"),
    ];
    const found = candidates.find((file) => file && fs.existsSync(file));
    if (!found) {
        throw new Error("Code.exe が見つかりません。環境変数 VSCODE_EXE にパスを指定してください。");
    }
    return found;
}

/** Code.exe に対応する node_modules.asar のパスを返す。 */
function findModules() {
    const root = path.dirname(process.execPath);
    const folders = [root, ...fs.readdirSync(root).map((name) => path.join(root, name))];
    const found = folders
        .map((folder) => path.join(folder, "resources", "app", "node_modules.asar"))
        .filter((file) => fs.existsSync(file));
    if (found.length === 0) {
        throw new Error("VSCode の node_modules.asar が見つかりません。");
    }
    return found[0];
}

/** 文法を読み込む。 */
async function loadGrammar() {
    const modules = findModules();
    const textmate = require(path.join(modules, "vscode-textmate"));
    const oniguruma = require(path.join(modules, "vscode-oniguruma"));
    const wasm = fs.readFileSync(path.join(`${modules}.unpacked`, "vscode-oniguruma", "release", "onig.wasm"));
    await oniguruma.loadWASM(wasm);
    const file = path.join(extensionRoot, "syntaxes", "y-lang.tmLanguage.json");
    const registry = new textmate.Registry({
        onigLib: Promise.resolve({
            createOnigScanner: (patterns) => new oniguruma.OnigScanner(patterns),
            createOnigString: (text) => new oniguruma.OnigString(text),
        }),
        loadGrammar: async () => textmate.parseRawGrammar(fs.readFileSync(file, "utf8"), file),
    });
    return { grammar: await registry.loadGrammar("source.y-lang"), initial: textmate.INITIAL };
}

/** ソースを分類し、空白以外のトークンを { text, scope, line } の配列で返す。scope は最も内側のスコープ。 */
function tokenize({ grammar, initial }, source) {
    let stack = initial;
    const result = [];
    source.split(/\r?\n/).forEach((text, index) => {
        const tokenized = grammar.tokenizeLine(text, stack);
        stack = tokenized.ruleStack;
        for (const token of tokenized.tokens) {
            const part = text.slice(token.startIndex, token.endIndex);
            if (part.trim() !== "") {
                result.push({ text: part.trim(), scope: token.scopes.at(-1).replace(/\.y-lang$/, ""), line: index + 1 });
            }
        }
    });
    return result;
}

/** [ソース, 調べる文字列, 期待するスコープ] の一覧 */
const cases = [
    // コメント
    ["a // if", "// if", "comment.line.double-slash"],
    ["/* a\nif */ b", "if", "comment.block"],
    ["/* a /* b */ c", "c", "variable.other"],
    ["\"// a\" b", "// a", "string.quoted.double"],
    // 整数リテラル
    ["300", "300", "constant.numeric.integer"],
    ["300i64", "300i64", "constant.numeric.integer"],
    ["0u32", "0u32", "constant.numeric.integer"],
    ["0xffu8", "0xffu8", "constant.numeric.integer"],
    ["0b101010i16", "0b101010i16", "constant.numeric.integer"],
    ["0Xff", "0Xff", "invalid.illegal.numeric"],
    ["0B101", "0B101", "invalid.illegal.numeric"],
    ["0xAB", "0xAB", "invalid.illegal.numeric"],
    ["0b102", "0b102", "invalid.illegal.numeric"],
    ["0x;", "0x", "invalid.illegal.numeric"],
    ["0b;", "0b", "invalid.illegal.numeric"],
    ["1000abc", "1000abc", "invalid.illegal.numeric"],
    // 浮動小数リテラル
    ["123.;", "123.", "constant.numeric.float"],
    ["1.25e-4", "1.25e-4", "constant.numeric.float"],
    ["3.14f32", "3.14f32", "constant.numeric.float"],
    ["1e10", "1e10", "constant.numeric.float"],
    ["300f32", "300f32", "constant.numeric.float"],
    ["1.25E-4", "1.25E", "invalid.illegal.numeric"],
    ["123.ToString()", "123", "constant.numeric.integer"],
    ["123.ToString()", "ToString", "entity.name.function.call"],
    // 文字列リテラル
    ["\"abc\"u8", "u8", "storage.type.string"],
    ["\"a\\\"b\" c", "\\\"", "constant.character.escape"],
    ["\"a\\\"b\" c", "c", "variable.other"],
    ["\"\\u{1F600}\"", "\\u{1F600}", "constant.character.escape"],
    ["\"\\u3042\"", "\\u3042", "constant.character.escape"],
    ["\"\\u304\"", "\\u", "invalid.illegal.escape"],
    ["\"\\x41\"", "\\x", "invalid.illegal.escape"],
    ["\"line1\\\nline2\" a", "line2", "string.quoted.double"],
    ["\"line1\\\nline2\" a", "a", "variable.other"],
    ["\"abc\nvar", "var", "storage.type"],
    ["\"abc\\\\\nvar", "var", "storage.type"],
    // 文字リテラル
    ["'a' b", "a", "string.quoted.single"],
    ["'a' b", "b", "variable.other"],
    ["'a'u16 b", "u16", "storage.type.string"],
    ["'\\'' b", "\\'", "constant.character.escape"],
    ["'\\'' b", "b", "variable.other"],
    ["'\"' b", "b", "variable.other"],
    ["\"'\" b", "b", "variable.other"],
    ["'\\u{1F600}'", "\\u{1F600}", "constant.character.escape"],
    ["'\\x'", "\\x", "invalid.illegal.escape"],
    ["'a\nvar", "var", "storage.type"],
    // 宣言・型・呼び出し
    ["func addInt(", "addInt", "entity.name.function"],
    ["class myClass {", "myClass", "entity.name.type"],
    ["package example.my.name;", "example.my.name", "entity.name.namespace"],
    ["a :const int32", "const", "storage.modifier"],
    ["a :const int32", "int32", "support.type.primitive"],
    ["obj: myClass = new()", "myClass", "entity.name.type"],
    ["a: const myClass", "myClass", "entity.name.type"],
    ["cast<handle>(0)", "handle", "support.type.primitive"],
    ["cast<myType>(0)", "myType", "entity.name.type"],
    ["a: array<$myClass>", "array", "support.type.primitive"],
    ["a: array<$myClass>", "$", "keyword.operator.other"],
    ["a: array<$myClass>", "myClass", "entity.name.type"],
    ["a: const array<const my.point> = b", "my.point", "entity.name.type"],
    ["a: array<const int32>", "const", "storage.modifier"],
    ["a: array<const int32>", "int32", "support.type.primitive"],
    ["a: int32[]", "int32", "support.type.primitive"],
    // 例外処理
    ["throw<myError> new()", "throw", "keyword.control"],
    ["throw<myError> new()", "<", "punctuation.definition.typeparameters"],
    ["throw<myError> new()", "myError", "entity.name.type"],
    ["throw<myError> new()", "new", "keyword.operator.word"],
    ["throw<system.Exception> new()", "system.Exception", "entity.name.type"],
    ["throw $e;", "e", "variable.other"],
    ["try { } catch ($e: my.error) { }", "catch", "keyword.control"],
    ["try { } catch ($e: my.error) { }", "$", "keyword.operator.other"],
    ["try { } catch ($e: my.error) { }", "my.error", "entity.name.type"],
    ["try { } finally { }", "finally", "keyword.control"],
    // COM インタフェース
    ["public com interface IExample iid \"12345678-1234-1234-1234-123456789abc\" {", "com", "storage.type"],
    ["public com interface IExample iid \"12345678-1234-1234-1234-123456789abc\" {", "interface", "storage.type"],
    ["public com interface IExample iid \"12345678-1234-1234-1234-123456789abc\" {", "IExample", "entity.name.type"],
    ["public com interface IExample iid \"12345678-1234-1234-1234-123456789abc\" {", "iid", "storage.modifier"],
    ["public com interface IExample iid \"12345678-1234-1234-1234-123456789abc\" {", "12345678-1234-1234-1234-123456789abc", "string.quoted.double"],
    ["internal WNDPROC: func(hwnd: handle, next: NEXT?): uint64;", "internal", "storage.modifier"],
    ["internal WNDPROC: func(hwnd: handle, next: NEXT?): uint64;", "WNDPROC", "entity.name.type"],
    ["internal WNDPROC: func(hwnd: handle, next: NEXT?): uint64;", "func", "storage.type"],
    ["internal WNDPROC: func(hwnd: handle, next: NEXT?): uint64;", "hwnd", "variable.other"],
    ["internal WNDPROC: func(hwnd: handle, next: NEXT?): uint64;", "NEXT", "entity.name.type"],
    ["internal func f(p: WNDPROC?): uint64 {", "WNDPROC", "entity.name.type"],
    ["const q = cast<WNDPROC?>(address);", "WNDPROC", "entity.name.type"],
    ["com interface IExample\n    iid \"a\"", "iid", "storage.modifier"],
    ["com interface IExample iid\n    \"a\"", "iid", "storage.modifier"],
    ["com.adopt<IExample>(raw)", "com", "keyword.operator.word"],
    ["com.adopt<IExample>(raw)", "adopt", "entity.name.function.call"],
    ["com.adopt<IExample>(raw)", "<", "punctuation.definition.typeparameters"],
    ["com.adopt<my.IExample>(raw)", "my.IExample", "entity.name.type"],
    ["$a: IOther? = com.addRef<IOther>(b)", "addRef", "entity.name.function.call"],
    ["com.borrow<IExample>(raw)", "borrow", "entity.name.function.call"],
    ["com.iid<IExample>()", "iid", "entity.name.function.call"],
    ["com.query<IOther>(a, addressof(raw))", "IOther", "entity.name.type"],
    ["com.pointer(a)", "com", "keyword.operator.word"],
    ["com.pointer(a)", "pointer", "entity.name.function.call"],
    // com と iid は、ほかの場所では普通の名前
    ["com = 1", "com", "variable.other"],
    ["iid = 1", "iid", "variable.other"],
    ["com.value", "com", "variable.other"],
    ["com.adopt < a", "com", "variable.other"],
    ["a.com.pointer(b)", "com", "variable.other"],
    ["using com.example;", "com.example", "entity.name.namespace"],
    // null を許す型と、null の判定
    ["a: myClass? = null", "myClass", "entity.name.type"],
    ["a: myClass? = null", "?", "keyword.operator.other"],
    ["a: myClass? = null", "null", "constant.language"],
    ["a: int32[]?", "?", "keyword.operator.other"],
    ["a: array<$myClass?>", "myClass", "entity.name.type"],
    ["a: array<$myClass?>", "?", "keyword.operator.other"],
    ["a: array<const $my.point?>? = b", "my.point", "entity.name.type"],
    ["cast<myType?>(b)", "myType", "entity.name.type"],
    ["cast<myType?>(b)", "?", "keyword.operator.other"],
    ["sizeof(myType?)", "myType", "entity.name.type"],
    ["if (foo is null)", "is", "keyword.operator.word"],
    ["if (foo is null)", "null", "constant.language"],
    ["if (foo is not null)", "not", "keyword.operator.word"],
    ["a: myPoint[] = b", "myPoint", "entity.name.type"],
    ["a[i].length", "length", "variable.other"],
    ["f(buff.handle)", "handle", "variable.other"],
    ["a: handle = b", "handle", "support.type.primitive"],
    ["sizeof(myType)", "sizeof", "keyword.operator.word"],
    ["sizeof(myType)", "myType", "entity.name.type"],
    ["sizeof(int32)", "sizeof", "keyword.operator.word"],
    ["sizeof(int32)", "int32", "support.type.primitive"],
    ["addressof(WndProc)", "addressof", "keyword.operator.word"],
    ["addressof(WndProc)", "WndProc", "variable.other"],
    ["addInt(x)", "addInt", "entity.name.function.call"],
    ["if (a)", "if", "keyword.control"],
    ["iffy", "iffy", "variable.other"],
    // 演算子
    ["a ^^= b", "^^=", "keyword.operator.assignment"],
    ["a %= b", "%=", "keyword.operator.assignment"],
    ["a <<= 3u8", "<<=", "keyword.operator.assignment"],
    ["a >>= 3u8", ">>=", "keyword.operator.assignment"],
    ["a % b", "%", "keyword.operator.arithmetic"],
    ["a[2] $$ b", "$$", "keyword.operator.assignment"],
    ["a << 3u8", "<<", "keyword.operator.shift"],
    ["a == b", "==", "keyword.operator.comparison"],
    ["a && b", "&&", "keyword.operator.logical"],
    ["++i", "++", "keyword.operator.increment"],
    ["$o.p", "$", "keyword.operator.other"],
];

/** テストを実行し、失敗した件数を返す。 */
async function run() {
    const loaded = await loadGrammar();
    let passed = 0;
    let failed = 0;
    /** 1 件のテストを実行して結果を数える。 */
    const test = (name, body) => {
        try {
            body();
            passed++;
        } catch (error) {
            failed++;
            console.error(`失敗: ${name}\n${error.message}\n`);
        }
    };

    for (const [source, text, scope] of cases) {
        test(JSON.stringify(source), () => {
            const tokens = tokenize(loaded, source);
            assert.ok(tokens.some((token) => token.text === text && token.scope === scope),
                `${text} が ${scope} になりません: ${JSON.stringify(tokens)}`);
        });
    }

    const spec = fs.readFileSync(path.join(repositoryRoot, "docs", "specs", "abstract.md"), "utf8");
    const block = /### 2\.4 キーワード[^#]*?```\s+([\s\S]*?)```/.exec(spec);
    test("仕様のキーワード一覧を読み取れる", () => assert.ok(block));
    for (const keyword of block?.[1].trim().split(/\s+/) ?? []) {
        test(`キーワード ${keyword}`, () => {
            const tokens = tokenize(loaded, keyword);
            assert.strictEqual(tokens.length, 1);
            assert.notStrictEqual(tokens[0].scope, "variable.other");
            assert.notStrictEqual(tokens[0].scope, "source");
        });
    }

    test("docs/example/001.y に分類できない部分がない", () => {
        const source = fs.readFileSync(path.join(repositoryRoot, "docs", "example", "001.y"), "utf8").replace(/^\uFEFF/, "");
        const bad = tokenize(loaded, source).filter((token) => token.scope === "source" || token.scope.startsWith("invalid"));
        assert.deepStrictEqual(bad, []);
    });

    console.log(`成功 ${passed} 件、失敗 ${failed} 件`);
    return failed;
}

if (process.versions.electron) {
    run().then((failed) => process.exit(failed === 0 ? 0 : 1), (error) => {
        console.error(error);
        process.exit(1);
    });
} else {
    const result = childProcess.spawnSync(findVSCode(), [__filename], {
        env: { ...process.env, ELECTRON_RUN_AS_NODE: "1" },
        stdio: "inherit",
    });
    if (result.error) {
        console.error(result.error);
    }
    process.exit(result.status ?? 1);
}
