"""yls の標準入出力 LSP 通信を確認する。"""
import json
import os
import subprocess
import sys
from pathlib import Path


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


def request(process, identifier, method, params=None):
    send(process, {"jsonrpc": "2.0", "id": identifier, "method": method, "params": params or {}})
    result = receive(process)
    assert result["id"] == identifier, result
    return result


def notify(process, method, params=None):
    send(process, {"jsonrpc": "2.0", "method": method, "params": params or {}})


def main():
    exe = Path(os.environ["YLS_EXE"]) if "YLS_EXE" in os.environ else Path(__file__).resolve().parents[2] / "src" / "yls" / "x64" / "Debug" / "yls.exe"
    process = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        capabilities = request(process, 1, "initialize")["result"]["capabilities"]
        assert capabilities["textDocumentSync"] == 1
        assert capabilities["positionEncoding"] == "utf-16"
        notify(process, "initialized")
        uri = "file:///sample.y"
        notify(process, "textDocument/didOpen", {"textDocument": {"uri": uri, "languageId": "y-lang", "version": 1, "text": ""}})
        published = receive(process)
        assert published["method"] == "textDocument/publishDiagnostics"
        assert len(published["params"]["diagnostics"]) == 1
        notify(process, "textDocument/didChange", {"textDocument": {"uri": uri, "version": 2}, "contentChanges": [{"text": "package p; // 😀\n"}]})
        published = receive(process)
        assert published["params"]["diagnostics"] == []
        data = request(process, 2, "textDocument/semanticTokens/full", {"textDocument": {"uri": uri}})["result"]["data"]
        assert len(data) % 5 == 0 and data, data
        assert 5 in data[2::5], data  # emoji を含むコメントの UTF-16 長
        second = "file:///second.y"
        notify(process, "textDocument/didChange", {"textDocument": {"uri": uri, "version": 3}, "contentChanges": [{"text": "package p; public func f() { }"}]})
        assert receive(process)["params"]["diagnostics"] == []
        notify(process, "textDocument/didOpen", {"textDocument": {"uri": second, "languageId": "y-lang", "version": 1, "text": "package p; public func g() { f(); }"}})
        assert receive(process)["params"]["diagnostics"] == []
        assert receive(process)["params"]["diagnostics"] == []
        notify(process, "textDocument/didClose", {"textDocument": {"uri": uri}})
        assert receive(process)["params"]["diagnostics"] == []
        assert receive(process)["params"]["diagnostics"]  # f の定義が閉じられた
        invalid = '\ufeffpackage p; public func g() { "😀"; # }'
        notify(process, "textDocument/didChange", {"textDocument": {"uri": second, "version": 2}, "contentChanges": [{"text": invalid}]})
        diagnostics = receive(process)["params"]["diagnostics"]
        hash_column = len(invalid[:invalid.index("#")].encode("utf-16-le")) // 2
        assert any(d["range"]["start"]["character"] == hash_column for d in diagnostics), diagnostics
        assert request(process, 3, "shutdown")["result"] is None
        notify(process, "exit")
        process.stdin.close()
        assert process.wait(timeout=5) == 0, process.stderr.read()
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()


if __name__ == "__main__":
    main()
