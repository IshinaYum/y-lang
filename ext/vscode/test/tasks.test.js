/** yc のビルドタスクの対象、出力先、診断形式を確認する。 */
"use strict";

const assert = require("node:assert/strict");
const path = require("node:path");
const fs = require("node:fs");
const os = require("node:os");
const test = require("node:test");
const { createTaskProvider } = require("../tasks");

test("ワークスペースと現在のファイルのビルドタスク", () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "y-lang-tasks-"));
    const folder = { uri: { scheme: "file", fsPath: root } };
    const file = path.join(root, "src", "main.y");
    const vscode = {
        workspace: {
            workspaceFolders: [folder],
            getWorkspaceFolder: () => folder,
            getConfiguration: () => ({ get: (key, fallback) => key === "compilerPath" ? "C:\\tools\\yc.exe" : fallback }),
        },
        window: { activeTextEditor: { document: { languageId: "y-lang", uri: { scheme: "file", fsPath: file } } } },
        TaskGroup: { Build: "build" },
        ProcessExecution: class { constructor(command, args, options) { Object.assign(this, { command, args, options }); } },
        Task: class { constructor(definition, scope, name, source, execution, problemMatchers) { Object.assign(this, { definition, scope, name, source, execution, problemMatchers }); } },
    };
    const provider = createTaskProvider(vscode, root);
    const [workspace, currentFile] = provider.provideTasks();
    assert.deepEqual(workspace.execution.args, ["-o", path.join(root, "bin", `${path.basename(root)}.exe`), `--src-dir=${root}`]);
    assert.deepEqual(currentFile.execution.args, ["-o", path.join(root, "bin", "main.exe"), file]);
    assert.equal(currentFile.execution.command, "C:\\tools\\yc.exe");
    assert.deepEqual(currentFile.problemMatchers, ["$y-lang"]);
    assert.equal(currentFile.group, "build");
    assert.deepEqual(provider.resolveTask(currentFile).execution.args, currentFile.execution.args);
    fs.rmSync(root, { recursive: true, force: true });
});

test("プロジェクトを使うワークスペースタスク", () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "y-lang-project-"));
    const folder = { uri: { scheme: "file", fsPath: root } };
    const config = { projectPath: "" };
    const vscode = {
        workspace: { workspaceFolders: [folder], getConfiguration: () => ({ get: (key, fallback) => config[key] ?? fallback }) },
        window: {}, TaskGroup: { Build: "build" },
        ProcessExecution: class { constructor(command, args, options) { Object.assign(this, { command, args, options }); } },
        Task: class { constructor(definition, scope, name, source, execution, problemMatchers) { Object.assign(this, { definition, scope, name, source, execution, problemMatchers }); } },
    };
    const provider = createTaskProvider(vscode, root);
    fs.writeFileSync(path.join(root, "app.yproj"), "{}");
    assert.deepEqual(provider.provideTasks()[0].execution.args, [`--project=${path.join(root, "app.yproj")}`]);
    fs.writeFileSync(path.join(root, "other.yproj"), "{}");
    assert.equal(provider.provideTasks().length, 0);
    config.projectPath = "app.yproj";
    assert.deepEqual(provider.provideTasks()[0].execution.args, [`--project=${path.join(root, "app.yproj")}`]);
    fs.rmSync(root, { recursive: true, force: true });
});

test("設定、同梱、PATH の順に yc を選ぶ", () => {
    const root = fs.mkdtempSync(path.join(os.tmpdir(), "y-lang-compiler-"));
    const folder = { uri: { scheme: "file", fsPath: root } };
    // 利用者が設定していない場合は、package.json の既定値になる
    const defaultPath = require("../package.json").contributes.configuration.properties["y-lang.compilerPath"].default;
    const config = { projectPath: "", compilerPath: defaultPath };
    const vscode = {
        workspace: { workspaceFolders: [folder], getConfiguration: () => ({ get: (key, fallback) => config[key] ?? fallback }) },
        window: {}, TaskGroup: { Build: "build" },
        ProcessExecution: class { constructor(command) { this.command = command; } },
        Task: class { constructor(definition, scope, name, source, execution) { this.execution = execution; } },
    };
    const provider = createTaskProvider(vscode, path.join(root, "extension"));
    const command = () => provider.provideTasks()[0].execution.command;
    assert.equal(command(), "yc");
    const bundled = path.join(root, "extension", "bin", "yc.exe");
    fs.mkdirSync(path.dirname(bundled), { recursive: true });
    fs.writeFileSync(bundled, "");
    assert.equal(command(), bundled);
    config.compilerPath = "yc";
    assert.equal(command(), "yc");
    config.compilerPath = "C:\\tools\\yc.exe";
    assert.equal(command(), "C:\\tools\\yc.exe");
    fs.rmSync(root, { recursive: true, force: true });
});

test("yc の診断形式を問題マッチャーが認識する", () => {
    const manifest = require("../package.json");
    const pattern = new RegExp(manifest.contributes.problemMatchers[0].pattern.regexp);
    const match = pattern.exec("C:\\work\\main.y(10,5): error Y00020001: 構文エラー");
    assert.ok(match);
    assert.equal(match[1], "C:\\work\\main.y");
    assert.equal(match[2], "10");
    assert.equal(match[3], "5");
    assert.equal(match[4], "error");
    assert.equal(match[5], "Y00020001");
});
