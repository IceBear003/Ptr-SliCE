"""Finite additional NoC response class for frozen native retirement only.

Keeps ordinary MEM_DATA in vnet1. L1 native INV replies and directory native
MEMORY_ACK travel in vnet3, so held ordinary input heads cannot occupy their
receive capacity. Adds real protocol/link/router queues; not a direct ACK call.
"""
from m5.objects import (MessageBuffer,PACT_MLC_NATIVE_L1Cache_Controller,
    PACT_MLC_NATIVE_Directory_Controller)

def install(factory,bindings):
    original=factory.create_system
    def create(options,full_system,system,dma_ports,bootmem,ruby_system,cpus):
        result=original(options,full_system,system,dma_ports,bootmem,ruby_system,cpus)
        ruby_system.network.number_of_virtual_networks=4
        for peer in ruby_system.descendants():
            if isinstance(peer,PACT_MLC_NATIVE_L1Cache_Controller):
                peer.nativeEscapeFromL1=MessageBuffer(ordered=False)
                peer.nativeEscapeFromL1.out_port=ruby_system.network.in_port
            elif isinstance(peer,PACT_MLC_NATIVE_Directory_Controller):
                peer.nativeEscapeFromDir=MessageBuffer(ordered=False)
                peer.nativeEscapeFromDir.out_port=ruby_system.network.in_port
        for gate,controller in bindings:
            controller.nativeReplies=MessageBuffer(ordered=False)
            controller.nativeReplies.in_port=ruby_system.network.out_port
        return result
    factory.create_system=create
