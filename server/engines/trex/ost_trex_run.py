# This file is part of "Ostinato"
#
# This is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>
"""One transmission of drone on a port of a TRex server.

The job file is data (numbers, fixed names, frames in hex), never code. Each
event is a JSON line on stdout: running, stats every second and end, or error
(exit code 1). Closing stdin stops the traffic.
"""
import argparse
import json
import os
import sys
import threading
import time

# TRex's client prints to stdout: the real one carries the events only
events = sys.stdout
sys.stdout = sys.stderr

COUNTERS = ('opackets', 'obytes', 'ipackets', 'ibytes', 'oerrors', 'ierrors')

# argument of STLVmFlowVar: member of a field of the job
FLOW_VAR_ARGS = (('init_value', 'init'), ('min_value', 'min'),
                 ('max_value', 'max'), ('step', 'step'),
                 ('value_list', 'values'))


def emit(event, **members):
    events.write(json.dumps(dict(event=event, **members)) + '\n')
    events.flush()


def field_engine(api, stream):
    commands = []
    for i, field in enumerate(stream['fields']):
        name = 'v%d' % i
        values = {arg: field[key] for arg, key in FLOW_VAR_ARGS if key in field}
        op = 'inc' if field['op'] == 'list' else field['op']
        commands.append(api.STLVmFlowVar(name=name, size=field['size'], op=op,
                                         **values))
        commands.append(api.STLVmWrMaskFlowVar(
            fv_name=name, pkt_offset=field['offset'],
            pkt_cast_size=field['size'], mask=field['mask']))

    checksum = stream['checksum']
    if checksum:
        if checksum['kind'] == 'ipv4':
            commands.append(api.STLVmFixIpv4(offset=checksum['l3']))
        else:
            commands.append(api.STLVmFixChecksumHw(
                l3_offset=checksum['l3'], l4_offset=checksum['l4'],
                l4_type={'udp': 11, 'tcp': 13}[checksum['type']]))

    return api.STLScVmRaw(commands) if commands else None


def tx_mode(api, stream):
    mode = stream['mode']
    if mode == 'multi_burst':
        return api.STLTXMultiBurst(
            pkts_per_burst=stream['packets_per_burst'], ibg=stream['ibg_us'],
            count=stream['bursts'], percentage=100)

    pps = stream['pps']
    rate = {'percentage': 100} if pps is None else {'pps': pps}
    if mode == 'burst':
        return api.STLTXSingleBurst(total_pkts=stream['packets'], **rate)
    if mode == 'continuous':
        return api.STLTXCont(**rate)
    raise ValueError('unknown mode %r' % mode)


def make_stream(api, index, stream):
    following = stream['next']
    return api.STLStream(
        name='s%d' % index,
        packet=api.STLPktBuilder(pkt_buffer=bytes.fromhex(stream['packet']),
                                 vm=field_engine(api, stream)),
        mode=tx_mode(api, stream),
        self_start=stream['self_start'],
        next=None if following is None else 's%d' % following)


def watch_stdin(closed):
    try:
        # os.read: a thread left in sys.stdin would break the interpreter's exit
        while os.read(0, 4096):
            pass
    finally:
        closed.set()


def run(args):
    sys.path.insert(0, args.client_path)
    import trex.stl.api as api

    with open(args.job, encoding='utf-8') as job_file:
        job = json.load(job_file)
    streams = [make_stream(api, i, s) for i, s in enumerate(job['streams'])]

    closed = threading.Event()
    threading.Thread(target=watch_stdin, args=(closed,), daemon=True).start()

    ports = [args.port]
    client = api.STLClient(username='ostinato-drone', server=args.server)
    try:
        client.connect()
        client.acquire(ports=ports, force=False)
        client.remove_all_streams(ports=ports)
        client.clear_stats(ports=ports)
        client.add_streams(streams, ports=ports)

        # no traffic after drone gave up on this start
        if closed.is_set():
            raise RuntimeError('stopped before the traffic started')

        started = time.monotonic()
        client.start(ports=ports, mult='1', force=False, duration=-1)
        emit('running')

        def counters():
            stats = client.get_stats(ports=ports)[args.port]
            values = {key: stats[key] for key in COUNTERS}
            values['seconds'] = round(time.monotonic() - started, 3)
            return values

        due = started + 1
        while not closed.wait(0.1) and client.is_traffic_active(ports=ports):
            if time.monotonic() >= due:
                emit('stats', **counters())
                due += 1

        stopped = closed.is_set()
        if stopped and client.is_traffic_active(ports=ports):
            client.stop(ports=ports)
        client.wait_on_traffic(ports=ports)
        emit('end', stopped=stopped, **counters())
    finally:
        try:
            client.disconnect(stop_traffic=True, release_ports=True)
        except Exception as error:  # must not hide the error that got us here
            print('disconnect: %s' % error)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--client-path', required=True)
    parser.add_argument('--server', required=True)
    parser.add_argument('--port', type=int, required=True)
    parser.add_argument('--job', required=True)
    args = parser.parse_args()

    try:
        run(args)
    except BaseException as error:  # whatever it is, drone is told
        emit('error', message=str(error) or type(error).__name__)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
