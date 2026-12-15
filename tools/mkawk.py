#!/usr/bin/env python3
"""
mkawk.py: the two files awk (third_party/awk) makes of itself before it is
compiled, as its makefile would: the grammar through yacc (byacc, built for
the host: design.md, D17) into awkgram.tab.c and awkgram.tab.h, and the
table of its operations, proctab.c, which maketab (compiled for the host
from awk's maketab.c) writes from awkgram.tab.h. A script because maketab
writes to its standard output, and recipes don't redirect (docs/build.md).

	mkawk.py --byacc BYACC --cc HOSTCC --out DIR AWKSRC
"""
import argparse
import os
import subprocess
import sys


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument('--byacc', required=True)
	ap.add_argument('--cc', required=True)
	ap.add_argument('--out', required=True)
	ap.add_argument('src')
	a = ap.parse_args()

	os.makedirs(a.out, exist_ok=True)
	# Windows runs a program named by a relative path with / in it only if the path is whole
	a.byacc = os.path.abspath(a.byacc)
	tab = os.path.join(a.out, 'awkgram.tab.c')
	# byacc names the header after -o's file: awkgram.tab.h beside it. Its count of the
	# grammar's conflicts (awk's own, known) is said only if it fails.
	r = subprocess.run([a.byacc, '-d', '-o', tab, os.path.join(a.src, 'awkgram.y')], stderr=subprocess.PIPE)
	if r.returncode != 0:
		sys.stderr.buffer.write(r.stderr)
		return 1
	exe = os.path.abspath(os.path.join(a.out, 'maketab' + ('.exe' if os.name == 'nt' else '')))
	subprocess.run([a.cc, '-std=c17', '-O1', '-w', '-I' + a.out, '-o', exe, os.path.join(a.src, 'maketab.c')],
		check=True)
	r = subprocess.run([exe, os.path.join(a.out, 'awkgram.tab.h')], check=True, stdout=subprocess.PIPE)
	with open(os.path.join(a.out, 'proctab.c'), 'wb') as f:
		f.write(r.stdout)
	return 0


if __name__ == '__main__':
	sys.exit(main())
