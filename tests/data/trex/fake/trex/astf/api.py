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

# A stand-in for TRex's trex.astf.api in tst_trexastf. It writes each call, as a
# JSON line, to the file of OST_FAKE_TREX_LOG. The server name says how it
# behaves:
#   fake-ok           traffic ends after one reading of the counters
#   fake-open         the connections stay open until stop()
#   fake-endless      like fake-open, with one connection not established yet
#   fake-drops        5 of 100 connections are dropped
#   fake-both-sides   like fake-drops, and the server counts errors too
#   fake-short        5 of 100 are not established, with no error counter
#   fake-slow         connect() takes two seconds
#   fake-slow-start   start() takes two seconds
#   fake-1port        the server has one port
#   fake-4ports       the server has four
#   fake-bad-profile  load_profile() fails
import json
import os
import time


class TRexError(Exception):
    def brief(self):
        return self.args[0]


class ASTFError(Exception):     # not a TRexError, as in TRex
    def __str__(self):
        return ('Traceback (most recent call last):\n'
                '  File "/opt/trex/profile.py", line 1\n' + self.args[0])

    def brief(self):
        return self.args[0]


def _log(name, args):
    with open(os.environ['OST_FAKE_TREX_LOG'], 'a') as log:
        log.write(json.dumps([name, args], default=bytes.decode) + '\n')


def _record(name):
    return lambda **kwargs: {name: kwargs}


ASTFIPGenDist = _record('ASTFIPGenDist')
ASTFIPGen = _record('ASTFIPGen')
ASTFTCPClientTemplate = _record('ASTFTCPClientTemplate')
ASTFTCPServerTemplate = _record('ASTFTCPServerTemplate')
ASTFAssociationRule = _record('ASTFAssociationRule')
ASTFAssociation = _record('ASTFAssociation')
ASTFTemplate = _record('ASTFTemplate')
ASTFProfile = _record('ASTFProfile')


class ASTFProgram(list):
    def send(self, buf, size=0, fill=None):
        self.append(['send', buf, size, fill])

    def recv(self, bytes):
        self.append(['recv', bytes])


class ASTFClient:
    def __init__(self, username, server):
        self.server = server
        self.active = False
        self.readings = 0
        _log('ASTFClient', dict(username=username, server=server))

    def connect(self):
        _log('connect', {})
        if self.server == 'fake-slow':
            time.sleep(2)

    def acquire(self, force):
        _log('acquire', dict(force=force))

    def get_all_ports(self):
        _log('get_all_ports', {})
        return list(range({'fake-1port': 1, 'fake-4ports': 4}.get(self.server,
                                                                  2)))

    def clear_profile(self):
        _log('clear_profile', {})

    def load_profile(self, profile):
        _log('load_profile', dict(profile=profile))
        if self.server == 'fake-bad-profile':
            raise ASTFError('bad profile')

    def clear_stats(self):
        _log('clear_stats', {})

    def start(self, mult, duration):
        _log('start', dict(mult=mult, duration=duration))
        if self.server == 'fake-slow-start':
            time.sleep(2)
        self.active = True

    def is_traffic_active(self):
        if self.server in ('fake-open', 'fake-endless', 'fake-slow-start'):
            return self.active
        return self.active and self.readings == 0

    def stop(self):
        _log('stop', {})
        self.active = False

    def wait_on_traffic(self):
        _log('wait_on_traffic', {})

    def get_traffic_stats(self, skip_zero=True):
        _log('get_traffic_stats', dict(skip_zero=skip_zero))
        self.readings += 1
        attempted = 50 * min(self.readings, 2)
        drops = 5 if self.server in ('fake-drops', 'fake-both-sides') else 0
        missing = {'fake-short': 5, 'fake-endless': 1}.get(self.server, drops)
        return {
            'client': dict(tcps_connattempt=attempted,
                           tcps_connects=attempted - missing,
                           tcps_closed=attempted - missing,
                           tcps_conndrops=drops, tcps_timeoutdrop=0,
                           m_active_flows=3),
            'server': dict(tcps_connects=attempted,
                           err_no_syn=2 if self.server in
                           ('fake-both-sides', 'fake-late-errors') else 0)}

    def is_traffic_stats_error(self, stats):
        errors = {side: {name: 'help' for name, value in counters.items()
                         if value and (name.startswith('err_')
                                       or name == 'tcps_conndrops')}
                  for side, counters in stats.items()}
        return any(errors.values()), errors

    def disconnect(self, stop_traffic, release_ports):
        _log('disconnect', dict(stop_traffic=stop_traffic,
                                release_ports=release_ports))
