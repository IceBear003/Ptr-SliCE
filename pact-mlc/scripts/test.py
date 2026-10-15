#!/usr/bin/env python3
"""Reproducible compiler, sanitizer, RTL and actual gem5 functional tests."""
import argparse
from datetime import datetime,timezone
import hashlib
import json
from pathlib import Path
import subprocess
import time
import sys
sys.path.insert(0,str(Path(__file__).resolve().parent))
from fingerprints import verify_native_build

ROOT=Path(__file__).resolve().parents[1]
OUT=ROOT/'results'

def source_fingerprint():
    digest=hashlib.sha256()
    digest.update(b'upstream.json');digest.update((ROOT/'upstream.json').read_bytes())
    for directory in ('core','overlay','protocol-extra','rtl','tests','configs','scripts','benchmarks'):
        for path in sorted((ROOT/directory).rglob('*')):
            if not path.is_file() or '__pycache__' in path.parts:continue
            if path.suffix not in ('.cc','.hh','.sv','.py','.c','.S','.sm','.slicc') and \
               path.name not in ('SConscript','SConsopts','Kconfig') and path.parent.name!='build_opts':continue
            digest.update(str(path.relative_to(ROOT)).encode());digest.update(path.read_bytes())
    return digest.hexdigest()

def run(name,command):
    start=time.monotonic()
    with (OUT/f'{name}.log').open('w') as log:
        result=subprocess.run(command,cwd=ROOT,stdout=log,stderr=subprocess.STDOUT)
    if result.returncode:
        print((OUT/f'{name}.log').read_text()[-12000:])
        raise RuntimeError(f'{name}: exit {result.returncode}')
    return {'name':name,'seconds':round(time.monotonic()-start,3),'log':f'results/{name}.log',
            'command':command}

def main():
    p=argparse.ArgumentParser()
    p.add_argument('--skip-gem5',action='store_true')
    p.add_argument('--loads',type=int,default=10000)
    p.add_argument('--cpu',action='store_true',help='Also run actual single-CPU ELF port probes; with --ruby add the real L1/Ruby CPU hierarchy')
    p.add_argument('--ruby',action='store_true',help='Also require PACT_RUBY_X86; run actual native LLC coherence, interfaces and official MESI reference')
    p.add_argument('--unified-ruby',action='store_true',
        help='Run ALL native, actual x86 CPU and Ruby checks with the one verified PACT_RUBY_X86 binary; implies --cpu --ruby')
    a=p.parse_args()
    if a.unified_ruby:a.cpu=a.ruby=True
    if a.cpu and a.skip_gem5:p.error('--cpu cannot be combined with --skip-gem5')
    if a.ruby and a.skip_gem5:p.error('--ruby cannot be combined with --skip-gem5')
    OUT.mkdir(exist_ok=True)
    starting_fingerprint=source_fingerprint()
    (OUT/'test-summary.json').write_text(json.dumps({'status':'running',
        'timestamp_utc':datetime.now(timezone.utc).isoformat(),
        'source_fingerprint':starting_fingerprint},indent=2)+'\n')
    identities={}
    if not a.skip_gem5:
        targets=['PACT_RUBY_X86'] if a.unified_ruby else ['PACT']+(['PACT_X86'] if a.cpu else [])+(['PACT_RUBY_X86'] if a.ruby else [])
        for target in targets:identities[target]=verify_native_build(target)
    results=[]
    results.append(run('build-identity',['python3','tests/build_identity_test.py']))
    results.append(run('native-l2-transform',['python3','scripts/make_native_l2.py','--check']))
    results.append(run('native-functional-peers-transform',['python3','scripts/make_native_peers.py','--check']))
    results.append(run('cpu-probe-elf-build',['/usr/bin/gcc-13','-O2','-std=c11','-ffreestanding',
        '-fno-builtin','-fno-stack-protector','-fno-pie','-no-pie','-nostdlib','-fno-tree-vectorize',
        '-mno-sse','-mno-sse2','-Wall','-Wextra','-Werror','benchmarks/cpu_start.S','benchmarks/cpu_probe.c',
        '-o','results/cpu_probe']))
    results.append(run('cpu-probe-native',['python3','tests/check_cpu_probe.py','results/cpu_probe','--native']))
    for suffix,extra in [('',[]),('_revoked',['-DPACT_REVOKE_CLONE'])]:
        results.append(run('shared-cpu-elf'+suffix,['/usr/bin/gcc-13','-O2','-std=c11','-ffreestanding',
            '-fno-builtin','-fno-stack-protector','-fno-pie','-no-pie','-nostdlib','-fno-tree-vectorize',
            '-mno-sse','-mno-sse2','-Wall','-Wextra','-Werror',*extra,'benchmarks/cpu_start.S',
            'benchmarks/cpu_clone.S','benchmarks/cpu_shared.c','-o','results/cpu_shared'+suffix]))
    results.append(run('shared-cpu-native',['python3','tests/check_cpu_probe.py','results/cpu_shared','--native','--shared']))
    results.append(run('core-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/core_test.cc',
        '-o','results/core_test']))
    results.append(run('core-test',['results/core_test']))
    results.append(run('deferred-plan-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/deferred_plan_test.cc',
        '-o','results/deferred_plan_test']))
    results.append(run('deferred-plan-test',['results/deferred_plan_test']))
    results.append(run('write-semantics-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/write_semantics_test.cc',
        '-o','results/write_semantics_test']))
    results.append(run('write-semantics-test',['results/write_semantics_test']))
    results.append(run('plan-commit-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/plan_commit_test.cc',
        '-o','results/plan_commit_test']))
    results.append(run('plan-commit-test',['results/plan_commit_test']))
    results.append(run('release-plan-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/release_plan_test.cc',
        '-o','results/release_plan_test']))
    results.append(run('release-plan-test',['results/release_plan_test']))
    results.append(run('victim-drain-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/victim_drain_test.cc',
        '-o','results/victim_drain_test']))
    results.append(run('victim-drain-test',['results/victim_drain_test']))
    results.append(run('directory-notify-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/directory_notify_test.cc',
        '-o','results/directory_notify_test']))
    results.append(run('directory-notify-test',['results/directory_notify_test']))
    results.append(run('tbe-ram-core-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/tbe_ram_test.cc',
        '-o','results/tbe_ram_test']))
    results.append(run('tbe-ram-core',['results/tbe_ram_test']))
    results.append(run('tbe-image-core-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/tbe_image_test.cc',
        '-o','results/tbe_image_test']))
    results.append(run('tbe-image-core',['results/tbe_image_test']))
    results.append(run('state-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/state_test.cc','-o','results/state_test']))
    results.append(run('state-test',['results/state_test']))
    results.append(run('predictor-timing-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/predictor_timing_test.cc',
        '-o','results/predictor_timing_test']))
    results.append(run('predictor-timing-test',['results/predictor_timing_test']))
    results.append(run('predictor-disabled-build',['/usr/bin/g++-13','-std=c++17','-O1','-g',
        '-fsanitize=address,undefined','-fno-omit-frame-pointer','tests/predictor_disabled_test.cc',
        '-o','results/predictor_disabled_test']))
    results.append(run('predictor-disabled-test',['results/predictor_disabled_test']))
    results.append(run('codec-compare',['python3','tests/codec_compare.py']))
    results.append(run('rtl-build-icarus',['iverilog','-g2012','-s','tb_manager','-o',
        'results/rtl_test','rtl/pact_manager.sv','rtl/tb_manager.sv']))
    results.append(run('rtl-directed',['vvp','results/rtl_test']))
    results.append(run('compact-build',['iverilog','-g2012','-s','tb_compact','-o',
        'results/compact_test','rtl/pact_manager.sv','rtl/tb_compact.sv']))
    results.append(run('compact-directed',['vvp','results/compact_test']))
    results.append(run('history-build',['iverilog','-g2012','-s','tb_history','-o',
        'results/history_test','rtl/pact_manager.sv','rtl/tb_history.sv']))
    results.append(run('history-directed',['vvp','results/history_test']))
    results.append(run('predictor-build',['iverilog','-g2012','-s','tb_predictor','-o',
        'results/predictor_test','rtl/pact_predictor.sv','rtl/tb_predictor.sv']))
    results.append(run('predictor-directed',['vvp','results/predictor_test']))
    results.append(run('sampler-build',['iverilog','-g2012','-s','tb_sampler','-o',
        'results/sampler_test','rtl/pact_sampler.sv','rtl/tb_sampler.sv']))
    results.append(run('sampler-directed',['vvp','results/sampler_test']))
    results.append(run('sampler-verilator-build',['verilator','--cc','--exe','--build',
        '-j','2','--top-module','pact_sampler_probe','--Mdir','results/obj_sampler_probe',
        'rtl/pact_sampler.sv','tests/rtl_sampler_probe.sv',str(ROOT/'tests/sampler_compare.cc'),'-CFLAGS','-std=c++17']))
    results.append(run('sampler-compare',['results/obj_sampler_probe/Vpact_sampler_probe']))
    results.append(run('bank-build',['iverilog','-g2012','-s','tb_bank','-o',
        'results/bank_test','rtl/pact_manager.sv','rtl/pact_predictor.sv',
        'rtl/pact_sampler.sv','rtl/pact_bank.sv','rtl/tb_bank.sv']))
    results.append(run('bank-directed',['vvp','results/bank_test']))
    for name in ('auto','live'):
        results.append(run('bank-'+name+'-build',['iverilog','-g2012','-s','tb_bank_'+name,'-o',
            'results/bank_'+name+'_test','rtl/pact_manager.sv','rtl/pact_predictor.sv',
            'rtl/pact_sampler.sv','rtl/pact_bank.sv','rtl/tb_bank_'+name+'.sv']))
        results.append(run('bank-'+name+'-directed',['vvp','results/bank_'+name+'_test']))
    results.append(run('bank-auto-lint',['verilator','--lint-only','--top-module','pact_bank',
        'rtl/pact_manager.sv','rtl/pact_predictor.sv','rtl/pact_sampler.sv','rtl/pact_bank.sv']))
    results.append(run('bank-auto-default-build',['iverilog','-g2012','-s','tb_bank_auto',
        '-Ptb_bank_auto.WINDOW_CYCLES=2048','-o','results/bank_auto_default_test',
        'rtl/pact_manager.sv','rtl/pact_predictor.sv','rtl/pact_sampler.sv','rtl/pact_bank.sv','rtl/tb_bank_auto.sv']))
    results.append(run('bank-auto-default-directed',['vvp','results/bank_auto_default_test']))
    results.append(run('rtl-build-verilator',['verilator','--cc','--exe','--build',
        '-j','2','-Wno-fatal','--top-module','pact_manager','-GSETS=2','-GWAYS=4',
        '-GEXTRA=1','--Mdir','results/obj_rtl','rtl/pact_manager.sv',
        str(ROOT/'tests/rtl_compare.cc'),'-CFLAGS','-std=c++17']))
    results.append(run('rtl-compare',['results/obj_rtl/Vpact_manager']))
    results.append(run('policy-build',['verilator','--cc','--exe','--build','-j','2','--public-flat-rw',
        '--top-module','pact_manager','-GSETS=2','-GWAYS=16','-GEXTRA=4','-GLIVE_PREDICTION=1',
        '--Mdir','results/obj_policy','rtl/pact_manager.sv',str(ROOT/'tests/rtl_policy_compare.cc'),
        '-CFLAGS','-std=c++17']))
    results.append(run('policy-compare',['results/obj_policy/Vpact_manager']))
    data_sources=['rtl/pact_data_pkg.sv','rtl/pact_array.sv','rtl/pact_manager.sv',
        'rtl/pact_predictor.sv','rtl/pact_sampler.sv','rtl/pact_bank.sv','rtl/pact_cache_data.sv']
    results.append(run('cache-data-lint',['verilator','--lint-only','--top-module','pact_cache_data',*data_sources]))
    results.append(run('cache-data-icarus',['iverilog','-g2012','-s','pact_cache_data','-o',
        'results/cache-data-elaborated',*data_sources]))
    results.append(run('rtl-data-codec-build',['verilator','--cc','--exe','--build','-j','2',
        '--top-module','data_codec_probe','--Mdir','results/obj_data_codec',
        'rtl/pact_data_pkg.sv','tests/data_codec_probe.sv',str(ROOT/'tests/rtl_data_codec.cc'),'-CFLAGS','-std=c++17']))
    results.append(run('rtl-data-codec',['results/obj_data_codec/Vdata_codec_probe']))
    tbe_sources=['rtl/pact_data_pkg.sv','rtl/pact_tbe_ram.sv','tests/rtl_tbe_probe.sv']
    results.append(run('tbe-ram-lint',['verilator','--lint-only','--top-module','pact_tbe_probe',*tbe_sources]))
    results.append(run('tbe-ram-icarus',['iverilog','-g2012','-s','pact_tbe_probe','-o','results/tbe-ram-elaborated',*tbe_sources]))
    for name,slots in [('eight',8),('single',1)]:
        obj='results/obj_tbe_ram_'+name
        results.append(run('tbe-ram-'+name+'-build',['verilator','--cc','--exe','--build','-j','2',
            '--public-flat-rw','--top-module','pact_tbe_probe','-GSLOTS='+str(slots),
            '--Mdir',obj,*tbe_sources,str(ROOT/'tests/rtl_tbe_ram.cc'),
            '-CFLAGS','-std=c++17 -DPACT_TBE_SLOTS='+str(slots)]))
        results.append(run('tbe-ram-'+name,[obj+'/Vpact_tbe_probe']))
    for name,extra,cflags in [('local',[],'-std=c++17'),
            ('bank5',['-GBANK_BITS=3','-GBANK_ID=5'],'-std=c++17 -DPACT_TEST_BANK_BITS=3 -DPACT_TEST_BANK_ID=5')]:
        obj='results/obj_cache_data_'+name
        results.append(run('rtl-cache-data-'+name+'-build',['verilator','--cc','--exe','--build','-j','2',
            '--public-flat-rw','--top-module','pact_cache_data','-GSETS=2','-GWAYS=4','-GEXTRA=1',
            '-GWINDOW_CYCLES=64',*extra,'--Mdir',obj,*data_sources,str(ROOT/'tests/rtl_cache_data.cc'),'-CFLAGS',cflags]))
        results.append(run('rtl-cache-data-'+name,[obj+'/Vpact_cache_data']))
    victim_sources=['rtl/pact_data_pkg.sv','rtl/pact_victim_drain.sv']
    results.append(run('victim-drain-lint',['verilator','--lint-only','--top-module','pact_victim_drain',*victim_sources]))
    results.append(run('victim-drain-icarus',['iverilog','-g2012','-s','pact_victim_drain','-o',
        'results/victim-drain-elaborated',*victim_sources]))
    results.append(run('victim-drain-build',['verilator','--cc','--exe','--build','-j','2',
        '--public-flat-rw','--top-module','pact_victim_drain','--Mdir','results/obj_victim_drain',
        *victim_sources,str(ROOT/'tests/rtl_victim_drain.cc'),'-CFLAGS','-std=c++17 -Wall -Wextra -Werror']))
    results.append(run('victim-drain-check',['results/obj_victim_drain/Vpact_victim_drain']))
    exit_sources=['rtl/pact_data_pkg.sv','rtl/pact_exit_buffer.sv']
    results.append(run('exit-buffer-lint',['verilator','--lint-only','--top-module','pact_exit_buffer',*exit_sources]))
    results.append(run('exit-buffer-icarus',['iverilog','-g2012','-s','pact_exit_buffer','-o','results/exit-buffer-elaborated',*exit_sources]))
    for name,slots in [('four',4),('single',1)]:
        obj='results/obj_exit_'+name
        results.append(run('exit-buffer-'+name+'-build',['verilator','--cc','--exe','--build','-j','2',
            '--public-flat-rw','--top-module','pact_exit_buffer','-GSLOTS='+str(slots),'--Mdir',obj,
            *exit_sources,str(ROOT/'tests/rtl_exit_buffer.cc'),'-CFLAGS','-std=c++17 -DPACT_EXIT_SLOTS='+str(slots)]))
        results.append(run('exit-buffer-'+name,[obj+'/Vpact_exit_buffer']))
    for name,slots in [('four',4),('two',2)]:
        obj='results/obj_exit_reservations_'+name
        results.append(run('exit-reservations-'+name+'-build',['verilator','--cc','--exe','--build','-j','2',
            '--public-flat-rw','--top-module','pact_exit_buffer','-GSLOTS='+str(slots),'-GRESERVATIONS=1','--Mdir',obj,
            *exit_sources,str(ROOT/'tests/rtl_exit_reservations.cc'),'-CFLAGS','-std=c++17 -DPACT_EXIT_SLOTS='+str(slots)]))
        results.append(run('exit-reservations-'+name,[obj+'/Vpact_exit_buffer']))
    multi_sources=[*data_sources,'rtl/pact_tbe_ram.sv','rtl/pact_exit_buffer.sv','rtl/pact_cache_multi.sv']
    results.append(run('cache-multi-lint',['verilator','--lint-only','--top-module','pact_cache_multi',*multi_sources]))
    results.append(run('cache-multi-icarus',['iverilog','-g2012','-s','pact_cache_multi','-o','results/cache-multi-elaborated',*multi_sources]))
    for name,extra,cflags in [('reserved',[],'-std=c++17'),
            ('eight',['-GRESERVED=0'],'-std=c++17 -DPACT_NORMAL_LIMIT=8'),
            ('bank5',['-GBANK_BITS=3','-GBANK_ID=5'],'-std=c++17 -DPACT_MULTI_BANK_BITS=3 -DPACT_MULTI_BANK_ID=5')]:
        obj='results/obj_cache_multi_'+name
        results.append(run('rtl-cache-multi-'+name+'-build',['verilator','--cc','--exe','--build','-j','2',
            '--public-flat-rw','--top-module','pact_cache_multi','-GSETS=2','-GWAYS=4','-GEXTRA=1',
            '-GWINDOW_CYCLES=64',*extra,'--Mdir',obj,*multi_sources,str(ROOT/'tests/rtl_cache_multi.cc'),'-CFLAGS',cflags]))
        results.append(run('rtl-cache-multi-'+name,[obj+'/Vpact_cache_multi']))
    if not a.skip_gem5:
        binary=ROOT/('gem5/build/PACT_RUBY_X86/gem5.opt' if a.unified_ruby else 'gem5/build/PACT/gem5.opt')
        if not binary.is_file():raise RuntimeError('Build gem5 first: scripts/build.py')
        for name,opts in [('hybrid',[]),('owner-first',['--owner-first']),
                          ('pair',['--pair-only']),('pair-owner-first',['--pair-only','--owner-first']),
                          ('single-zero',['--fault-bit','0']),('single-last',['--fault-bit','575','--owner-first'])]:
            output=OUT/('retirement-'+name)
            results.append(run('gem5-retirement-'+name,[str(binary),'-d',str(output),str(ROOT/'configs/retirement_probe.py'),*opts]))
            results.append(run('retirement-check-'+name,['python3','tests/check_retirement.py',str(output),str(OUT/('gem5-retirement-'+name+'.log'))]))
            results.append(run('retirement-trace-'+name,['python3','tests/check_trace.py',str(output)]))
        results.append(run('retirement-negative',['python3','tests/check_retirement_negative.py',str(binary)]))
        for name,opts in [('hs-main',[]),('hs-side',['--release-side']),('pair',['--pair-only'])]:
            output=OUT/('release-'+name)
            results.append(run('gem5-release-'+name,[str(binary),'-d',str(output),str(ROOT/'configs/release_probe.py'),*opts]))
            results.append(run('release-check-'+name,['python3','tests/check_release.py',str(output),str(OUT/('gem5-release-'+name+'.log'))]))
            results.append(run('release-trace-'+name,['python3','tests/check_trace.py',str(output)]))
        results.append(run('release-negative',['python3','tests/check_release_negative.py',str(binary)]))
        results.append(run('address-boundary',['python3','tests/check_address_boundary.py',str(binary)]))
        if a.ruby:
            ruby_binary=ROOT/'gem5/build/PACT_RUBY_X86/gem5.opt'
            for sources,sets in ((2,4),(8,2)):
                name='ruby-native-llc-'+str(sources);output=OUT/name
                results.append(run('gem5-'+name,[str(ruby_binary),'-d',str(output),
                    str(ROOT/'configs/ruby_native_llc_probe.py'),'--num-cpus',str(sources),
                    '--native-sets',str(sets),'--maxloads','1000','--mem-size','1MiB']))
                results.append(run(name+'-check',['python3','tests/check_ruby_native_llc.py',str(output),
                    str(OUT/('gem5-'+name+'.log')),str(sources)]))
                results.append(run(name+'-trace',['python3','tests/check_trace.py',str(output)]))
            for sources,capacity in ((n,c) for n in (2,8) for c in (0,2,4)):
                name='ruby-hybrid-llc-'+str(sources)+('-finite'+str(capacity) if capacity else '')
                output=OUT/name;finite=['--finite-buffers',str(capacity)] if capacity else []
                results.append(run('gem5-'+name,[str(ruby_binary),'-d',str(output),
                    str(ROOT/'configs/ruby_native_llc_probe.py'),'--hybrid',
                    '--num-cpus',str(sources),'--native-sets','2','--native-ways','2',
                    '--native-extra-tags','1','--maxloads','1000','--mem-size','1MiB',*finite]))
                results.append(run(name+'-check',['python3','tests/check_ruby_hybrid_transport.py',
                    str(output),str(OUT/('gem5-'+name+'.log')),
                    *(['--require-finite',str(capacity)] if capacity else [])]))
                results.append(run(name+'-trace',['python3','tests/check_trace.py',str(output)]))
            name='ruby-coherent-hs';output=OUT/name
            results.append(run('gem5-'+name,[str(ruby_binary),'-d',str(output),
                str(ROOT/'configs/ruby_native_llc_probe.py'),'--coherent-training','--mem-size','1MiB']))
            results.append(run(name+'-check',['python3','tests/check_ruby_hybrid_transport.py',
                str(output),str(OUT/('gem5-'+name+'.log')),'--require-shared']))
            results.append(run(name+'-trace',['python3','tests/check_trace.py',str(output)]))
            for capacity in (0,2,4):
                name='ruby-coherent-two-victims'+('-finite'+str(capacity) if capacity else '')
                output=OUT/name;finite=['--finite-buffers',str(capacity)] if capacity else []
                results.append(run('gem5-'+name,[str(ruby_binary),'-d',str(output),
                    str(ROOT/'configs/ruby_native_llc_probe.py'),'--coherent-two-victims',
                    '--mem-size','1MiB',*finite]))
                results.append(run(name+'-check',['python3','tests/check_ruby_hybrid_transport.py',
                    str(output),str(OUT/('gem5-'+name+'.log')),'--require-two-victims',
                    *(['--require-finite',str(capacity)] if capacity else [])]))
                results.append(run(name+'-trace',['python3','tests/check_trace.py',str(output)]))
            for capacity in (0,2):
                name='ruby-coherent-functional'+('-finite2' if capacity else '')
                output=OUT/name;finite=['--finite-buffers','2'] if capacity else []
                results.append(run('gem5-'+name,[str(ruby_binary),'-d',str(output),
                    str(ROOT/'configs/ruby_native_llc_probe.py'),'--coherent-functional','--mem-size','1MiB',*finite]))
                results.append(run(name+'-check',['python3','tests/check_coherent_functional.py',
                    str(output),str(OUT/('gem5-'+name+'.log'))]))
                results.append(run(name+'-trace',['python3','tests/check_trace.py',str(output)]))
            results.append(run('coherent-functional-negative',['python3','tests/check_coherent_functional_negative.py',str(ruby_binary)]))
            results.append(run('coherent-warm-checkpoint',['python3','tests/check_coherent_checkpoint.py',str(ruby_binary)]))
            results.append(run('coherent-warm-checkpoint-trace',['python3','tests/check_trace.py',str(OUT/'coherent-warm-restored')]))
            for name,opts in [('hybrid',[]),('pair',['--pair-only']),('fractional',['--memory-latency','30.125ns'])]:
                output=OUT/('ruby-data-'+name)
                results.append(run('gem5-ruby-data-'+name,[str(ruby_binary),'-d',str(output),str(ROOT/'configs/ruby_data_probe.py'),*opts]))
                results.append(run('ruby-data-check-'+name,['python3','tests/check_ruby_data.py',str(output),str(OUT/('gem5-ruby-data-'+name+'.log'))]))
                results.append(run('ruby-data-trace-'+name,['python3','tests/check_trace.py',str(output)]))
            results.append(run('ruby-data-negative',['python3','tests/check_ruby_data_negative.py']))
            # Stage-zero PACT namespace /control scaffolding only. It still
            # uses official Entry.DataBlk and is not a native MLC LLC proof.
            for sources in (2,8):
                name='ruby-pact-control-'+str(sources);output=OUT/name
                results.append(run('gem5-'+name,[str(ruby_binary),'-d',str(output),
                    str(ROOT/'configs/ruby_pact_control_probe.py'),'--num-cpus',str(sources),
                    '--num-l2caches','1','--maxloads','1000','--mem-size','1MiB',
                    '--sys-clock','1GHz','--ruby-clock','1GHz','--abs-max-tick','5000000']))
                results.append(run('check-'+name,['python3','tests/check_ruby_pact_control.py',
                    str(output),str(OUT/('gem5-'+name+'.log')),str(sources)]))
            for sources in (2,8):
                name='ruby-baseline-'+str(sources);output=OUT/name
                config=ROOT/('gem5/configs/example/ruby_random_test.py' if sources==2 else 'configs/ruby_reference_probe.py')
                diagnostic=[] if sources==2 else ['--debug-flags=RubyTest','--debug-start=90000','--debug-file=trace.log']
                limits=[] if sources==2 else ['--tester-deadlock-cycles','100000']
                results.append(run('gem5-'+name,[str(ruby_binary),*diagnostic,'-d',str(output),str(config),*limits,
                    '--num-cpus',str(sources),
                    '--num-l2caches','1','--maxloads','1000','--mem-size','1MiB',
                    # The unchanged upstream tester fixes one tick to 1 ns.
                    # 2 GHz would silently round its 0.5 ns period to one tick.
                    # This is a correctness reference, not a timing comparison.
                    '--sys-clock','1GHz','--ruby-clock','1GHz','--abs-max-tick','5000000']))
                results.append(run('check-'+name,['python3','tests/check_ruby_baseline.py',str(output),str(OUT/('gem5-'+name+'.log')),
                    str(sources),str(50000 if sources==2 else 100000)]))
            results.append(run('ruby-original-watchdog-alarm',['python3','tests/check_ruby_default_alarm.py']))
            results.append(run('ruby-watchdog-progress',['python3','tests/check_ruby_watchdog.py',
                str(OUT/'ruby-baseline-8-default-alarm.log'),str(OUT/'ruby-baseline-8'),str(OUT/'gem5-ruby-baseline-8.log')]))
        if a.cpu:
            cpu_binary=ROOT/('gem5/build/PACT_RUBY_X86/gem5.opt' if a.unified_ruby else 'gem5/build/PACT_X86/gem5.opt')
            if not cpu_binary.is_file():raise RuntimeError('Build actual CPU first: scripts/build.py --target PACT_X86')
            for name,opts in [('hybrid',[]),('pair',['--pair-only']),('no-delta',['--no-delta']),
                    ('fractional',['--memory-latency','30.125ns'])]:
                output=OUT/('cpu-'+name)
                results.append(run('gem5-cpu-'+name,[str(cpu_binary),'-d',str(output),str(ROOT/'configs/cpu_probe.py'),
                    '--binary',str(OUT/'cpu_probe'),*opts]))
                results.append(run('cpu-check-'+name,['python3','tests/check_cpu_probe.py',str(output)]))
                results.append(run('cpu-trace-'+name,['python3','tests/check_trace.py',str(output)]))
                if name!='pair':results.append(run('cpu-prediction-trace-'+name,
                    ['python3','tests/check_predictor_trace.py',str(output)]))
        if a.cpu and a.ruby:
            # Genuine instruction execution through private L1 / real Ruby /
            # encoded LLC, distinct from the legacy no-L1 native port probe.
            coherent_binary=ROOT/'gem5/build/PACT_RUBY_X86/gem5.opt'
            for name,opts in [('reference',['--policy','reference']),('pair',['--policy','pair']),
                    ('hybrid',[]),('no-delta',['--no-delta']),('finite2',['--finite-buffers','2']),
                    ('fractional',['--memory-latency','30.125ns']),
                    ('bank8',['--native-banks','8','--native-sets','2'])]:
                output=OUT/('coherent-cpu-'+name)
                results.append(run('coherent-cpu-'+name,[str(coherent_binary),'-d',str(output),
                    str(ROOT/'configs/cpu_coherent.py'),'--binary',str(OUT/'cpu_probe'),*opts]))
                results.append(run('coherent-cpu-'+name+'-check',['python3','tests/check_coherent_cpu.py',
                    str(output),str(OUT/('coherent-cpu-'+name+'.log'))]))
                if name!='reference':
                    results.append(run('coherent-cpu-'+name+'-resource',['python3','tests/check_trace.py',str(output)]))
                    if name!='pair':results.append(run('coherent-cpu-'+name+'-predictor',
                        ['python3','tests/check_predictor_trace.py',str(output)]))
            results.append(run('coherent-cpu-initial-binding-negative',
                ['python3','tests/check_coherent_cpu_initial_negative.py',str(coherent_binary)]))
            for name,opts in [('reference',['--policy','reference']),('pair',['--policy','pair']),
                    ('hybrid',[]),('no-delta',['--no-delta']),('finite2',['--finite-buffers','2']),
                    ('fractional',['--memory-latency','30.125ns']),
                    ('bank8',['--native-banks','8','--native-sets','2'])]:
                output=OUT/('shared-cpu-'+name)
                results.append(run('shared-cpu-'+name,[str(coherent_binary),'-d',str(output),
                    str(ROOT/'configs/cpu_coherent.py'),'--binary',str(OUT/'cpu_shared'),
                    '--workload','shared','--num-cpus','2',*opts]))
                results.append(run('shared-cpu-'+name+'-check',['python3','tests/check_coherent_cpu.py',
                    str(output),str(OUT/('shared-cpu-'+name+'.log')),*(['--require-hs'] if name in ('hybrid','finite2') else [])]))
                if name!='reference':
                    results.append(run('shared-cpu-'+name+'-resource',['python3','tests/check_trace.py',str(output)]))
                    if name!='pair':results.append(run('shared-cpu-'+name+'-predictor',
                        ['python3','tests/check_predictor_trace.py',str(output)]))
            results.append(run('clone-authority-negative-check',
                ['python3','tests/check_clone_authority_negative.py',str(coherent_binary)]))
        for name,opts in [('pair',['--pair-only']),('hybrid',[]),
                          ('no-delta',['--no-delta']),('fractional',['--memory-latency','30.125ns']),
                          ('direct',['--direct']),('direct-slow',['--direct','--rmw-cycles','3'])]:
            output=OUT/('atomic-'+name)
            results.append(run('gem5-atomic-'+name,[str(binary),'-d',str(output),
                str(ROOT/'configs/atomic_probe.py'),*opts]))
            results.append(run('atomic-check-'+name,['python3','tests/check_atomic_probe.py',str(output),
                str(OUT/('gem5-atomic-'+name+'.log'))]))
            results.append(run('atomic-trace-'+name,['python3','tests/check_trace.py',str(output)]))
            if name!='pair':results.append(run('atomic-prediction-trace-'+name,
                ['python3','tests/check_predictor_trace.py',str(output)]))
        for name,opts in [('hybrid',[]),('pair',['--pair-only'])]:
            output=OUT/('pipeline-burst-'+name)
            results.append(run('gem5-pipeline-burst-'+name,[str(binary),'-d',str(output),
                str(ROOT/'configs/pipeline_burst.py'),*opts]))
            results.append(run('check-pipeline-burst-'+name,['python3','tests/check_pipeline_burst.py',str(output),
                str(OUT/('gem5-pipeline-burst-'+name+'.log'))]))
            results.append(run('trace-pipeline-burst-'+name,['python3','tests/check_trace.py',str(output)]))
        for latency in (1,3,7):
            name='rmw-burst-'+str(latency);output=OUT/name
            results.append(run('gem5-'+name,[str(binary),'-d',str(output),str(ROOT/'configs/rmw_burst.py'),
                '--rmw-cycles',str(latency)]))
            results.append(run('check-'+name,['python3','tests/check_rmw_burst.py',str(output),
                str(OUT/('gem5-'+name+'.log'))]))
            results.append(run('trace-'+name,['python3','tests/check_trace.py',str(output)]))
        for name,opts,checks in [('shared',['--checkpoint-at','6'],['--shared']),
                ('delta',['--checkpoint-at','12'],['--delta']),
                ('inflight',['--inflight','--sources','8'],['--inflight']),
                ('fractional',['--inflight','--sources','8','--memory-latency','30.125ns'],['--inflight'])]:
            checkpoint=OUT/('checkpoint-'+name)
            for branch,extra in [('baseline',[]),('restored',['--restore'])]:
                output=OUT/('checkpoint-'+name+'-'+branch)
                results.append(run('checkpoint-'+name+'-'+branch,[str(binary),'-d',str(output),
                    str(ROOT/'configs/checkpoint_probe.py'),'--checkpoint',str(checkpoint),*opts,*extra]))
            results.append(run('checkpoint-'+name+'-compare',['python3','tests/check_checkpoint.py',
                str(OUT/('checkpoint-'+name+'-baseline')),str(OUT/('checkpoint-'+name+'-restored')),str(checkpoint),*checks]))
        results.append(run('rmw-config-rejection',['python3','tests/check_rmw_config.py',str(binary)]))
        for name,opts in [('pair',[]),('hybrid',['--hybrid']),
                          ('fractional',['--memory-latency','30.125ns'])]:
            output=OUT/('write-probe-'+name)
            results.append(run('gem5-write-probe-'+name,[str(binary),'-d',str(output),
                str(ROOT/'configs/write_probe.py'),*opts]))
            results.append(run('write-probe-'+name,['python3','tests/check_write_probe.py',str(output)]))
            results.append(run('write-probe-trace-'+name,['python3','tests/check_trace.py',str(output)]))
        for name,opts in [('hybrid',[]),('pair',['--pair-only']),('no-delta',['--no-delta'])]:
            results.append(run('gem5-'+name,[str(binary),'-d',str(OUT/name),
                str(ROOT/'configs/memtest.py'),'--loads',str(a.loads),*opts]))
            results.append(run('gem5-oracle-'+name,[str(binary),'-d',str(OUT/('oracle-'+name)),
                str(ROOT/'configs/oracle.py'),'--operations',str(a.loads*2),*opts]))
            results.append(run('trace-'+name,['python3','tests/check_trace.py',str(OUT/('oracle-'+name))]))
            if name!='pair':results.append(run('prediction-trace-'+name,[
                'python3','tests/check_predictor_trace.py',str(OUT/('oracle-'+name))]))
            if name=='pair':results.append(run('disabled-predictor-pair',[
                'python3','tests/check_disabled_predictor.py',str(OUT/'oracle-pair')]))
            if name=='hybrid':results.append(run('coverage-hybrid',[
                'python3','tests/check_coverage.py',str(OUT/'oracle-hybrid'),'--hybrid']))
        results.append(run('gem5-oracle-no-predictor',[str(binary),'-d',str(OUT/'oracle-no-predictor'),
            str(ROOT/'configs/oracle.py'),'--operations',str(a.loads*2),'--no-predictor']))
        results.append(run('disabled-predictor-hybrid',['python3','tests/check_disabled_predictor.py',str(OUT/'oracle-no-predictor')]))
        results.append(run('trace-no-predictor',['python3','tests/check_trace.py',str(OUT/'oracle-no-predictor')]))
        results.append(run('gem5-concurrent',[str(binary),'-d',str(OUT/'concurrent'),
            str(ROOT/'configs/oracle.py'),'--operations',str(a.loads),'--sources','8']))
        results.append(run('trace-concurrent',['python3','tests/check_trace.py',str(OUT/'concurrent'),
            '--require-overlap']))
        results.append(run('prediction-trace-concurrent',['python3','tests/check_predictor_trace.py',str(OUT/'concurrent')]))
        results.append(run('coverage-concurrent',['python3','tests/check_coverage.py',
            str(OUT/'concurrent'),'--concurrent','--multi-tbe']))
        for name,sources,operations,extra,coverage in [
            ('same-bank',8,a.loads,['--same-bank'],['--same-bank','--multi-tbe']),
            ('saturated',64,max(1000,a.loads//5),[],['--concurrent','--multi-tbe','--saturated']),
            ('fractional-latency',8,max(1000,a.loads//5),['--same-bank','--memory-latency','30.125ns'],['--same-bank','--multi-tbe'])]:
            results.append(run('gem5-'+name,[str(binary),'-d',str(OUT/name),
                str(ROOT/'configs/oracle.py'),'--operations',str(operations),
                '--sources',str(sources),*extra]))
            results.append(run('trace-'+name,['python3','tests/check_trace.py',str(OUT/name)]))
            results.append(run('prediction-trace-'+name,['python3','tests/check_predictor_trace.py',str(OUT/name)]))
            results.append(run('coverage-'+name,['python3','tests/check_coverage.py',str(OUT/name),*coverage]))
        for kind in ('single','double'):
            name='sample-fault-'+kind
            results.append(run('gem5-'+name,[str(binary),'-d',str(OUT/name),str(ROOT/'configs/oracle.py'),
                '--operations',str(max(2000,a.loads//5)),'--sample-fault',kind]))
            results.append(run('coverage-'+name,['python3','tests/check_sample_fault.py',str(OUT/name),kind]))
            results.append(run('trace-'+name,['python3','tests/check_trace.py',str(OUT/name)]))
            results.append(run('prediction-trace-'+name,['python3','tests/check_predictor_trace.py',str(OUT/name)]))
    if source_fingerprint()!=starting_fingerprint:raise RuntimeError('Sources changed during regression; rerun the complete suite')
    summary={'status':'passed','tests':results,'gem5_executed':not a.skip_gem5,'cpu_executed':a.cpu,
        'ruby_interface_executed':a.ruby,'timestamp_utc':datetime.now(timezone.utc).isoformat(),
        'unified_ruby_binary':a.unified_ruby,'build_identities':identities,
        'source_fingerprint':starting_fingerprint,
        'scope':'C++ encoded data/ECC/ownership; RTL data/transactions/victims and standalone protected two-victim retirement contract with advisory dirty-owner output (actual downstream ACK required, not integrated RTL NoC); native packet /x86; --ruby adds actual coherent Pair/Hybrid native LLC, H/S and dirty-owner two-victim recall, finite 2/4-slot buffers/ingress credits, drained coherent functional debug, deterministic single-L2 warm checkpoint with actual H/S/Delta/private-owner/metadata/LRU/native-policy state and identical continuation traces, data API, PACT control-only and official MESI reference; --cpu --ruby adds actual single-CPU and two-CPU clone shared x86 programs through private L1/Ruby/reference/Pair/Hybrid/Delta and physical bank8, real H/S commits and STRICT H programming, a separate actual retirement-reply virtual network and constrained fresh clone initialization with missing/revoked authority negatives; NOT arbitrary in-flight functional/checkpoint, dynamic-process checkpoint, arbitrary topology/LLSC/HTM checkpoint, formal NoC deadlock freedom, full RTL transport, PPA or SPEC'}
    (OUT/'test-summary.json').write_text(json.dumps(summary,ensure_ascii=False,indent=2)+'\n')
    print(json.dumps(summary,ensure_ascii=False,indent=2))

if __name__=='__main__':
    try:main()
    except BaseException as error:
        OUT.mkdir(exist_ok=True)
        (OUT/'test-summary.json').write_text(json.dumps({'status':'failed','error':str(error),
            'timestamp_utc':datetime.now(timezone.utc).isoformat(),
            'source_fingerprint':source_fingerprint()},indent=2)+'\n')
        raise
