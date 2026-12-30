#!/usr/bin/env python3
from pathlib import Path
import subprocess,tempfile
p=Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='musicnotes-motion-') as tmp:
 for name in ['MotionTests','OverlayPolicyTests','ReferenceRenderTests']:
  binary=Path(tmp)/name
  frameworks=['-framework','CoreGraphics'] if name=='ReferenceRenderTests' else []
  subprocess.run(['xcrun','clang++','-std=c++17','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',*frameworks,str(p/(name+'.cpp')),'-o',str(binary)],check=True)
  subprocess.run([str(binary)],check=True)
