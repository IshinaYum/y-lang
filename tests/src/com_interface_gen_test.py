"""Verify COM interface generation against Clang and Windows SDK declarations."""

import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
SCRIPT = ROOT / "tools" / "com_interface_gen.py"
CLANG = os.environ.get("CLANG", "clang.exe")
SDK = Path(os.environ["WindowsSdkDir"]) / "Include" / os.environ["WindowsSDKVersion"].strip("\\") / "um"


class ComInterfaceGeneratorTest(unittest.TestCase):
    """Exercise complete generated declarations and failure behavior."""

    def run_generator(self, header, interface, *options):
        """Run the generator using the configured Windows Clang."""
        return subprocess.run(
            [sys.executable, str(SCRIPT), str(header), interface, "--clang", CLANG, *options],
            capture_output=True, encoding="utf-8", errors="replace", check=False,
            env={**os.environ, "PYTHONUTF8": "1"})

    def test_device_from_windows_sdk(self):
        """Generate the real D3D11 device with its IID and ABI types."""
        result = self.run_generator(SDK / "d3d11.h", "ID3D11Device")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('ID3D11Device iid "db6f6ddb-ac77-4e88-8253-819df9bbf140"', result.stdout)
        methods = re.findall(r"^    public method (\w+)\(", result.stdout, re.MULTILINE)
        self.assertEqual(len(methods), 40)
        self.assertEqual(methods[0], "CreateBuffer")
        self.assertEqual(methods[-1], "GetExceptionMode")
        self.assertNotIn("QueryInterface", result.stdout)
        self.assertRegex(result.stdout, r"method GetFeatureLevel\(\): (?:u?int32);")
        self.assertIn("arg_1_ReturnedInterface: handle", result.stdout)

    def test_derived_interface_preserves_inherited_slots(self):
        """Expand inherited methods before the derived declaration's methods."""
        result = self.run_generator(SDK / "d3d11.h", "ID3D11Texture2D")
        self.assertEqual(result.returncode, 0, result.stderr)
        methods = re.findall(r"^    public method (\w+)\(", result.stdout, re.MULTILINE)
        self.assertEqual(methods, ["GetDevice", "GetPrivateData", "SetPrivateData",
                                   "SetPrivateDataInterface", "GetType",
                                   "SetEvictionPriority", "GetEvictionPriority", "GetDesc"])

    def test_unsupported_value_type_does_not_replace_output(self):
        """Reject a by-value structure without overwriting an existing file."""
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            header = path / "test.h"
            header.write_text(
                '#include <unknwn.h>\n'
                'struct Value { int x; int y; };\n'
                'struct __declspec(uuid("12345678-1234-1234-1234-123456789abc")) '
                'IExample : IUnknown { virtual Value Read() = 0; };\n', encoding="utf-8")
            output = path / "out.y"
            output.write_text("unchanged", encoding="utf-8")
            result = self.run_generator(header, "IExample", "--output", str(output))
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("IExample::Read", result.stderr)
            self.assertEqual(result.stdout, "")
            self.assertEqual(output.read_text(encoding="utf-8"), "unchanged")

    def test_missing_interface_fails(self):
        """Report an unknown interface without emitting a declaration."""
        result = self.run_generator(SDK / "d3d11.h", "IDoesNotExist")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("IDoesNotExist", result.stderr)
        self.assertEqual(result.stdout, "")

    def test_synthetic_types_and_inheritance(self):
        """Preserve the ABI categories and declaration order across inheritance."""
        with tempfile.TemporaryDirectory() as directory:
            header = Path(directory) / "test.h"
            header.write_text(
                '#include <unknwn.h>\n'
                'enum class Choice : unsigned short { A };\n'
                'struct __declspec(uuid("12345678-1234-1234-1234-123456789abc")) '
                'IBase : IUnknown { virtual int First(float x, const int& value) = 0; };\n'
                'struct __declspec(uuid("87654321-4321-4321-4321-cba987654321")) '
                'IDerived : IBase { virtual Choice Second(double value) = 0; };\n', encoding="utf-8")
            result = self.run_generator(header, "IDerived")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout.splitlines(), [
                'public com interface IDerived iid "87654321-4321-4321-4321-cba987654321" {',
                '    public method First(arg_0_x: float, arg_1_value: handle): int32;',
                '    public method Second(arg_0_value: double): uint16;',
                '}',
            ])

    def test_bool_and_overload_are_rejected(self):
        """Do not generate declarations for unsupported bool or overloaded methods."""
        for declarations in ("virtual bool Read() = 0;",
                             "virtual int Read(int x) = 0; virtual int Read(float x) = 0;"):
            with self.subTest(declarations=declarations), tempfile.TemporaryDirectory() as directory:
                header = Path(directory) / "test.h"
                header.write_text(
                    '#include <unknwn.h>\n'
                    'struct __declspec(uuid("12345678-1234-1234-1234-123456789abc")) '
                    'IExample : IUnknown { ' + declarations + ' };\n', encoding="utf-8")
                result = self.run_generator(header, "IExample")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("IExample::Read", result.stderr)
                self.assertEqual(result.stdout, "")


if __name__ == "__main__":
    unittest.main()
