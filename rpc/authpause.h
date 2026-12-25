/*
This file is part of "Ostinato"

This is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>
*/

#ifndef _AUTH_PAUSE_H
#define _AUTH_PAUSE_H

// The pause of an address after a wrong token: it grows with each one

#include <QHash>
#include <QHostAddress>

#include <algorithm>

// Who a peer is for the pause and for the limit of connections: its IPv4
// address, also when it comes mapped in IPv6, or the /64 of its IPv6 one
inline QHostAddress peerKey(const QHostAddress &peer)
{
    bool isIpv4 = false;
    const quint32 ipv4 = peer.toIPv4Address(&isIpv4);
    if (isIpv4)
        return QHostAddress(ipv4);
    if (peer.protocol() != QAbstractSocket::IPv6Protocol)
        return QHostAddress();

    Q_IPV6ADDR network = peer.toIPv6Address();
    for (int i = 8; i < 16; i++)
        network[i] = 0;
    return QHostAddress(network);   // with no scope
}

// Not thread safe; the time is a parameter
class AuthPause
{
public:
    // Rounded up; 0: none
    int remainingSec(const QHostAddress &peer, qint64 nowMs) const
    {
        const auto it = peers_.constFind(peerKey(peer));
        if (it == peers_.constEnd() || it->end() <= nowMs)
            return 0;
        return int((it->end() - nowMs + 999) / 1000);
    }

    // 1, 2, 4 ... 60 s
    void failed(const QHostAddress &peer, qint64 nowMs)
    {
        const QHostAddress key = peerKey(peer);
        if (!peers_.contains(key) && peers_.size() >= kMaxPeers)
            makeRoom(nowMs);

        Peer &p = peers_[key];
        if (nowMs - p.failedAt >= kForgetMs)
            p.seconds = 0;
        p.seconds = qBound(1, p.seconds * 2, kMaxSeconds);
        p.failedAt = nowMs;
    }

    void succeeded(const QHostAddress &peer) { peers_.remove(peerKey(peer)); }

private:
    struct Peer {
        qint64 failedAt = 0;    // of the last wrong token
        int seconds = 0;        // the pause that follows it
        qint64 end() const { return failedAt + seconds * 1000; }
    };

    static constexpr int kMaxPeers = 1024;
    static constexpr int kMaxSeconds = 60;
    static constexpr qint64 kForgetMs = 10 * 60 * 1000;

    // The forgotten ones go; if none is, the one whose pause ends first
    void makeRoom(qint64 nowMs)
    {
        peers_.removeIf([nowMs](const auto &it) {
            return nowMs - it->failedAt >= kForgetMs;
        });
        if (peers_.size() >= kMaxPeers)
            peers_.erase(std::min_element(peers_.cbegin(), peers_.cend(),
                [](const Peer &a, const Peer &b) { return a.end() < b.end(); }));
    }

    QHash<QHostAddress, Peer> peers_;
};

#endif
