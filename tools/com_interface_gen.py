"""Generate a y-lang COM interface proposal from a Windows SDK C++ header."""

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path


KEYWORDS = set("""
using import package class struct interface enum override abstract public publicted internal
protected intected instance inside private owner readonly static prop method func new this
const var if else loop while for foreach in switch case default continue break return try
catch finally throw is as lock null true false and or not object array bool int int8 int16
int32 int64 uint uint8 uint16 uint32 uint64 char char8 char16 char32 float double string
string8 string16 string32 handle cast addressof sizeof com iid
""".split())
IDENTIFIER = re.compile(r"[A-Za-z_][A-Za-z_0-9]*\Z")


class GenerationError(Exception):
    """Report input or ABI constructs that cannot be safely generated."""


def clang_run(clang, arguments, source):
    """Run Clang with a translation unit supplied on standard input."""
    command = [clang, "--target=x86_64-pc-windows-msvc", "-x", "c++", "-std=c++17",
               "-Wno-nonportable-include-path", "-Wno-ignored-attributes", *arguments, "-"]
    try:
        result = subprocess.run(command, input=source, capture_output=True,
                                encoding="utf-8", errors="replace", check=False)
    except OSError as error:
        raise GenerationError(f"Clang を実行できません: {error}") from error
    if result.stderr:
        print(result.stderr, file=sys.stderr, end="")
    if result.returncode:
        raise GenerationError(f"Clang の解析に失敗しました (終了コード {result.returncode})")
    return result.stdout


def json_objects(text):
    """Read the concatenated JSON objects emitted by Clang's AST filter."""
    decoder = json.JSONDecoder()
    offset = 0
    while True:
        while offset < len(text) and text[offset].isspace():
            offset += 1
        if offset == len(text):
            return
        try:
            obj, offset = decoder.raw_decode(text, offset)
        except json.JSONDecodeError as error:
            raise GenerationError(f"Clang の AST を解釈できません: {error}") from error
        yield obj


def interface_definition(clang, source, name):
    """Find exactly one complete definition for an unqualified interface name."""
    output = clang_run(clang, ["-fsyntax-only", "-Xclang", "-ast-dump=json",
                               "-Xclang", "-ast-dump-filter", "-Xclang", name], source)
    definitions = [obj for obj in json_objects(output)
                   if obj.get("kind") == "CXXRecordDecl" and obj.get("name") == name
                   and obj.get("completeDefinition")]
    if len(definitions) != 1:
        raise GenerationError(f"{name}: 完全な型定義を一意に特定できません ({len(definitions)} 件)")
    return definitions[0]


def collect_methods(clang, source, name):
    """Flatten the single inheritance chain without changing vtable slots."""
    seen = set()

    def collect(current):
        if current in seen:
            raise GenerationError(f"{current}: 継承が循環しています")
        seen.add(current)
        record = interface_definition(clang, source, current)
        bases = record.get("bases", [])
        if current == "IUnknown":
            if bases:
                raise GenerationError("IUnknown: 基底型がある宣言は未対応です")
            methods = []
        else:
            if len(bases) != 1 or bases[0].get("access") != "public" or bases[0].get("isVirtual"):
                raise GenerationError(f"{current}: public な単一非仮想継承のみ対応しています")
            base = bases[0]["type"]["qualType"]
            if not IDENTIFIER.fullmatch(base):
                raise GenerationError(f"{current}: 対応していない基底型 {base}")
            methods = collect(base)
        for node in record.get("inner", []):
            kind = node.get("kind")
            if node.get("isImplicit"):
                continue
            if kind in ("FieldDecl", "CXXDestructorDecl", "CXXConversionDecl"):
                raise GenerationError(f"{current}: 対応していないメンバー宣言があります ({kind})")
            if kind != "CXXMethodDecl":
                continue
            method = node.get("name", "")
            method_type = node["type"]["qualType"]
            if (not node.get("virtual") or not node.get("pure")
                    or any(child.get("kind") == "OverrideAttr" for child in node.get("inner", []))
                    or ("__attribute__((" in method_type
                        and "__attribute__((stdcall))" not in method_type)
                    or not IDENTIFIER.fullmatch(method) or method in KEYWORDS):
                raise GenerationError(f"{current}::{method}: 対応していないメソッド宣言です")
            if any(item["name"] == method for item in methods):
                raise GenerationError(f"{current}::{method}: オーバーロードまたは上書きは未対応です")
            parameters = [child for child in node.get("inner", []) if child.get("kind") == "ParmVarDecl"]
            if node.get("variadic"):
                raise GenerationError(f"{current}::{method}: 可変長引数は未対応です")
            methods.append({"owner": current, "name": method, "parameters": parameters})
        return methods

    return collect(name)


def probe(clang, source, name, methods):
    """Ask Clang to evaluate the IID and the ABI category of each method type."""
    lines = [source, """
#include <type_traits>
#include <tuple>
template<class T> struct ygen_method;
template<class R, class C, class... A> struct ygen_method<R (C::*)(A...)> {
    using result = R;
    template<int I> using arg = typename std::tuple_element<I, std::tuple<A...>>::type;
};
template<class T> constexpr int ygen_type() {
    using U = std::remove_cv_t<T>;
    if constexpr (std::is_pointer_v<T> || std::is_reference_v<T>) return 1;
    else if constexpr (std::is_void_v<U>) return 0;
    else if constexpr (std::is_same_v<U, bool>) return -1;
    else if constexpr (std::is_enum_v<U>) return ygen_type<std::underlying_type_t<U>>();
    else if constexpr (std::is_integral_v<U>) return (std::is_signed_v<U> ? 100 : 200) + sizeof(U) * 8;
    else if constexpr (std::is_same_v<U, float>) return 301;
    else if constexpr (std::is_same_v<U, double>) return 302;
    else return -1;
}
"""]
    fields = ["Data1", "Data2", "Data3"] + [f"Data4[{i}]" for i in range(8)]
    for i, field in enumerate(fields):
        lines.append(f'extern "C" const unsigned ygen_uuid_{i} = __uuidof({name}).{field};')
    for i, method in enumerate(methods):
        owner, method_name = method["owner"], method["name"]
        if owner == "IUnknown" and method_name == "QueryInterface":
            pointer = "static_cast<HRESULT (IUnknown::*)(REFIID, void **)>(&IUnknown::QueryInterface)"
        else:
            pointer = f"&{owner}::{method_name}"
        lines.append(f"using ygen_m{i} = ygen_method<decltype({pointer})>;")
        lines.append(f'extern "C" const int ygen_return_{i} = ygen_type<ygen_m{i}::result>();')
        for j in range(len(method["parameters"])):
            lines.append(f'extern "C" const int ygen_arg_{i}_{j} = ygen_type<ygen_m{i}::arg<{j}>>();')
    ir = clang_run(clang, ["-S", "-emit-llvm", "-o", "-"], "\n".join(lines))
    values = {key: int(value) for key, value in
              re.findall(r"^@(ygen_(?:uuid|return|arg)_[0-9_]+) = .*?constant i32 (-?\d+)", ir, re.MULTILINE)}
    try:
        guid = [values[f"ygen_uuid_{i}"] for i in range(11)]
        guid[0] &= 0xffffffff
        iid = (f"{guid[0]:08x}-{guid[1]:04x}-{guid[2]:04x}-"
               f"{guid[3]:02x}{guid[4]:02x}-" + "".join(f"{n:02x}" for n in guid[5:]))
        for i, method in enumerate(methods):
            method["result"] = values[f"ygen_return_{i}"]
            method["args"] = [values[f"ygen_arg_{i}_{j}"] for j in range(len(method["parameters"]))]
    except KeyError as error:
        raise GenerationError(f"Clang の ABI 解析結果が不足しています: {error}") from error
    return iid


def y_type(code, context, allow_void=False):
    """Convert a verified C++ ABI category to a y-lang proposal type."""
    types = {1: "handle", 108: "int8", 116: "int16", 132: "int32", 164: "int64",
             208: "uint8", 216: "uint16", 232: "uint32", 264: "uint64",
             301: "float", 302: "double"}
    if code == 0 and allow_void:
        return None
    if code not in types:
        raise GenerationError(f"{context}: 対応していない ABI 型です (分類 {code})")
    return types[code]


def generate(clang, header, name):
    """Generate one complete declaration or fail without producing partial output."""
    if not IDENTIFIER.fullmatch(name) or name in KEYWORDS:
        raise GenerationError(f"無効なインターフェース名: {name}")
    if not header.is_file():
        raise GenerationError(f"ヘッダーが見つかりません: {header}")
    include = str(header.resolve()).replace("\\", "\\\\").replace('"', '\\"')
    source = f'#include "{include}"\n'
    all_methods = collect_methods(clang, source, name)
    root = all_methods[:3]
    if ([method["name"] for method in root] != ["QueryInterface", "AddRef", "Release"]
            or sum(method["owner"] == "IUnknown" for method in all_methods) != 3):
        raise GenerationError("IUnknown: メソッドの順序が COM ABI と一致しません")
    root_iid = probe(clang, source, "IUnknown", root)
    signatures = [(method["result"], method["args"]) for method in root]
    if root_iid != "00000000-0000-0000-c000-000000000046" or signatures != [
            (132, [1, 1]), (232, []), (232, [])]:
        raise GenerationError("IUnknown: IID またはメソッドの ABI が一致しません")
    methods = all_methods[3:]
    iid = root_iid if name == "IUnknown" else probe(clang, source, name, methods)
    output = [f'public com interface {name} iid "{iid}" {{']
    for method in methods:
        context = f'{method["owner"]}::{method["name"]}'
        params = []
        for index, (parameter, code) in enumerate(zip(method["parameters"], method["args"])):
            param_name = parameter.get("name", str(index))
            if not IDENTIFIER.fullmatch(param_name):
                param_name = str(index)
            params.append(f'arg_{index}_{param_name}: {y_type(code, context)}')
        result = y_type(method["result"], context, allow_void=True)
        suffix = f": {result}" if result else ""
        output.append(f'    public method {method["name"]}({", ".join(params)}){suffix};')
    output.append("}")
    return "\n".join(output) + "\n"


def main():
    """Parse command-line arguments and report errors without partial output."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("header", type=Path, help="Windows SDK C++ header")
    parser.add_argument("interface", help="unqualified COM interface name")
    parser.add_argument("--clang", default="clang.exe", help="path to clang.exe")
    parser.add_argument("--output", type=Path, help="output file (default: standard output)")
    args = parser.parse_args()
    try:
        result = generate(args.clang, args.header, args.interface)
        if args.output:
            with args.output.open("w", encoding="utf-8", newline="\r\n") as output:
                output.write(result)
        else:
            sys.stdout.write(result)
    except (GenerationError, OSError) as error:
        print(f"エラー: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
