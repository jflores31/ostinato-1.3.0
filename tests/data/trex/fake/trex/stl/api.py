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

# A stand-in for TRex's trex.stl.api in tst_trexstl. It writes each call, as a
# JSON line, to the file of OST_FAKE_TREX_LOG, and the pid of the script to that
# of OST_FAKE_TREX_PID, if there is one. The server name says how it behaves:
#   fake-ok       traffic ends after one reading of the counters
#   fake-noisy    like fake-ok, and writes to stdout
#   fake-endless  traffic goes on until stop()
#   fake-slow     connect() takes two seconds
#   fake-refused  connect() fails
#   fake-busy     acquire() fails
#   fake-dies     the second get_stats() fails, and disconnect() too
#   fake-hang     connect() never returns
#   fake-stuck    like fake-endless, and wait_on_traffic() never returns
#   fake-negative a counter below zero
#   fake-slow-stop  like fake-endless, and stop() takes a second, as a call to
#                   a server takes its time
import json
import os
import time


class TRexError(Exception):
    pass


def _log(name, args):
    with open(os.environ['OST_FAKE_TREX_LOG'], 'a') as log:
        log.write(json.dumps([name, args], default=bytes.hex) + '\n')


def _record(name):
    return lambda **kwargs: {name: kwargs}


STLStream = _record('STLStream')
STLPktBuilder = _record('STLPktBuilder')
STLTXSingleBurst = _record('STLTXSingleBurst')
STLTXMultiBurst = _record('STLTXMultiBurst')
STLTXCont = _record('STLTXCont')
STLVmFlowVar = _record('STLVmFlowVar')
STLVmWrMaskFlowVar = _record('STLVmWrMaskFlowVar')
STLVmFixIpv4 = _record('STLVmFixIpv4')
STLVmFixChecksumHw = _record('STLVmFixChecksumHw')


def STLScVmRaw(commands):
    return {'STLScVmRaw': commands}


class STLClient:
    def __init__(self, username, server):
        self.server = server
        self.active = False
        self.readings = 0
        _log('STLClient', dict(username=username, server=server))
        if 'OST_FAKE_TREX_PID' in os.environ:
            with open(os.environ['OST_FAKE_TREX_PID'], 'w') as pid:
                pid.write(str(os.getpid()))

    def _call(self, name, **args):
        _log(name, args)
        if self.server == 'fake-noisy':
            print('noise from TRex in ' + name)

    def connect(self):
        self._call('connect')
        if self.server == 'fake-refused':
            raise TRexError('connection refused by the fake server')
        if self.server == 'fake-slow':
            time.sleep(2)
        if self.server == 'fake-hang':
            time.sleep(60)

    def acquire(self, ports, force):
        self._call('acquire', ports=ports, force=force)
        if self.server == 'fake-busy':
            raise TRexError('port is owned by another user')

    def remove_all_streams(self, ports):
        self._call('remove_all_streams', ports=ports)

    def clear_stats(self, ports):
        self._call('clear_stats', ports=ports)

    def add_streams(self, streams, ports):
        self._call('add_streams', streams=streams, ports=ports)

    def start(self, ports, mult, force, duration):
        self._call('start', ports=ports, mult=mult, force=force,
                   duration=duration)
        self.active = True

    def is_traffic_active(self, ports):
        if self.server in ('fake-endless', 'fake-dies', 'fake-stuck',
                           'fake-negative', 'fake-slow-stop'):
            return self.active
        return self.active and self.readings == 0

    def stop(self, ports):
        if self.server == 'fake-slow-stop':
            # the real client writes while it stops
            print('stopping the traffic', flush=True)
            time.sleep(1)
        self._call('stop', ports=ports)
        self.active = False

    def wait_on_traffic(self, ports):
        self._call('wait_on_traffic', ports=ports)
        if self.server == 'fake-stuck':
            time.sleep(60)

    def get_stats(self, ports):
        self._call('get_stats', ports=ports)
        self.readings += 1
        if self.server == 'fake-dies' and self.readings > 1:
            raise TRexError('the server stopped answering')
        n = -1 if self.server == 'fake-negative' else self.readings
        return {ports[0]: dict(opackets=100 * n, obytes=6000 * n,
                               ipackets=90 * n, ibytes=5400 * n,
                               oerrors=n, ierrors=2 * n, other=7)}

    def disconnect(self, stop_traffic, release_ports):
        self._call('disconnect', stop_traffic=stop_traffic,
                   release_ports=release_ports)
        if self.server == 'fake-dies':
            raise TRexError('disconnect failed too')
