"""Build fwsim/build/libfwsim.so: the repo's firmware core (unchanged) plus the bridge HAL.

    python3 -m fwsim.build            # from sim/realistic
    CXX=clang++ python3 -m fwsim.build
    EQPROP_FW_SRC=/path/to/eqprop_core/src python3 -m fwsim.build   # another firmware copy

Works on Linux (g++ or clang++) and macOS (Apple clang from the Xcode command line tools).
The library keeps the .so name on both: Python's ctypes loads it by path.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
FW_DEFAULT = os.path.join(REPO, "firmware", "lib", "eqprop_core", "src")
LIB = os.path.join(HERE, "build", "libfwsim.so")
FW_SOURCES = ("drivers.cpp", "self_test.cpp", "trainer.cpp", "controller.cpp", "report.cpp",
              "weights_store.cpp", "board_map.cpp")


def firmware_dir():
    return os.environ.get("EQPROP_FW_SRC", FW_DEFAULT)


def compiler():
    cxx = os.environ.get("CXX")
    if cxx:
        return cxx
    for c in ("c++", "clang++", "g++"):
        if shutil.which(c):
            return c
    raise RuntimeError("no C++ compiler found (install g++/clang++, or the Xcode command line tools)")


def needs_build():
    if not os.path.exists(LIB):
        return True
    t = os.path.getmtime(LIB)
    fw = firmware_dir()
    srcs = [os.path.join(HERE, "bridge.cpp")] + [os.path.join(fw, f) for f in os.listdir(fw)]
    return any(os.path.getmtime(s) > t for s in srcs)


def build(verbose=True):
    fw = firmware_dir()
    if not os.path.isdir(fw):
        raise RuntimeError(f"firmware sources not found at {fw} (set EQPROP_FW_SRC)")
    os.makedirs(os.path.dirname(LIB), exist_ok=True)
    cmd = [compiler(), "-std=c++17", "-O2", "-fPIC", "-shared", "-Wall", "-Wno-unused-parameter",
           "-I", fw, os.path.join(HERE, "bridge.cpp")]
    cmd += [os.path.join(fw, f) for f in FW_SOURCES]
    cmd += ["-o", LIB]
    subprocess.run(cmd, check=True)
    if verbose:
        print(f"built {os.path.relpath(LIB)} from {fw}")
    return LIB


def ensure_built():
    if needs_build():
        build(verbose=False)
    return LIB


if __name__ == "__main__":
    try:
        build()
    except (RuntimeError, subprocess.CalledProcessError) as e:
        print(e, file=sys.stderr)
        sys.exit(1)
