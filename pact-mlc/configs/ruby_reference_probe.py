"""Diagnostic wrapper for the unchanged upstream Ruby random-test config.

The explicit watchdog override is reported in config.ini, not a protocol fix.
Use --abs-max-tick as well to bound the complete diagnostic simulation.
"""
import argparse
from pathlib import Path
import runpy
import sys
from m5.objects import RubyTester

parser=argparse.ArgumentParser(add_help=False)
parser.add_argument('--tester-deadlock-cycles',type=int,default=50_000)
args,remaining=parser.parse_known_args()
if args.tester_deadlock_cycles<=0:parser.error('watchdog must be positive')
RubyTester.deadlock_threshold=args.tester_deadlock_cycles
script=Path(__file__).resolve().parents[1]/'gem5/configs/example/ruby_random_test.py'
sys.argv=[str(script),*remaining]
# runpy does not reproduce gem5.main's script-directory import path setup.
sys.path.insert(0,str(script.parent.parent))
runpy.run_path(str(script),run_name='__m5_main__')
