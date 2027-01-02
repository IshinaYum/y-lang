"use strict";

const path = require("node:path");
const fs = require("node:fs");

/** ワークスペースで使用するプロジェクトを決める。曖昧または不正な指定は undefined。 */
function projectForFolder(vscode, folder) {
    const root = folder.uri.fsPath;
    const configured = vscode.workspace.getConfiguration("y-lang", folder.uri).get("projectPath", "");
    if (configured) {
        const project = path.resolve(root, configured);
        try {
            return fs.statSync(project).isFile() && path.extname(project).toLowerCase() === ".yproj" ? project : undefined;
        } catch {
            return undefined;
        }
    }
    try {
        const projects = fs.readdirSync(root, { withFileTypes: true })
            .filter((entry) => entry.isFile() && path.extname(entry.name).toLowerCase() === ".yproj");
        return projects.length === 1 ? path.join(root, projects[0].name) : projects.length === 0 ? null : undefined;
    } catch {
        return undefined;
    }
}

/** 設定で指定した yc、拡張機能に同梱した yc、PATH 上の yc の順に選ぶ。 */
function resolveCompiler(vscode, folder, extensionPath) {
    const configured = vscode.workspace.getConfiguration("y-lang", folder.uri).get("compilerPath", "");
    if (configured) return configured;
    const bundled = path.join(extensionPath, "bin", "yc.exe");
    // 開発時は、同梱するファイルを用意していないことがある
    return fs.existsSync(bundled) ? bundled : "yc";
}

/** ワークスペースと現在のファイルを yc でビルドするタスクを作る。extensionPath は拡張機能のフォルダ。 */
function createTaskProvider(vscode, extensionPath) {
    /** タスク定義から実行内容を作る。 */
    function createTask(folder, definition) {
        if (!folder || folder.uri.scheme !== "file") return undefined;
        const root = folder.uri.fsPath;
        const compiler = resolveCompiler(vscode, folder, extensionPath);
        let input;
        let output;
        let label;
        if (definition.kind === "workspace") {
            const project = projectForFolder(vscode, folder);
            if (project === undefined) return undefined;
            input = project ? `--project=${project}` : `--src-dir=${root}`;
            output = project ? undefined : path.join(root, "bin", `${path.basename(root)}.exe`);
            label = "Build y-lang workspace";
        } else if (definition.kind === "file" && definition.file) {
            input = definition.file;
            output = path.join(root, "bin", `${path.parse(input).name}.exe`);
            label = `Build ${path.basename(input)}`;
        } else {
            return undefined;
        }
        const execution = new vscode.ProcessExecution(compiler, output ? ["-o", output, input] : [input], { cwd: root });
        const task = new vscode.Task(definition, folder, label, "y-lang", execution, ["$y-lang"]);
        task.group = vscode.TaskGroup.Build;
        return task;
    }

    return {
        /** 開いているワークスペースと現在のファイルのタスクを返す。 */
        provideTasks() {
            const tasks = [];
            for (const folder of vscode.workspace.workspaceFolders ?? []) {
                const workspaceTask = createTask(folder, { type: "y-lang", kind: "workspace" });
                if (workspaceTask) tasks.push(workspaceTask);
            }
            const document = vscode.window.activeTextEditor?.document;
            if (document?.languageId === "y-lang" && document.uri.scheme === "file") {
                const folder = vscode.workspace.getWorkspaceFolder(document.uri);
                const fileTask = createTask(folder, { type: "y-lang", kind: "file", file: document.uri.fsPath });
                if (fileTask) tasks.push(fileTask);
            }
            return tasks;
        },

        /** tasks.json に保存されたタスクを復元する。 */
        resolveTask(task) {
            const folder = task.scope?.uri ? task.scope : vscode.workspace.workspaceFolders?.[0];
            return createTask(folder, task.definition);
        },
    };
}

module.exports = { createTaskProvider };
