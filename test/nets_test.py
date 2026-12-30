#!/usr/bin/env python3
"""The board's list of Wi-Fi networks (src/nets.cpp), checked on a Mac."""
import os, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
exe = os.path.join(tempfile.mkdtemp(), "nets")
subprocess.run(["c++", "-std=c++17", "-O2", "-fsanitize=address,undefined", "-o", exe, os.path.join(here, "nets_test.cpp"), os.path.join(here, "../src/nets.cpp")], check=True)
sys.exit(subprocess.run([exe]).returncode)
