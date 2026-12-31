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
"""One transmission of drone on a TRex server: the streams of one port (STL), or
TCP connections between the two ports of the server (ASTF, "astf" in the job).

The job file is data (numbers, fixed names, frames in hex), never code. Each
event is a JSON line on stdout: running, stats every second and end, or error
(exit code 1). Closing stdin stops the traffic, and the script ends.
"""
import argparse
import contextlib
import io
import json
import os
import sys
import threading
import time


class DroppingFile(io.FileIO):
    """Of a pipe that may have no reader left once drone is dead: what cannot
    be written is dropped, or a print of TRex's client would cut a stop."""

    def write(self, data):
        try:
            return super().write(data)
        except OSError:     # EINVAL on Windows, EPIPE elsewhere
            return len(data)


# TRex's client prints to stdout: the real one carries the events only
events = sys.stdout
sys.stdout = sys.stderr = io.TextIOWrapper(
    io.BufferedWriter(DroppingFile(2, 'w', closefd=False)),
    encoding=sys.stderr.encoding, errors=sys.stderr.errors,
    line_buffering=True)

COUNTERS = ('opackets', 'obytes', 'ipackets', 'ibytes', 'oerrors', 'ierrors')

# argument of STLVmFlowVar: member of a field of the job
FLOW_VAR_ARGS = (('init_value', 'init'), ('min_value', 'min'),
                 ('max_value', 'max'), ('step', 'step'),
                 ('value_list', 'values'))

# after stdin closes; more than the 5 s that drone gives a stop
EXIT_AFTER_CLOSE_S = 8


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
        isg=stream['isg_us'],
        self_start=stream['self_start'],
        next=None if following is None else 's%d' % following)


def watch_stdin(closed):
    try:
        # os.read: a thread left in sys.stdin would break the interpreter's exit
        while os.read(0, 4096):
            pass
    finally:
        closed.set()
        # drone may be dead and TRex may not answer: nothing else would end this
        time.sleep(EXIT_AFTER_CLOSE_S)
        os._exit(1)


def watch():
    closed = threading.Event()
    threading.Thread(target=watch_stdin, args=(closed,), daemon=True).start()
    return closed


def refuse_if_closed(closed):
    # no traffic after drone gave up on this start
    if closed.is_set():
        raise RuntimeError('stopped before the traffic started')


@contextlib.contextmanager
def connected(client):
    try:
        client.connect()
        yield
    finally:
        try:
            client.disconnect(stop_traffic=True, release_ports=True)
        except Exception as error:  # must not hide the error that got us here
            print('disconnect: %s' % error)


def wait_for_traffic(client, closed, counters, started, deadline=None,
                     **ports):
    """Reports the counters every second until the traffic ends; stops it when
    stdin closes or at the deadline. Returns (stopped by stdin, cut)."""
    due = started + 1
    cut = False
    while not closed.wait(0.1) and client.is_traffic_active(**ports):
        if deadline is not None and time.monotonic() >= deadline:
            cut = True
            break
        if time.monotonic() >= due:
            emit('stats', **counters())
            due += 1

    stopped = closed.is_set()
    if (stopped or cut) and client.is_traffic_active(**ports):
        client.stop(**ports)
    client.wait_on_traffic(**ports)
    return stopped, cut


def run_stl(args, job):
    if args.port is None:
        raise ValueError('a STL job needs --port')
    import trex.stl.api as api

    streams = [make_stream(api, i, s) for i, s in enumerate(job['streams'])]

    closed = watch()
    ports = [args.port]
    client = api.STLClient(username='ostinato-drone', server=args.server)
    with connected(client):
        client.acquire(ports=ports, force=False)
        client.remove_all_streams(ports=ports)
        client.clear_stats(ports=ports)
        client.add_streams(streams, ports=ports)
        refuse_if_closed(closed)

        started = time.monotonic()
        client.start(ports=ports, mult='1', force=False, duration=-1)
        emit('running')

        def counters():
            stats = client.get_stats(ports=ports)[args.port]
            values = {key: stats[key] for key in COUNTERS}
            values['seconds'] = round(time.monotonic() - started, 3)
            return values

        stopped, _ = wait_for_traffic(client, closed, counters, started,
                                      ports=ports)
        emit('end', stopped=stopped, **counters())


def astf_profile(api, astf):
    def addresses(client_or_server):
        return api.ASTFIPGenDist(
            ip_range=astf[client_or_server + '_range'], distribution='seq')

    ip_gen = api.ASTFIPGen(dist_client=addresses('client'),
                           dist_server=addresses('server'))
    request, response = astf['request_bytes'], astf['response_bytes']
    client = api.ASTFProgram()
    client.send(b'q', size=request, fill=b'q')
    client.recv(response)
    server = api.ASTFProgram()
    server.recv(request)
    server.send(b'r', size=response, fill=b'r')
    return api.ASTFProfile(default_ip_gen=ip_gen, templates=api.ASTFTemplate(
        client_template=api.ASTFTCPClientTemplate(
            ip_gen=ip_gen, program=client, port=astf['port'],
            cps=astf['cps']),
        server_template=api.ASTFTCPServerTemplate(
            program=server, assoc=api.ASTFAssociation(
                rules=api.ASTFAssociationRule(port=astf['port'])))))


def run_astf(args, job):
    import trex.astf.api as api

    astf = job['astf']
    profile = astf_profile(api, astf)
    closed = watch()
    client = api.ASTFClient(username='ostinato-drone', server=args.server)
    with connected(client):
        client.acquire(force=False)     # ASTF takes every port
        # with more pairs TRex adds 1.0.0.0 to the addresses on each one
        ports = len(client.get_all_ports())
        if ports != 2:
            raise RuntimeError('the TRex server has to have exactly 2 ports '
                               'for ASTF, and it has %d' % ports)
        client.clear_profile()
        client.load_profile(profile)
        client.clear_stats()
        refuse_if_closed(closed)

        started = time.monotonic()
        client.start(mult=1, duration=astf['duration'])
        deadline = time.monotonic() + astf['duration'] + astf['close_timeout']
        emit('running')

        said = []       # what the end line says went wrong

        def counters():
            stats = client.get_traffic_stats(skip_zero=False)
            _, errors = client.is_traffic_stats_error(stats)
            found = [(side, name, stats[side][name])
                     for side in ('client', 'server')
                     for name in sorted(errors.get(side, {}))]
            said[:] = [', '.join('%s %s %s' % error for error in found)]
            return dict(
                attempted=stats['client']['tcps_connattempt'],
                established=stats['client']['tcps_connects'],
                closed=stats['client']['tcps_closed'],
                errors=sum(value for _, _, value in found),
                seconds=round(time.monotonic() - started, 3))

        stopped, cut = wait_for_traffic(client, closed, counters, started,
                                        deadline)
        values = counters()
        if cut:
            said.append('connections still open %g s after the end were cut'
                        % astf['close_timeout'])
        emit('end', stopped=stopped,
             message='; '.join(filter(None, said)), **values)


def run(args):
    sys.path.insert(0, args.client_path)
    with open(args.job, encoding='utf-8') as job_file:
        job = json.load(job_file)
    (run_astf if 'astf' in job else run_stl)(args, job)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--client-path', required=True)
    parser.add_argument('--server', required=True)
    parser.add_argument('--port', type=int)     # STL
    parser.add_argument('--job', required=True)
    args = parser.parse_args()

    try:
        run(args)
    except BaseException as error:  # whatever it is, drone is told
        # str() of an ASTFError is a dump of Python with paths
        brief = getattr(error, 'brief', None)
        emit('error', message=(brief() if brief else str(error))
             or type(error).__name__)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
