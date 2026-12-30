#!/usr/bin/env python3
"""Compile the actual client and exercise its CFRunLoop/UDP path on macOS."""
import pathlib
import subprocess
import tempfile

root = pathlib.Path(__file__).resolve().parents[1]
source = (root / 'Tweak.x').read_text()
client_header = root / 'MNAudioClient.h'
client = (client_header.read_text() if client_header.exists() else
          '#define MN_MSH2_PORT' + source.split('#define MN_MSH2_PORT', 1)[1]
          .split('// ---------------------------------------------------------------- colors', 1)[0])
if (root / 'MNAppAudioClient.h').exists():
    client += '\n#include "MNAppAudioClient.h"\n'
prelude = '''#import <Foundation/Foundation.h>
#include <CoreFoundation/CoreFoundation.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <math.h>
#include <stdio.h>
static void MNWriteLog(NSString *event) { (void)event; }
'''
with tempfile.TemporaryDirectory(prefix='musicnotes-tests-') as tmp:
    generated = pathlib.Path(tmp) / 'ClientTests.mm'
    generated.write_text(prelude + client + '\n' + (root / 'Tests/ClientTests.inc').read_text())
    binary = pathlib.Path(tmp) / 'ClientTests'
    subprocess.run(['xcrun', 'clang++', '-std=c++17', '-fobjc-arc', '-Wall', '-Wextra',
                    '-Wno-unused-function', '-fsanitize=address,undefined',
                    '-I', str(root), '-framework', 'Foundation', '-framework', 'CoreFoundation',
                    str(generated), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
