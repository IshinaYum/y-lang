/** yls への接続と VSCode API への反映を、実際の yls.exe で確認する。 */
"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const Module = require("node:module");
const path = require("node:path");
const test = require("node:test");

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

test("文書の変更、診断、セマンティックトークン", { skip: !server && "yls.exe が未ビルド" }, async () => {
    const handlers = {};
    const saved = new Map();
    let provider;
    const vscode = {
        window: {
            createOutputChannel: () => ({ append() {}, appendLine() {}, dispose() {} }),
            showErrorMessage: (message) => { throw new Error(message); },
        },
        workspace: {
            textDocuments: [],
            onDidOpenTextDocument: (handler) => { handlers.open = handler; return { dispose() {} }; },
            onDidChangeTextDocument: (handler) => { handlers.change = handler; return { dispose() {} }; },
            onDidCloseTextDocument: (handler) => { handlers.close = handler; return { dispose() {} }; },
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
    try {
        await extension.activate({ extensionPath: extensionRoot, subscriptions: [] });
        await until(() => saved.has(uri));
        assert.deepEqual(saved.get(uri), []);
        const tokens = await provider.provideDocumentSemanticTokens(document);
        assert.ok(Array.from(tokens.data).filter((_, i) => i % 5 === 2).includes(5));

        document.version = 2;
        document.text = "";
        handlers.change({ document, contentChanges: [{ text: "" }] });
        await until(() => saved.get(uri)?.length > 0);
        assert.equal(saved.get(uri)[0].source, "yca");

        handlers.close(document);
        assert.equal(saved.has(uri), false);
    } finally {
        await extension.deactivate();
    }
});
