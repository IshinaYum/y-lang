"use strict";

const childProcess = require("node:child_process");
const fs = require("node:fs");
const path = require("node:path");
const vscode = require("vscode");
const { createTaskProvider } = require("./tasks");

/** yls が使用するセマンティックトークンの凡例。 */
const tokenTypes = [
    "comment", "keyword", "type", "number", "string", "operator", "namespace",
    "class", "struct", "interface", "enum", "function", "method", "property",
    "enumMember", "variable", "parameter",
];
const tokenModifiers = ["declaration", "readonly", "static"];

/** 開発時はビルド済み yls、配布時は同梱した yls を選ぶ。 */
function resolveServerPath(extensionPath) {
    const candidates = [
        path.join(extensionPath, "bin", "yls.exe"),
        path.resolve(extensionPath, "..", "..", "src", "yls", "x64", "Debug", "yls.exe"),
    ];
    const executable = candidates.find((candidate) => fs.existsSync(candidate));
    if (!executable) {
        throw new Error("yls.exe が見つかりません。src/yls を Debug/x64 でビルドしてください。");
    }
    return executable;
}

/** yls の標準入出力で JSON-RPC を送受信する。 */
class LspConnection {
    /** yls を起動する。 */
    constructor(executable, output, onNotification) {
        this.output = output;
        this.onNotification = onNotification;
        this.pending = new Map();
        this.nextId = 1;
        this.buffer = Buffer.alloc(0);
        this.contentLength = null;
        this.closed = false;
        this.process = childProcess.spawn(executable, [], { stdio: ["pipe", "pipe", "pipe"], windowsHide: true });
        this.process.stdout.on("data", (chunk) => this.receive(chunk));
        this.process.stderr.on("data", (chunk) => this.output.append(chunk.toString("utf8")));
        this.process.stdin.on("error", (error) => this.fail(error));
        this.process.on("error", (error) => this.fail(error));
        this.process.on("exit", (code) => this.fail(new Error(`yls.exe が終了しました（code: ${code}）。`)));
    }

    /** 未完了の要求を失敗にする。 */
    fail(error) {
        if (this.closed) return;
        this.closed = true;
        this.output.appendLine(error.message);
        for (const request of this.pending.values()) request.reject(error);
        this.pending.clear();
    }

    /** JSON-RPC メッセージを送る。 */
    send(message) {
        if (this.closed) throw new Error("yls.exe との接続は終了しました。");
        const body = Buffer.from(JSON.stringify({ jsonrpc: "2.0", ...message }), "utf8");
        this.process.stdin.write(`Content-Length: ${body.length}\r\n\r\n`, "ascii");
        this.process.stdin.write(body);
    }

    /** 要求を送り、応答を待つ。 */
    request(method, params = {}) {
        const id = this.nextId++;
        return new Promise((resolve, reject) => {
            this.pending.set(id, { resolve, reject });
            try {
                this.send({ id, method, params });
            } catch (error) {
                this.pending.delete(id);
                reject(error);
            }
        });
    }

    /** 通知を送る。 */
    notify(method, params = {}) {
        this.send({ method, params });
    }

    /** Content-Length フレームを組み立てる。 */
    receive(chunk) {
        this.buffer = Buffer.concat([this.buffer, chunk]);
        while (true) {
            if (this.contentLength === null) {
                const end = this.buffer.indexOf("\r\n\r\n");
                if (end < 0) {
                    if (this.buffer.length > 8192) this.fail(new Error("yls のヘッダーが長すぎます。"));
                    return;
                }
                const header = this.buffer.subarray(0, end).toString("ascii");
                const match = /(?:^|\r\n)Content-Length:\s*(\d+)\s*(?:\r\n|$)/i.exec(header);
                if (!match || Number(match[1]) > 32 * 1024 * 1024) {
                    this.fail(new Error("yls の Content-Length が不正です。"));
                    return;
                }
                this.contentLength = Number(match[1]);
                this.buffer = this.buffer.subarray(end + 4);
            }
            if (this.buffer.length < this.contentLength) return;
            const body = this.buffer.subarray(0, this.contentLength).toString("utf8");
            this.buffer = this.buffer.subarray(this.contentLength);
            this.contentLength = null;
            try {
                this.dispatch(JSON.parse(body));
            } catch (error) {
                this.fail(error);
                return;
            }
        }
    }

    /** 応答または通知を処理する。 */
    dispatch(message) {
        if (Object.prototype.hasOwnProperty.call(message, "id")) {
            const request = this.pending.get(message.id);
            if (!request) return;
            this.pending.delete(message.id);
            if (message.error) request.reject(new Error(message.error.message));
            else request.resolve(message.result);
        } else if (message.method) {
            this.onNotification(message.method, message.params ?? {});
        }
    }

    /** LSP の終了手順を行う。 */
    async stop() {
        if (this.closed) return;
        try {
            await this.request("shutdown");
            this.notify("exit");
            this.process.stdin.end();
        } catch (error) {
            this.output.appendLine(error.message);
            this.process.kill();
        }
    }
}

let connection;

/** VSCode の診断に変換する。 */
function toDiagnostic(value) {
    const start = value.range.start;
    const end = value.range.end;
    const range = new vscode.Range(start.line, start.character, end.line, end.character);
    const severity = value.severity === 2 ? vscode.DiagnosticSeverity.Warning : vscode.DiagnosticSeverity.Error;
    const diagnostic = new vscode.Diagnostic(range, value.message, severity);
    diagnostic.code = value.code;
    diagnostic.source = value.source ?? "yca";
    return diagnostic;
}

/** yls に渡すワークスペースフォルダの一覧を作る。 */
function toWorkspaceFolders(folders) {
    return (folders ?? [])
        .filter((folder) => folder.uri.scheme === "file")
        .map((folder) => ({ uri: folder.uri.toString(), name: folder.name }));
}

/** フォルダの URI ごとの、設定 y-lang.projectPath の値を返す。 */
function getProjectPaths() {
    const result = {};
    for (const folder of vscode.workspace.workspaceFolders ?? []) {
        result[folder.uri.toString()] = vscode.workspace.getConfiguration("y-lang", folder.uri).get("projectPath", "");
    }
    return result;
}

/** ファイルの変更の種類（LSP の FileChangeType）。 */
const fileChange = { created: 1, changed: 2, deleted: 3 };

/** ディレクトリかどうかを返す。調べられない場合は false。 */
async function isDirectory(file) {
    try {
        return (await fs.promises.stat(file)).isDirectory();
    } catch {
        return false;
    }
}

/** ワークスペースフォルダ内の、解析に影響するファイルの変更を yls に送る。 */
function watchFiles(connection) {
    const watcher = vscode.workspace.createFileSystemWatcher("**/*");
    const isInput = (uri) => /\.(y|yproj|dll)$/i.test(uri.path);
    const send = (uri, type) => {
        if (uri.scheme !== "file" || connection.closed) return;
        connection.notify("workspace/didChangeWatchedFiles", { changes: [{ uri: uri.toString(), type }] });
    };
    // ディレクトリの追加、削除、移動では、中のファイルごとの通知は届かない
    watcher.onDidCreate(async (uri) => {
        if (isInput(uri) || await isDirectory(uri.fsPath)) send(uri, fileChange.created);
    });
    watcher.onDidChange((uri) => {
        if (isInput(uri)) send(uri, fileChange.changed);
    });
    // 削除後はディレクトリかどうかを調べられないので、すべて送り、yls が判断する
    watcher.onDidDelete((uri) => send(uri, fileChange.deleted));
    return watcher;
}

/** 拡張機能を有効にし、yls と文書を同期する。 */
async function activate(context) {
    const output = vscode.window.createOutputChannel("y-lang Language Server");
    const diagnostics = vscode.languages.createDiagnosticCollection("y-lang");
    const changes = new vscode.EventEmitter();
    context.subscriptions.push(output, diagnostics, changes);
    if (process.platform !== "win32" || process.arch !== "x64") {
        output.appendLine("言語サーバーは Windows x64 で動作します。");
        return;
    }
    context.subscriptions.push(vscode.tasks.registerTaskProvider("y-lang", createTaskProvider(vscode, context.extensionPath)));

    const opened = new Set();
    let refreshTimer;
    try {
        connection = new LspConnection(resolveServerPath(context.extensionPath), output, (method, params) => {
            if (method === "window/showMessage") {
                output.appendLine(params.message);
                // 3 は LSP の MessageType.Info
                if (params.type === 3) vscode.window.showInformationMessage(`y-lang: ${params.message}`);
                else vscode.window.showErrorMessage(`y-lang: ${params.message}`);
                return;
            }
            if (method !== "textDocument/publishDiagnostics") return;
            // ワークスペースの、開いていないファイルの診断も届く
            const uri = vscode.Uri.parse(params.uri);
            const document = vscode.workspace.textDocuments.find((item) => item.uri.toString() === params.uri);
            if (document && params.version !== undefined && params.version < document.version) return;
            diagnostics.set(uri, (params.diagnostics ?? []).map(toDiagnostic));
            clearTimeout(refreshTimer);
            refreshTimer = setTimeout(() => changes.fire(), 30);
        });
        await connection.request("initialize", {
            processId: process.pid,
            rootUri: null,
            capabilities: {},
            workspaceFolders: toWorkspaceFolders(vscode.workspace.workspaceFolders),
            initializationOptions: { projectPaths: getProjectPaths() },
        });
        // 最初の解析の間の変更を見落とさないように、先に監視を始める
        context.subscriptions.push(watchFiles(connection));
        connection.notify("initialized");
    } catch (error) {
        output.appendLine(error.message);
        connection?.process.kill();
        vscode.window.showErrorMessage(`y-lang: ${error.message}`);
        return;
    }

    /** y-lang 文書を yls に追加する。 */
    function open(document) {
        if (document.languageId !== "y-lang") return;
        const uri = document.uri.toString();
        if (opened.has(uri)) return;
        opened.add(uri);
        connection.notify("textDocument/didOpen", {
            textDocument: { uri, languageId: "y-lang", version: document.version, text: document.getText() },
        });
    }

    context.subscriptions.push(vscode.workspace.onDidOpenTextDocument(open));
    context.subscriptions.push(vscode.workspace.onDidChangeTextDocument((event) => {
        if (event.document.languageId !== "y-lang" || event.contentChanges.length === 0) return;
        open(event.document);
        connection.notify("textDocument/didChange", {
            textDocument: { uri: event.document.uri.toString(), version: event.document.version },
            contentChanges: [{ text: event.document.getText() }],
        });
    }));
    context.subscriptions.push(vscode.workspace.onDidCloseTextDocument((document) => {
        const uri = document.uri.toString();
        if (!opened.delete(uri)) return;
        // ワークスペースのファイルの診断は、閉じた後も残る。不要になった診断は yls が消す
        connection.notify("textDocument/didClose", { textDocument: { uri } });
    }));
    context.subscriptions.push(vscode.workspace.onDidSaveTextDocument((document) => {
        const uri = document.uri.toString();
        if (opened.has(uri)) connection.notify("textDocument/didSave", { textDocument: { uri } });
    }));
    context.subscriptions.push(vscode.workspace.onDidChangeWorkspaceFolders((event) => {
        // 設定は、削除したフォルダには使わず、追加したフォルダの解析には使うため、間に送る
        connection.notify("workspace/didChangeWorkspaceFolders", {
            event: { added: [], removed: toWorkspaceFolders(event.removed) },
        });
        connection.notify("workspace/didChangeConfiguration", { settings: { projectPaths: getProjectPaths() } });
        connection.notify("workspace/didChangeWorkspaceFolders", {
            event: { added: toWorkspaceFolders(event.added), removed: [] },
        });
    }));
    context.subscriptions.push(vscode.workspace.onDidChangeConfiguration((event) => {
        if (!event.affectsConfiguration("y-lang.projectPath")) return;
        connection.notify("workspace/didChangeConfiguration", { settings: { projectPaths: getProjectPaths() } });
    }));
    for (const document of vscode.workspace.textDocuments) open(document);

    const legend = new vscode.SemanticTokensLegend(tokenTypes, tokenModifiers);
    context.subscriptions.push(vscode.languages.registerDocumentSemanticTokensProvider(
        { language: "y-lang" },
        {
            onDidChangeSemanticTokens: changes.event,
            async provideDocumentSemanticTokens(document) {
                open(document);
                const version = document.version;
                const result = await connection.request("textDocument/semanticTokens/full", {
                    textDocument: { uri: document.uri.toString() },
                });
                if (!result || version !== document.version) return null;
                return new vscode.SemanticTokens(Uint32Array.from(result.data));
            },
        },
        legend,
    ));
    context.subscriptions.push({ dispose: () => clearTimeout(refreshTimer) });
}

/** yls を終了する。 */
async function deactivate() {
    const active = connection;
    connection = undefined;
    await active?.stop();
}

module.exports = { activate, deactivate };
