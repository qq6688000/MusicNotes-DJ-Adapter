#!/usr/bin/env python3
from pathlib import Path
import subprocess
import tempfile
p=Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='musicnotes-capture-tests-') as tmp:
    binary=Path(tmp)/'CaptureTests'
    subprocess.run(['xcrun','clang++','-std=c++17','-fblocks','-O1','-g','-Wall','-Wextra',
                    '-Wno-unused-function','-Wno-unused-variable','-fsanitize=address,undefined',
                    '-framework','AudioToolbox','-framework','Accelerate','-framework','CoreFoundation',
                    str(p/'CaptureTests.cpp'),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
