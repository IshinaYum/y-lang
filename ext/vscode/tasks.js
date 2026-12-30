"use strict";

const path = require("node:path");

/** ワークスペースと現在のファイルを yc でビルドするタスクを作る。 */
function createTaskProvider(vscode) {
    /** タスク定義から実行内容を作る。 */
    function createTask(folder, definition) {
        if (!folder || folder.uri.scheme !== "file") return undefined;
        const root = folder.uri.fsPath;
        const compiler = vscode.workspace.getConfiguration("y-lang", folder.uri).get("compilerPath", "yc");
        let input;
        let output;
        let label;
        if (definition.kind === "workspace") {
            input = `--src-dir=${root}`;
            output = path.join(root, "bin", `${path.basename(root)}.exe`);
            label = "Build y-lang workspace";
        } else if (definition.kind === "file" && definition.file) {
            input = definition.file;
            output = path.join(root, "bin", `${path.parse(input).name}.exe`);
            label = `Build ${path.basename(input)}`;
        } else {
            return undefined;
        }
        const execution = new vscode.ProcessExecution(compiler, ["-o", output, input], { cwd: root });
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
