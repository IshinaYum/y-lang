"""yls の標準入出力 LSP 通信を確認する。"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from urllib.parse import quote


ROOT = Path(__file__).resolve().parents[2]


def send(process, message):
    body = json.dumps(message, ensure_ascii=False).encode("utf-8")
    process.stdin.write(f"Content-Length: {len(body)}\r\n\r\n".encode("ascii") + body)
    process.stdin.flush()


def receive(process):
    headers = {}
    while line := process.stdout.readline():
        if line == b"\r\n":
            break
        name, value = line.decode("ascii").split(":", 1)
        headers[name.lower()] = value.strip()
    else:
        raise AssertionError("yls が応答前に終了しました")
    return json.loads(process.stdout.read(int(headers["content-length"])))


def notify(process, method, params=None):
    send(process, {"jsonrpc": "2.0", "method": method, "params": params or {}})


def find_yls():
    """テストする yls.exe を返す。"""
    if "YLS_EXE" in os.environ:
        return Path(os.environ["YLS_EXE"])
    return ROOT / "src" / "yls" / "x64" / "Debug" / "yls.exe"


def find_yc():
    """参照する DLL の作成に使う yc.exe を返す。無い場合は None。"""
    candidates = [Path(os.environ["YC_EXE"])] if "YC_EXE" in os.environ else [ROOT / "x64" / name / "yc.exe" for name in ("Debug", "Release")]
    return next((path for path in candidates if path.exists()), None)


def file_uri(path):
    """VSCode の Uri.toString() と同じ形の URI を返す。"""
    text = Path(path).resolve().as_posix()
    return "file:///" + quote(text[0].lower() + text[1:], safe="/-._~")


class Session:
    """yls の 1 つの LSP セッション。"""

    def __init__(self, folders=(), project_paths=None, executable=None):
        """yls を起動し、ワークスペースフォルダを渡して初期化する。"""
        self.process = subprocess.Popen([executable or find_yls()], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.identifier = 0
        self.diagnostics = {}
        self.messages = []
        self.notes = []
        self.published = []
        self.capabilities = self.request("initialize", {
            "workspaceFolders": [{"uri": file_uri(path), "name": Path(path).name} for path in folders],
            "initializationOptions": {"projectPaths": {file_uri(path): value for path, value in (project_paths or {}).items()}},
        })["capabilities"]
        self.notify("initialized")

    def __enter__(self):
        return self

    def __exit__(self, kind, value, trace):
        """正常に終了することを確認する。テストが失敗した場合は強制終了する。"""
        try:
            if kind is None:
                assert self.request("shutdown") is None
                notify(self.process, "exit")
                self.process.stdin.close()
                assert self.process.wait(timeout=5) == 0
                errors = self.process.stderr.read()
                assert errors == b"", errors.decode("utf-8")
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()

    def request(self, method, params=None):
        """要求を送り、応答までに届いた通知を記録する。"""
        return self.wait(self.start(method, params))

    def start(self, method, params=None):
        """応答を待たずに要求を送り、id を返す。"""
        self.identifier += 1
        send(self.process, {"jsonrpc": "2.0", "id": self.identifier, "method": method, "params": params or {}})
        return self.identifier

    def wait(self, identifier):
        """次の応答を待ち、それまでに届いた通知を記録する。"""
        while True:
            message = receive(self.process)
            if "id" in message:
                assert message["id"] == identifier and "error" not in message, message
                return message["result"]
            if message["method"] == "window/showMessage":
                # 3 は MessageType.Info
                (self.notes if message["params"]["type"] == 3 else self.messages).append(message["params"]["message"])
            else:
                assert message["method"] == "textDocument/publishDiagnostics", message
                self.published.append(message["params"])
                self.diagnostics[message["params"]["uri"]] = message["params"]["diagnostics"]

    def notify(self, method, params=None):
        """通知を送り、その処理で届いた通知をすべて記録する。"""
        self.messages.clear()
        self.notes.clear()
        self.published.clear()
        notify(self.process, method, params)
        # トークンの要求には、それまでの変更の解析が終わってから応答する
        self.request("textDocument/semanticTokens/full", {"textDocument": {"uri": ""}})

    def open(self, uri, text):
        """文書を開く。"""
        self.notify("textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "y-lang", "version": 1, "text": text}})

    def change(self, uri, text, version=2):
        """文書の全文を変更する。"""
        self.notify("textDocument/didChange", {"textDocument": {"uri": uri, "version": version}, "contentChanges": [{"text": text}]})

    def save(self, uri):
        """文書の保存を通知する。"""
        self.notify("textDocument/didSave", {"textDocument": {"uri": uri}})

    def close(self, uri):
        """文書を閉じる。"""
        self.notify("textDocument/didClose", {"textDocument": {"uri": uri}})

    def watch(self, *changes):
        """監視で見つかったファイルの変更を、(パス, 種類) の並びで通知する。"""
        self.notify("workspace/didChangeWatchedFiles", {"changes": [{"uri": file_uri(path), "type": kind} for path, kind in changes]})

    def tokens(self, uri):
        """セマンティックトークンを返す。"""
        return self.request("textDocument/semanticTokens/full", {"textDocument": {"uri": uri}})["data"]

    def codes(self, path):
        """ファイルの診断コードを返す。通知が無い場合は空。"""
        return [item["code"] for item in self.diagnostics.get(file_uri(path), [])]


def write(path, text):
    """親フォルダを作り、UTF-8 で書く。"""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    return path


def project(path, **settings):
    """プロジェクトファイルを書く。"""
    return write(path, json.dumps({"version": 1, **settings}))


CREATED, CHANGED, DELETED = 1, 2, 3
MISSING_ENTRYPOINT = 0x00030002
DEFINE_F = "package p; public func f() { }"
CALL_F = "package p; public func g() { f(); }"
MAIN = "package p; public func entrypoint(): int32 { f(); 0i32 }"


def test_loose_documents(_):
    """フォルダに含まれない文書は、1 件ずつ解析する。位置は UTF-16 で表す。"""
    with Session() as session:
        assert session.capabilities["textDocumentSync"] == 1
        assert session.capabilities["positionEncoding"] == "utf-16"
        uri = "file:///sample.y"
        session.open(uri, "")
        assert len(session.diagnostics[uri]) == 1
        session.change(uri, "package p; // 😀\n")
        assert session.diagnostics[uri] == [] and session.published[-1]["version"] == 2
        data = session.tokens(uri)
        assert len(data) % 5 == 0 and data, data
        assert 5 in data[2::5], data  # emoji を含むコメントの UTF-16 長

        # 別の文書の宣言は参照できない
        session.change(uri, DEFINE_F, 3)
        second = "untitled:Untitled-1"
        session.open(second, CALL_F)
        assert session.diagnostics[second]
        assert [item["uri"] for item in session.published] == [second]

        invalid = '\ufeffpackage p; public func g() { "😀"; # }'
        session.change(second, invalid)
        hash_column = len(invalid[:invalid.index("#")].encode("utf-16-le")) // 2
        found = session.diagnostics[second]
        assert any(d["range"]["start"]["character"] == hash_column for d in found), found
        session.close(second)
        assert session.diagnostics[second] == []


def test_folder_without_project(root):
    """プロジェクトが無いフォルダは、開いていないファイルも含めて 1 つの単位で解析する。"""
    first = write(root / "日本 語" / "f.y", DEFINE_F)
    second = write(root / "g.y", CALL_F)
    with Session([root]) as session:
        assert session.published == [] and session.messages == []
        # 未保存の内容を優先し、開いていないファイルにも診断を出す
        session.open(file_uri(first), DEFINE_F)
        session.change(file_uri(first), "package p; public func h() { }")
        assert session.codes(second) and not session.codes(first)
        assert session.tokens(file_uri(first))
        # 閉じた後は、ディスクの内容を使う
        session.close(file_uri(first))
        assert not session.codes(second)
        # 開いたままの文書も、ディスクから消えた後は 1 件ずつ解析する
        session.open(file_uri(second), CALL_F)
        second.unlink()
        session.save(file_uri(second))
        assert session.codes(second)
    with Session([write(root / "empty" / "a.txt", "").parent]) as session:
        assert session.messages == [] and session.published == []


def test_project(root):
    """プロジェクトの設定と入力を使い、入力に含まれない文書は別に解析する。"""
    settings = {"sourceDirectories": ["src"]}
    app = project(root / "app.yproj", **settings)
    source = write(root / "src" / "f.y", DEFINE_F)
    outside = write(root / "other.y", CALL_F)
    with Session([root]) as session:
        # entrypoint が無いエラーは、プロジェクトファイルの先頭に出す
        assert session.codes(app) == [MISSING_ENTRYPOINT] and not session.codes(source)
        assert session.diagnostics[file_uri(app)][0]["range"]["start"] == {"line": 0, "character": 0}
        session.open(file_uri(outside), CALL_F)
        assert session.codes(outside)
        main = write(root / "src" / "main.y", MAIN)
        session.open(file_uri(main), MAIN)
        assert not session.codes(app) and not session.codes(main)
        # DLL では entrypoint は要らない
        main.unlink()
        session.close(file_uri(main))
        assert session.codes(app) == [MISSING_ENTRYPOINT]
        project(app, target="dll", **settings)
        session.open(file_uri(source), DEFINE_F)
        assert not session.codes(app)


def test_warnings(root):
    """警告の設定を、診断の表示に反映する。"""
    source = write(root / "src" / "a.y", "package p; public func f() { var a = if (true) 1 else 1i64; }")
    app = root / "app.yproj"
    for settings, expected in (({}, [2]), ({"warningsAsErrors": True}, [1]), ({"warningLevel": "none"}, []), ({"disabledWarnings": ["Y00040001"]}, [])):
        project(app, sourceDirectories=["src"], target="dll", **settings)
        with Session([root]) as session:
            actual = [item["severity"] for item in session.diagnostics.get(file_uri(source), [])]
            assert actual == expected, (settings, session.diagnostics)


def test_settings_errors(root):
    """設定エラーは内容が変わったときだけ通知し、前の設定で解析を続ける。"""
    app = project(root / "app.yproj", sourceDirectories=["src"], target="dll")
    source = write(root / "src" / "f.y", DEFINE_F)
    user = write(root / "src" / "g.y", CALL_F)
    with Session([root]) as session:
        session.open(file_uri(user), CALL_F)
        write(app, "{")
        session.save(file_uri(user))
        assert len(session.messages) == 1 and "app.yproj" in session.messages[0], session.messages
        assert not session.codes(user)
        session.save(file_uri(user))
        assert session.messages == []
        # エラーの間も、読めるソースの変更は反映する
        write(source, "package p; public func changed() { }")
        session.save(file_uri(user))
        assert session.codes(user)
        # 解消した後に再び起きた場合は、もう一度通知する
        project(app, sourceDirectories=["src"], target="dll")
        session.save(file_uri(user))
        assert session.messages == []
        write(app, "{")
        session.save(file_uri(user))
        assert len(session.messages) == 1
    write(source, DEFINE_F)
    # 一度も読み込めていない場合は、開いている文書だけを 1 つの単位として解析する
    with Session([root]) as session:
        assert len(session.messages) == 1 and session.published == []
        session.open(file_uri(user), CALL_F)
        assert session.codes(user)
        session.open(file_uri(source), DEFINE_F)
        assert not session.codes(user) and not session.codes(source)


def test_project_selection(root):
    """複数のプロジェクトはエラーにし、y-lang.projectPath で選べるようにする。"""
    write(root / "a" / "a.y", "package p; public func a() { ")
    write(root / "b" / "b.y", "package p; public func b() { ")
    for name in ("a", "b"):
        project(root / f"{name}.yproj", sourceDirectories=[name], target="dll")
    with Session([root]) as session:
        assert len(session.messages) == 1 and "projectPath" in session.messages[0], session.messages
        for name, other in (("a", "b"), ("b", "a")):
            session.notify("workspace/didChangeConfiguration", {"settings": {"projectPaths": {file_uri(root): f"{name}.yproj"}}})
            assert session.messages == []
            assert session.codes(root / name / f"{name}.y") and not session.codes(root / other / f"{other}.y")
    with Session([root], {root: "b.yproj"}) as session:
        assert session.messages == [] and session.codes(root / "b" / "b.y")
    with Session([root], {root: "missing.yproj"}) as session:
        assert len(session.messages) == 1


def test_nested_folders(root):
    """入れ子のフォルダでは内側の結果だけを使い、フォルダの増減を反映する。"""
    inner = root / "inner"
    write(root / "f.y", DEFINE_F)
    source = write(inner / "g.y", CALL_F)
    change = "workspace/didChangeWorkspaceFolders"
    folder = {"uri": file_uri(inner), "name": "inner"}
    for folders in ([root, inner], [inner, root]):
        with Session(folders) as session:
            assert session.codes(source)  # 外側の f は、内側の単位からは見えない
            session.notify(change, {"event": {"added": [], "removed": [folder]}})
            assert not session.codes(source)
            session.notify(change, {"event": {"added": [folder], "removed": []}})
            assert session.codes(source)
            session.notify(change, {"event": {"added": [], "removed": [folder, {"uri": file_uri(root), "name": ""}]}})
            assert not session.codes(source)


def test_references(root):
    """参照する DLL の宣言を使う。DLL の誤りは設定エラーにする。"""
    yc = find_yc()
    if yc is None:
        print("SKIP test_references: yc.exe がありません（YC_EXE で指定できます）")
        return
    library = write(root / "lib" / "math.y", "package math; public func one(): int32 { 1i32 }")
    subprocess.run([yc, "--target=dll", "-o", root / "math.dll", library], check=True)
    text = "package p; public func entrypoint(): int32 { math.one() }"
    source = write(root / "src" / "main.y", text)
    project(root / "app.yproj", sourceDirectories=["src"], references=["math.dll"])
    with Session([root]) as session:
        assert session.messages == [] and session.published == [], (session.messages, session.diagnostics)
        session.open(file_uri(source), text)
        write(root / "math.dll", "broken")
        session.watch((root / "math.dll", CHANGED))
        assert len(session.messages) == 1 and "math.dll" in session.messages[0], session.messages
        assert not session.codes(source)
        # DLL の宣言が変わると、解析し直す
        library.write_text("package math; public func two(): int32 { 2i32 }", encoding="utf-8")
        subprocess.run([yc, "--target=dll", "-o", root / "math.dll", library], check=True)
        session.watch((root / "math.dll", CHANGED))
        assert session.messages == [] and session.codes(source)
        # フォルダの外の DLL は監視しないが、次の解析で変更を反映する
        with tempfile.TemporaryDirectory() as directory:
            outside = Path(directory).resolve() / "math.dll"
            shutil.copyfile(root / "math.dll", outside)
            project(root / "app.yproj", sourceDirectories=["src"], references=[str(outside)])
            session.watch((root / "app.yproj", CHANGED))
            assert session.messages == [] and session.codes(source)
            library.write_text("package math; public func one(): int32 { 1i32 }", encoding="utf-8")
            subprocess.run([yc, "--target=dll", "-o", outside, library], check=True)
            session.change(file_uri(source), text + " ")
            assert session.messages == [] and not session.codes(source)


def test_watched_files(root):
    """監視で見つかった変更を、影響するフォルダだけに反映する。"""
    source = write(root / "a" / "src" / "sub" / "f.y", DEFINE_F)
    user = write(root / "a" / "src" / "g.y", CALL_F)
    other = write(root / "b" / "h.y", CALL_F)
    app = project(root / "a" / "app.yproj", sourceDirectories=["src"], target="dll")
    with Session([root / "a", root / "b"]) as session:
        assert not session.codes(user) and session.codes(other)
        session.open(file_uri(user), CALL_F)
        # 変更、削除、追加
        write(source, "package p; public func h() { }")
        session.watch((source, CHANGED))
        assert session.codes(user)
        assert [item["uri"] for item in session.published] == [file_uri(user)]
        write(source, DEFINE_F)
        session.watch((source, CHANGED))
        assert not session.codes(user)
        source.unlink()
        session.watch((source, DELETED))
        assert session.codes(user)
        write(source, DEFINE_F)
        session.watch((source, CREATED))
        assert not session.codes(user)
        # ディレクトリの移動は、ディレクトリの変更だけが届く
        moved = root / "moved"
        source.parent.rename(moved)
        session.watch((source.parent, DELETED))
        assert session.codes(user)
        moved.rename(source.parent)
        session.watch((source.parent, CREATED))
        assert not session.codes(user)
        # 内容が変わっていない場合と、解析に関係ないファイルの場合は、解析しない
        session.watch((source, CHANGED), (app, CHANGED), (root / "a" / "x.dll", CREATED), (root / "a" / "x.txt", DELETED))
        assert session.published == [] and session.messages == []
        # 開いている文書は、未保存の内容を優先する
        write(user, "package p; public func g() { ")
        session.watch((user, CHANGED))
        assert not session.codes(user)
        # プロジェクトファイルの変更と、設定エラー
        project(app, sourceDirectories=["src"])
        session.watch((app, CHANGED))
        assert session.codes(app) == [MISSING_ENTRYPOINT]
        write(app, "{")
        session.watch((app, CHANGED))
        assert len(session.messages) == 1 and session.codes(app) == [MISSING_ENTRYPOINT]
        project(app, sourceDirectories=["src"], target="dll")
        session.watch((app, CHANGED))
        assert session.messages == [] and not session.codes(app)


def test_files_outside_folder(root):
    """フォルダの外の入力とプロジェクトは、次に解析するときに変更を反映する。"""
    folder = root / "work"
    source = write(root / "lib" / "f.y", DEFINE_F)
    user = write(folder / "g.y", CALL_F)
    app = project(root / "app.yproj", sourceDirectories=["lib", "work"], target="dll")
    with Session([folder], {folder: "../app.yproj"}) as session:
        assert session.messages == [] and session.published == []
        session.open(file_uri(user), CALL_F)
        write(source, "package p; public func changed() { }")
        session.change(file_uri(user), CALL_F + " ", 2)
        assert session.codes(user)
        write(source, DEFINE_F)
        session.change(file_uri(user), CALL_F, 3)
        assert not session.codes(user)
        project(app, sourceDirectories=["lib", "work"])
        session.change(file_uri(user), CALL_F + " ", 4)
        assert session.codes(app) == [MISSING_ENTRYPOINT]


def test_batched_changes(_):
    """続けて届いた変更はまとめて解析し、最新の版の結果だけを公開する。"""
    uri = "untitled:Untitled-1"
    with Session() as session:
        session.published.clear()
        notify(session.process, "textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "y-lang", "version": 1, "text": "package p; #"}})
        requests = []
        for version in range(2, 12):
            text = "package p; #" if version < 11 else "package p; // ok"
            notify(session.process, "textDocument/didChange", {"textDocument": {"uri": uri, "version": version}, "contentChanges": [{"text": text}]})
            requests.append(session.start("textDocument/semanticTokens/full", {"textDocument": {"uri": uri}}))
        results = [session.wait(identifier)["data"] for identifier in requests]
        assert [item["version"] for item in session.published] == [11], session.published
        assert session.diagnostics[uri] == []
        # どの要求にも、最新の内容のトークンを返す
        assert results[0] and all(result == results[0] for result in results)


def test_changes_during_analysis(root):
    """解析中に届いた変更を反映し、古い版の結果は公開しない。"""
    large = "package p; " + "".join(f"public func f{i}(): int32 {{ {i}i32 + {i}i32 }}\n" for i in range(20000))
    source = write(root / "a.y", large)
    uri = file_uri(source)
    with Session([root]) as session:
        session.open(uri, large)
        session.published.clear()
        last = 40
        for version in range(2, last + 1):
            text = large if version < last else DEFINE_F
            notify(session.process, "textDocument/didChange", {"textDocument": {"uri": uri, "version": version}, "contentChanges": [{"text": text}]})
            time.sleep(0.03)
        assert session.tokens(uri)
        versions = [item["version"] for item in session.published]
        # 途中の版が公開されることはあるが、順序は戻らず、最後は最新になる
        assert versions == sorted(versions) and versions[-1] == last, versions


def test_abi_mismatch(root):
    """一緒に使えない ABI ID の DLL は、設定エラーにする。形式 2 のプロジェクトも読める。"""
    yc = find_yc()
    if yc is None:
        print("SKIP test_abi_mismatch: yc.exe がありません（YC_EXE で指定できます）")
        return
    library = write(root / "lib" / "lib.y", "package lib; public func one(): int32 { 1i32 }")
    user = write(root / "lib" / "user.y", "package user; public func two(): int32 { lib.one() }")

    def build(digit):
        """ABI ID を指定して lib.dll を作る。"""
        identifier = "-".join(digit * length for length in (8, 4, 4, 4, 12))
        subprocess.run([yc, "--target=dll", f"--id={identifier}", "-o", root / "lib.dll", library], check=True)

    build("1")
    subprocess.run([yc, "--target=dll", "-r", root / "lib.dll", "-o", root / "user.dll", user], check=True)
    text = "package p; public func f(): int32 { user.two() }"
    source = write(root / "src" / "main.y", text)
    project(root / "app.yproj", version=2, sourceDirectories=["src"], references=["lib.dll", "user.dll"],
        target="dll", id="33333333-3333-3333-3333-333333333333")
    with Session([root]) as session:
        assert session.messages == [] and session.published == [], (session.messages, session.diagnostics)
        session.open(file_uri(source), text)
        build("2")
        session.watch((root / "lib.dll", CHANGED))
        assert len(session.messages) == 1 and "ABI ID" in session.messages[0] and "user.dll" in session.messages[0], session.messages
        build("1")
        session.watch((root / "lib.dll", CHANGED))
        assert session.messages == [] and not session.codes(source), session.messages


def test_standard_library(root):
    """yls.exe と同じフォルダの y-std.dll を自動参照する。無い場合は、名前のエラーがあるときに 1 回だけ知らせる。"""
    yc = find_yc()
    if yc is None:
        print("SKIP test_standard_library: yc.exe がありません（YC_EXE で指定できます）")
        return
    tools = root / "tools"
    tools.mkdir()
    yls = find_yls()
    for name in ("yls.exe", "yca.dll"):
        shutil.copy(yls.with_name(name), tools / name)
    executable = tools / "yls.exe"
    library = tools / "y-std.dll"
    source = write(root / "std.y", "package std; public func value(): int32 { 3 }")
    subprocess.run([yc, "--no-std", "--target=dll", "-o", root / "y-std.dll", source], check=True)

    text = "package p; public func f(): int32 { std.value() }"
    plain = root / "plain"
    main = write(plain / "main.y", text)
    disabled = root / "disabled"
    other = write(disabled / "src" / "main.y", text)
    project(disabled / "app.yproj", version=2, sourceDirectories=["src"], target="dll", standardLibrary=False)
    loose = "untitled:Untitled-1"

    # 無い場合。自動参照しないプロジェクトでは知らせない
    with Session([disabled], executable=executable) as session:
        session.open(file_uri(other), text)
        assert session.codes(other) and session.messages == [] and session.notes == [], (session.messages, session.notes)
    with Session([plain], executable=executable) as session:
        assert len(session.notes) == 1 and "y-std.dll" in session.notes[0] and session.messages == [], (session.messages, session.notes)
        session.open(file_uri(main), text)
        session.change(file_uri(main), "package p;")
        assert not session.codes(main)
        session.change(file_uri(main), text, 3)
        assert session.codes(main) and session.notes == [], session.notes
        # 後から置いた場合は、次の解析で使う
        shutil.copy(root / "y-std.dll", library)
        session.change(file_uri(main), text + " ", 4)
        assert not session.codes(main) and session.messages == [] and session.notes == [], (session.messages, session.notes)

    with Session([plain, disabled], executable=executable) as session:
        session.open(file_uri(main), text)
        session.open(file_uri(other), text)
        session.open(loose, text)
        assert not session.codes(main) and session.codes(other) and session.messages == [], session.messages
        assert session.diagnostics.get(loose) == [], session.diagnostics

    # 壊れている場合は設定エラー
    library.write_bytes(b"text")
    with Session([plain], executable=executable) as session:
        assert len(session.messages) == 1 and "y-std.dll" in session.messages[0], session.messages
        session.open(loose, text)
        assert session.messages == [], session.messages
    with Session(executable=executable) as session:
        session.open(loose, text)
        assert len(session.messages) == 1 and "y-std.dll" in session.messages[0], session.messages


def test_shutdown_with_pending_work(_):
    """解析を待っている要求に応答してから終了する。shutdown が無い場合は、終了コードを 1 にする。"""
    uri = "untitled:Untitled-1"
    opened = {"textDocument": {"uri": uri, "languageId": "y-lang", "version": 1, "text": "package p;"}}
    with Session() as session:
        notify(session.process, "textDocument/didOpen", opened)
        tokens = session.start("textDocument/semanticTokens/full", {"textDocument": {"uri": uri}})
        shutdown = session.start("shutdown")
        assert session.wait(tokens) is None and session.wait(shutdown) is None
    for finish in (lambda process: notify(process, "exit"), lambda process: None):
        process = subprocess.Popen([find_yls()], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        send(process, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        receive(process)
        notify(process, "textDocument/didOpen", opened)
        finish(process)
        process.communicate(timeout=5)
        assert process.returncode == 1


def main():
    """すべてのテストを、それぞれ新しい一時フォルダで実行する。"""
    sys.stdout.reconfigure(encoding="utf-8")
    for name, test in list(globals().items()):
        if name.startswith("test_"):
            with tempfile.TemporaryDirectory() as directory:
                test(Path(directory).resolve())


if __name__ == "__main__":
    main()
