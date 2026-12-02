"""Measure the union of accepted CPU data-port request intervals in an ROI."""

from collections import Counter, deque
import gzip
import heapq
import importlib.util
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]

# Command values from the pinned gem5's src/mem/packet.hh. Each tuple holds
# request values and response values for one category at the CPU data port.
COMMANDS = {
    "read": ((1, 11, 12, 13, 20, 22, 24, 25, 26, 30), (2, 3, 14, 15, 21, 23, 31)),
    "write": ((4, 16, 27, 28, 32), (5, 6, 29, 33)),
    "atomic": ((34,), (35,)),
}
CONTROL_COMMANDS = {7, 8, 9, 10, 17, 18, 19, *range(38, 46), 53, 54, 55}


def load_trace_decoder():
    try:
        import google.protobuf  # noqa: F401
    except ImportError as error:
        raise ValueError("--trace-core requires the Python protobuf runtime") from error
    source = ROOT / "gem5/src/proto"
    with TemporaryDirectory() as temp:
        try:
            subprocess.run(
                [
                    "protoc",
                    f"--proto_path={source}",
                    f"--python_out={temp}",
                    "packet.proto",
                ],
                check=True,
            )
        except (FileNotFoundError, subprocess.CalledProcessError) as error:
            raise ValueError(
                "Could not compile the pinned gem5 packet.proto with protoc"
            ) from error
        spec = importlib.util.spec_from_file_location(
            "packet_pb2", Path(temp) / "packet_pb2.py"
        )
        decoder = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(decoder)
        return decoder


def read_message(stream, message):
    size = 0
    for shift in range(0, 35, 7):
        char = stream.read(1)
        if not char:
            if shift == 0:
                return False
            raise ValueError("Truncated packet record length")
        size |= (char[0] & 127) << shift
        if not char[0] & 128:
            break
    else:
        raise ValueError("Invalid packet record length")
    if not 0 < size <= 1_000_000:
        raise ValueError("Invalid packet record size")
    body = stream.read(size)
    if len(body) != size:
        raise ValueError("Truncated packet record")
    try:
        message.ParseFromString(body)
    except Exception as error:
        raise ValueError("Invalid packet protobuf") from error
    return True


def packets(path, decoder, *, response):
    side = int(response)
    categories = {cmd: kind for kind, ends in COMMANDS.items() for cmd in ends[side]}
    with gzip.open(path, "rb") as stream:
        header = decoder.PacketHeader()
        if (
            stream.read(4) != b"gem5"
            or not read_message(stream, header)
            or header.tick_freq != 10**12
        ):
            raise ValueError(f"Invalid header in {path.name}")
        last = 0
        packet = decoder.Packet()
        while read_message(stream, packet):
            if packet.tick < last:
                raise ValueError(f"Unordered packet trace {path.name}")
            last = packet.tick
            if packet.cmd in CONTROL_COMMANDS:
                continue
            kind = categories.get(packet.cmd)
            if kind is None:
                raise ValueError(f"Unexpected command {packet.cmd} in {path.name}")
            key = (packet.pkt_id, packet.addr, packet.size, kind)
            yield packet.tick, response, key, packet.pc


def interval_union(requests, responses, begin, end):
    if end <= begin:
        raise ValueError("Data-port ROI must have a positive duration")
    pending = {}
    active = Counter()
    occupancy = Counter()
    previous = begin
    for tick, response, key, pc in heapq.merge(
        requests, responses, key=lambda row: row[0]
    ):
        boundary = max(begin, min(end, tick))
        elapsed = boundary - previous
        if elapsed:
            for category in active:
                occupancy[category] += elapsed
            previous = boundary

        kind = key[-1]
        if response:
            if key not in pending:
                raise ValueError(
                    f"Data-port response has no matching request at {tick}: {key}"
                )
            queue = pending[key]
            if len(queue) == 2 and queue[1][1] != tick:
                raise ValueError(
                    f"Ambiguous overlapping data-port requests at {tick}: {key}"
                )
            space, _ = queue.popleft()
            if not queue:
                del pending[key]
            step = -1
        else:
            # x86-64 Linux user mappings are in the low canonical half. pc=0
            # is how MemTraceProbe reports a packet without an instruction PC.
            space = "unknown" if pc == 0 else ("kernel" if pc >> 63 else "user")
            queue = pending.setdefault(key, deque())
            if len(queue) == 2:
                raise ValueError(
                    f"Ambiguous overlapping data-port requests at {tick}: {key}"
                )
            # The two traces can list a new request before a same-tick response.
            queue.append((space, tick))
            step = 1
        for category in ((space, kind), (space, "any"), ("all", kind), ("all", "any")):
            active[category] += step
            if not active[category]:
                del active[category]
    if pending:
        raise ValueError(
            f"Data-port trace ended with {len(pending)} outstanding requests"
        )
    return {
        space: {
            "ticks": {kind: occupancy[space, kind] for kind in (*COMMANDS, "any")},
            "percent_of_roi": {
                kind: 100 * occupancy[space, kind] / (end - begin)
                for kind in (*COMMANDS, "any")
            },
        }
        for space in ("all", "user", "kernel", "unknown")
    }


def measure_data_port(dest, result, decoder):
    requests = packets(dest / "data-requests.trc.gz", decoder, response=False)
    responses = packets(dest / "data-responses.trc.gz", decoder, response=True)
    groups = interval_union(
        requests, responses, result["roi_begin_tick"], result["roi_end_tick"]
    )
    return {
        "core": result["trace_core"],
        "roi_ticks": result["ROI_ticks"],
        "scope": "Union of CPU data-port intervals from accepted request to delivered response, clipped to ROI. Privilege classification uses the request PC. All processes on this core are included.",
        "groups": groups,
    }
