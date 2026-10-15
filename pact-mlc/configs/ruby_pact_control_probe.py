"""Independent PACT_MLC control entry. Stage 0, still SRAM Entry.DataBlk.

Use unchanged upstream factory /random tester with protocol-qualified classes.
No native-array /MRAM benefit is claimed by this control-only regression.
"""
import argparse
from pathlib import Path
import runpy
import sys
import m5.objects as objects

root=Path(__file__).resolve().parents[1]
parser=argparse.ArgumentParser(add_help=False)
parser.add_argument('--tester-deadlock-cycles',type=int,default=100000)
args,remaining=parser.parse_known_args()
if args.tester_deadlock_cycles<1:raise ValueError('Positive tester watchdog required')
objects.RubyTester.deadlock_threshold=args.tester_deadlock_cycles
sys.path.insert(0,str(root/'gem5/configs'))
from ruby import MESI_Two_Level as factory
from ruby import Ruby

for role in ('L1Cache','L2Cache','DMA'):
    setattr(factory,'MESI_Two_Level_'+role+'_Controller',
            getattr(objects,'PACT_MLC_'+role+'_Controller'))
original_directories=Ruby.create_directories
def pact_directories(options,*positional):
    options.protocol='PACT_MLC'
    return original_directories(options,*positional)
factory.create_directories=pact_directories
print('PACT_CONTROL_STAGE_ZERO: official control actions; NO native MLC array binding')
sys.argv=[str(root/'gem5/configs/example/ruby_random_test.py'),*remaining]
runpy.run_path(sys.argv[0],run_name='__m5_main__')
