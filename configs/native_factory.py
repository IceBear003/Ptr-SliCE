"""Our native LLC behind real private L1/L2, using pinned upstream wiring.

Directory bank bits match distinct LLC endpoints. Full-system memory may use
two real DRAM channels behind those directories; no silent four-channel stand-in.
"""

import math
from m5.defines import buildEnv
from m5.objects import *
from common import MemConfig, ObjectList
from ruby import Ruby, MESI_Three_Level as factory


def install(options, bindings, *, sets, ways, extra, restore, full_system=False):
    assert options.num_clusters == 1 and options.num_l2caches == options.num_dirs
    banks = options.num_l2caches
    bits = int(math.log2(banks))
    assert banks == 1 << bits
    buildEnv["PROTOCOL"] = "MESI_Three_Level"
    factory.MESI_Three_Level_L0Cache_Controller = PACT_MLC_NATIVE_L0Cache_Controller
    factory.MESI_Three_Level_L1Cache_Controller = PACT_MLC_NATIVE_L1Cache_Controller
    factory.MESI_Three_Level_DMA_Controller = PACT_MLC_NATIVE_DMA_Controller
    original_directories = Ruby.create_directories

    def directories(o, *args):
        o.protocol = "PACT_MLC_NATIVE"
        return original_directories(o, *args)

    factory.create_directories = directories
    options.l2_size = str(sets * (ways + extra) * 64) + "B"
    options.l2_assoc = ways + extra

    def llc(**kwargs):
        cache = PactMlcCache(
            banks=1,
            sets_per_bank=sets,
            ways=ways,
            extra_tags=extra,
            external_bank_bits=bits,
            hybrid=True,
            delta=False,
            predictor=False,
            local_policy=True,
            restore_sibling=restore,
            protocol_store=True,
            overlap_writebacks=True,
        )
        store = PactRubyData(slots=8, commit_forward=True)
        gate = PactSliccGate(
            cache=cache,
            store=store,
            slots=8,
            cores=options.num_cpus,
            bind_functional_at_init=True,
            ranges=[AddrRange(options.mem_size)],
            llc_tags=kwargs["L2cache"],
            **({"llc_controller_version": kwargs["version"]} if banks > 1 else {})
        )
        ctrl = PACT_MLC_NATIVE_L2Cache_Controller(
            mlc_gate=gate,
            number_of_TBEs=8,
            nativeCommands=MessageBuffer(ordered=True, buffer_size=32),
            **kwargs
        )
        store.port = cache.cpu_side
        cache.mem_side = gate.backing
        bindings.append((gate, ctrl))
        return ctrl

    factory.MESI_Three_Level_L2Cache_Controller = llc
    original_create = factory.create_system

    def create(o, fs, system, dma_ports, bootmem, ruby_system, cpus):
        result = original_create(o, fs, system, dma_ports, bootmem, ruby_system, cpus)
        ruby_system.network.number_of_virtual_networks = 5
        assert len(bindings) == banks
        for peer in ruby_system.descendants():
            if isinstance(peer, PACT_MLC_NATIVE_L1Cache_Controller):
                peer.nativeEscapeFromL1 = MessageBuffer(ordered=False)
                peer.nativeEscapeFromL1.out_port = ruby_system.network.in_port
            elif isinstance(peer, PACT_MLC_NATIVE_Directory_Controller):
                version = peer.version.getValue()
                assert version <= banks, (
                    "unexpected directory version",
                    version,
                    banks,
                )
                # The extra full-system ROM directory is outside the LLC banks.
                # It uses gate0 only for the inactive native-retirement predicate.
                peer.mlc_gate = bindings[version if version < banks else 0][0]
                peer.nativeEscapeFromDir = MessageBuffer(ordered=False)
                peer.nativeEscapeFromDir.out_port = ruby_system.network.in_port
                peer.use_memory_inv_channel = True
                peer.memoryInvToL2 = MessageBuffer(ordered=False)
                peer.memoryInvToL2.out_port = ruby_system.network.in_port
        for gate, ctrl in bindings:
            ctrl.nativeReplies = MessageBuffer(ordered=False)
            ctrl.nativeReplies.in_port = ruby_system.network.out_port
            ctrl.memoryInvFromDir = MessageBuffer(ordered=False)
            ctrl.memoryInvFromDir.in_port = ruby_system.network.out_port
        return result

    factory.create_system = create
    if full_system:
        assert options.mem_channels == 2 and options.mem_type == "DDR4_2400_16x4"

        def dual_channel(system, ruby, dirs, o):
            assert len(system.mem_ranges) == 1 and not system.mem_ranges[0].masks
            system.native_dram_xbar = IOXBar()
            ctrls = []
            for directory in dirs:
                r = system.mem_ranges[0]
                n = int(math.log2(len(dirs)))
                directory.addr_ranges = (
                    [
                        AddrRange(
                            r.start,
                            size=r.size(),
                            intlvHighBit=6 + n - 1,
                            intlvBits=n,
                            intlvMatch=directory.version.getValue(),
                        )
                    ]
                    if n
                    else [r]
                )
                directory.memory_out_port = system.native_dram_xbar.cpu_side_ports
            for channel in range(2):
                interface = MemConfig.create_mem_intf(
                    ObjectList.mem_list.get(o.mem_type),
                    system.mem_ranges[0],
                    channel,
                    1,
                    64,
                    0,
                )
                controller = MemCtrl(dram=interface)
                controller.port = system.native_dram_xbar.mem_side_ports
                ctrls.append(controller)
            system.mem_ctrls = ctrls

        Ruby.setup_memory_controllers = dual_channel


def bind(system, bindings):
    peers = list(system.ruby.descendants())
    l1 = [p for p in peers if isinstance(p, PACT_MLC_NATIVE_L1Cache_Controller)]
    l0 = [p for p in peers if isinstance(p, PACT_MLC_NATIVE_L0Cache_Controller)]
    dirs = [p for p in peers if isinstance(p, PACT_MLC_NATIVE_Directory_Controller)]
    assert len(l1) == len(l0)
    for gate, ctrl in bindings:
        gate.bindQueues(
            ctrl.L1RequestToL2Cache.getCCObject(),
            ctrl.responseToL2Cache.getCCObject(),
            ctrl.unblockToL2Cache.getCCObject(),
        )
        gate.bindMemoryInvQueue(ctrl.memoryInvFromDir.getCCObject())
        gate.bindTransport(
            ctrl.nativeCommands.getCCObject(),
            ctrl.L1RequestFromL2Cache.getCCObject(),
            ctrl.responseFromL2Cache.getCCObject(),
            ctrl.nativeReplies.getCCObject(),
        )
        for peer in l0:
            gate.bindUpperPeer(peer.getCCObject())


def install_reference(options, *, full_system=False):
    buildEnv["PROTOCOL"] = "MESI_Three_Level"
    original = factory.create_system

    def create(*args, **kwargs):
        result = original(*args, **kwargs)
        args[5].network.number_of_virtual_networks = 5
        return result

    factory.create_system = create
    if full_system:
        assert options.mem_channels == 2 and options.mem_type == "DDR4_2400_16x4"

        def dual_channel(system, ruby, dirs, o):
            assert len(system.mem_ranges) == 1 and not system.mem_ranges[0].masks
            system.native_dram_xbar = IOXBar()
            ctrls = []
            for directory in dirs:
                r = system.mem_ranges[0]
                n = int(math.log2(len(dirs)))
                directory.addr_ranges = (
                    [
                        AddrRange(
                            r.start,
                            size=r.size(),
                            intlvHighBit=6 + n - 1,
                            intlvBits=n,
                            intlvMatch=directory.version.getValue(),
                        )
                    ]
                    if n
                    else [r]
                )
                directory.memory_out_port = system.native_dram_xbar.cpu_side_ports
            for channel in range(2):
                interface = MemConfig.create_mem_intf(
                    ObjectList.mem_list.get(o.mem_type),
                    system.mem_ranges[0],
                    channel,
                    1,
                    64,
                    0,
                )
                controller = MemCtrl(dram=interface)
                controller.port = system.native_dram_xbar.mem_side_ports
                ctrls.append(controller)
            system.mem_ctrls = ctrls

        Ruby.setup_memory_controllers = dual_channel
