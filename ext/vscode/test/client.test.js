/** yls への接続と VSCode API への反映を、実際の yls.exe で確認する。 */
"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const Module = require("node:module");
const os = require("node:os");
const path = require("node:path");
const test = require("node:test");
const { pathToFileURL } = require("node:url");

const extensionRoot = path.join(__dirname, "..");
const server = [
    path.join(extensionRoot, "bin", "yls.exe"),
    path.resolve(extensionRoot, "..", "..", "src", "yls", "x64", "Debug", "yls.exe"),
].find((candidate) => fs.existsSync(candidate));

/** 条件を満たすまで待つ。 */
async function until(check) {
    for (let i = 0; i < 100; ++i) {
        if (check()) return;
        await new Promise((resolve) => setTimeout(resolve, 20));
    }
    throw new Error("yls の通知が届きませんでした。");
}

/** セマンティックトークンを、[文字列, 種類の番号] の配列にする。 */
function tokenTypes(source, data) {
    const lines = source.split("\n");
    const result = [];
    let line = 0;
    let start = 0;
    for (let i = 0; i < data.length; i += 5) {
        start = data[i] === 0 ? start + data[i + 1] : data[i + 1];
        line += data[i];
        result.push([lines[line].slice(start, start + data[i + 2]), data[i + 3]]);
    }
    return result;
}

test("文書の変更、診断、セマンティックトークン、ワークスペース", { skip: !server && "yls.exe が未ビルド" }, async () => {
    const handlers = {};
    const saved = new Map();
    const messages = [];
    const projectPaths = new Map();
    const on = (name) => (handler) => { handlers[name] = handler; return { dispose() {} }; };
    let provider;
    const vscode = {
        window: {
            createOutputChannel: () => ({ append() {}, appendLine() {}, dispose() {} }),
            showErrorMessage: (message) => { messages.push(message); },
        },
        workspace: {
            textDocuments: [],
            workspaceFolders: [],
            getConfiguration: (_section, uri) => ({ get: (_name, fallback) => projectPaths.get(uri.toString()) ?? fallback }),
            onDidOpenTextDocument: on("open"),
            onDidChangeTextDocument: on("change"),
            onDidCloseTextDocument: on("close"),
            onDidSaveTextDocument: on("save"),
            onDidChangeWorkspaceFolders: on("folders"),
            onDidChangeConfiguration: on("configuration"),
            createFileSystemWatcher: () => ({
                onDidCreate: on("fileCreate"), onDidChange: on("fileChange"), onDidDelete: on("fileDelete"), dispose() {},
            }),
        },
        languages: {
            createDiagnosticCollection: () => ({
                set: (uri, values) => saved.set(uri.toString(), values),
                delete: (uri) => saved.delete(uri.toString()),
                dispose() {},
            }),
            registerDocumentSemanticTokensProvider: (_selector, value) => { provider = value; return { dispose() {} }; },
        },
        tasks: { registerTaskProvider: () => ({ dispose() {} }) },
        Uri: { parse: (uri) => ({ toString: () => uri }) },
        DiagnosticSeverity: { Error: 0, Warning: 1 },
        Range: class { constructor(startLine, startCharacter, endLine, endCharacter) { Object.assign(this, { startLine, startCharacter, endLine, endCharacter }); } },
        Diagnostic: class { constructor(range, message, severity) { Object.assign(this, { range, message, severity }); } },
        SemanticTokensLegend: class { constructor(types, modifiers) { Object.assign(this, { types, modifiers }); } },
        SemanticTokens: class { constructor(data) { this.data = data; } },
        EventEmitter: class { constructor() { this.event = () => ({ dispose() {} }); } fire() {} dispose() {} },
    };
    const load = Module._load;
    Module._load = function (name, parent, isMain) {
        return name === "vscode" ? vscode : load.call(this, name, parent, isMain);
    };
    const extension = require("../extension");
    Module._load = load;

    const uri = "file:///client-test.y";
    const document = { uri: vscode.Uri.parse(uri), languageId: "y-lang", version: 1, text: "package p; // 😀\n", getText() { return this.text; } };
    vscode.workspace.textDocuments.push(document);

    // プロジェクトが 2 つあるワークスペースフォルダ
    const root = fs.realpathSync.native(fs.mkdtempSync(path.join(os.tmpdir(), "y-lang-")));
    const fileUri = (...names) => pathToFileURL(path.join(root, ...names)).href
        .replace(/^file:\/\/\/([A-Za-z]):/, (_match, drive) => `file:///${drive.toLowerCase()}%3A`);
    for (const name of ["a", "b"]) {
        fs.mkdirSync(path.join(root, name));
        fs.writeFileSync(path.join(root, name, `${name}.y`), `package p; public func ${name}() { `);
        fs.writeFileSync(path.join(root, `${name}.yproj`), JSON.stringify({ version: 1, sourceDirectories: [name], target: "dll" }));
    }
    const folder = { name: "root", uri: { scheme: "file", fsPath: root, toString: () => fileUri() } };
    try {
        await extension.activate({ extensionPath: extensionRoot, subscriptions: [] });
        await until(() => saved.has(uri));
        assert.deepEqual(saved.get(uri), []);
        const tokens = await provider.provideDocumentSemanticTokens(document);
        assert.ok(Array.from(tokens.data).filter((_, i) => i % 5 === 2).includes(5));

        // COM インタフェース。com と iid はキーワード、操作名は関数になる
        document.version = 2;
        document.text = "package p;\n"
            + "public com interface I iid \"12345678-1234-1234-1234-123456789abc\" { public method f(); }\n"
            + "public func g(p: handle) { const i: I? = com.borrow<I>(p); if (i is not null) { i.f(); com.pointer(i); } }\n";
        saved.delete(uri);
        handlers.change({ document, contentChanges: [{ text: document.text }] });
        await until(() => saved.has(uri));
        assert.deepEqual(saved.get(uri), []);
        const types = tokenTypes(document.text, (await provider.provideDocumentSemanticTokens(document)).data);
        assert.deepEqual(types.filter(([text]) => ["com", "iid", "borrow", "pointer"].includes(text)),
            [["com", 1], ["iid", 1], ["com", 1], ["borrow", 11], ["com", 1], ["pointer", 11]]);

        document.version = 3;
        document.text = "";
        handlers.change({ document, contentChanges: [{ text: "" }] });
        await until(() => saved.get(uri)?.length > 0);
        assert.equal(saved.get(uri)[0].source, "yca");

        handlers.close(document);
        await until(() => saved.get(uri)?.length === 0);

        // フォルダの追加。使うプロジェクトを決められないことを通知する
        assert.deepEqual(messages, []);
        vscode.workspace.workspaceFolders.push(folder);
        handlers.folders({ added: [folder], removed: [] });
        await until(() => messages.length > 0);
        assert.match(messages[0], /projectPath/);

        // 設定の変更。開いていないファイルの診断を表示し、対象から外れると消す
        const count = (name) => saved.get(fileUri(name, `${name}.y`))?.length ?? 0;
        projectPaths.set(fileUri(), "a.yproj");
        handlers.configuration({ affectsConfiguration: () => true });
        await until(() => count("a") > 0 && count("b") === 0);
        projectPaths.set(fileUri(), "b.yproj");
        handlers.configuration({ affectsConfiguration: () => true });
        await until(() => count("a") === 0 && count("b") > 0);

        // 保存。ディスクの内容を読み直す。閉じても、残っている誤りの診断は消えない
        const inside = { uri: vscode.Uri.parse(fileUri("b", "b.y")), languageId: "y-lang", version: 1, getText: () => "package p;" };
        handlers.open(inside);
        await until(() => count("b") === 0);
        fs.writeFileSync(path.join(root, "b", "other.y"), "package p; public func c() { ");
        handlers.save(inside);
        await until(() => saved.get(fileUri("b", "other.y"))?.length > 0);
        handlers.close(inside);
        await until(() => count("b") > 0);

        // エディターの外での変更、削除、ディレクトリの追加
        const fileEvent = (...names) => ({ scheme: "file", path: `/${names.join("/")}`, fsPath: path.join(root, ...names), toString: () => fileUri(...names) });
        fs.writeFileSync(path.join(root, "b", "b.y"), "package p;");
        handlers.fileChange(fileEvent("b", "b.y"));
        await until(() => count("b") === 0);
        fs.rmSync(path.join(root, "b", "other.y"));
        handlers.fileDelete(fileEvent("b", "other.y"));
        await until(() => saved.get(fileUri("b", "other.y"))?.length === 0);
        fs.mkdirSync(path.join(root, "b", "sub"));
        fs.writeFileSync(path.join(root, "b", "sub", "c.y"), "package p; public func c() { ");
        await handlers.fileCreate(fileEvent("b", "sub"));
        await until(() => saved.get(fileUri("b", "sub", "c.y"))?.length > 0);

        vscode.workspace.workspaceFolders.pop();
        handlers.folders({ added: [], removed: [folder] });
        await until(() => saved.get(fileUri("b", "sub", "c.y")).length === 0);
        assert.equal(messages.length, 1);
    } finally {
        await extension.deactivate();
        fs.rmSync(root, { recursive: true, force: true });
    }
});
