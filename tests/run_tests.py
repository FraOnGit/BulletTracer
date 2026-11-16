#!/usr/bin/env python3
"""Compile the affected production methods against minimal engine test doubles.

The DLL requires Windows and ZHMModSDK. This harness extracts the current method
bodies and type definitions so it tests production logic without copying it or
adding test-only interfaces to the plugin. It does not validate the game ABI.

The compiler is $CXX (default: c++), with $CXXFLAGS added. GCC and Clang are driven
with their own flags; MSVC (CXX=cl, from a Developer Command Prompt) with its own.
"""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def block(source, marker):
    start = source.index(marker)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def words(value):
    """Split a command line. On Windows backslashes are path separators, not escapes, and a path
    with spaces is written in double quotes, which are not part of the word."""
    if os.name != "nt":
        return shlex.split(value)
    return [word[1:-1] if len(word) >= 2 and word[0] == word[-1] == '"' else word
            for word in shlex.split(value, posix=False)]


def compile_command(cpp, binary):
    compiler = words(os.environ.get("CXX", "c++"))
    extra = words(os.environ.get("CXXFLAGS", ""))
    # The detour takes the game's parameters and uses none of them: not a defect of the harness.
    if Path(compiler[0]).stem.lower() == "cl":
        return compiler + ["/nologo", "/std:c++17", "/EHsc", "/W4", "/WX", "/wd4100"] + extra + [
            str(cpp), f"/Fe{binary}", f"/Fo{binary.with_suffix('.obj')}"]
    return compiler + ["-std=c++17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                       "-pthread"] + extra + [str(cpp), "-o", str(binary)]


def main():
    source = (ROOT / "Src/BulletTracer.cpp").read_text(encoding="utf-8")
    header = (ROOT / "Src/BulletTracer.h").read_text(encoding="utf-8")
    constants = source[source.index("constexpr size_t kMaxTraces"):
                       source.index("using SetUpFn")]
    definitions = "\n".join(block(header, name) + ";" for name in
                            ("enum class EKind", "struct NewProjectile", "struct Trace"))
    methods = "\n".join(block(source, name) for name in (
        "float Distance(", "bool IsDartAmmo(", "BulletTracer::~BulletTracer()",
        "void BulletTracer::ProjectileSetUp(", "void BulletTracer::OnFrameUpdate(",
        "void BulletTracer::OnEnabledChanged()",
        "void BulletTracer::UpdateDisabled()", "void BulletTracer::StopTracing()",
        "void BulletTracer::UpdateTraces(",
        "void BulletTracer::TrimTraces()", "void BulletTracer::DrawTraces(",
        "void BulletTracer::SetInfiniteAmmo()", "void BulletTracer::DisableInfiniteAmmo()",
        "void BulletTracer::RemoveCrippleBox()",
        "DEFINE_PLUGIN_DETOUR(BulletTracer, void, OnClearScene,"))
    harness = (ROOT / "tests/regression.cpp.in").read_text(encoding="utf-8")
    harness = harness.replace("// PRODUCTION_CONSTANTS", constants)
    harness = harness.replace("// PRODUCTION_TYPES", definitions)
    harness = harness.replace("// PRODUCTION_METHODS", methods)
    with tempfile.TemporaryDirectory(prefix="bullettracer-tests-") as directory:
        cpp = Path(directory) / "regression.cpp"
        binary = Path(directory) / ("regression.exe" if os.name == "nt" else "regression")
        cpp.write_text(harness, encoding="utf-8")
        # A test that deadlocks must fail, not hang the run.
        subprocess.run(compile_command(cpp, binary), check=True, timeout=600)
        subprocess.run([str(binary)], check=True, timeout=120)


if __name__ == "__main__":
    main()
