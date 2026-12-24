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

#ifndef _SERVER_SEQ_TRACKER_H
#define _SERVER_SEQ_TRACKER_H

#include <QHash>
#include <QtDebug>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <bit>
#include <memory>
#include <optional>

constexpr int kSeqWindow = 4096;       // packets
constexpr int kMaxSeqTrackers = 16384; // of a port

struct SeqCounts
{
    quint64 unique = 0, duplicates = 0, reordered = 0, maxReorderDepth = 0,
            late = 0, stale = 0;
    std::array<quint64, 5> gaps{};    // of 1, 2-3, 4-7, 8-15 and 16 or more
};

// The sequence numbers of one TX port and GUID: a window of kSeqWindow
// packets up to the highest seen, one bit each. The receive thread waits for
// all of it, so it goes through the window a word at a time.
class SequenceTracker
{
public:
    void add(quint32 seq, quint8 job)
    {
        if (top_ >= 0 && job != job_) {
            // Equality, not order: the job has 8 bits and starts at random
            if (job == prevJob_) {
                counts_.stale++;
                return;
            }
            const quint8 previous = job_;
            *this = SequenceTracker();
            prevJob_ = previous;
        }
        job_ = job;

        if (top_ < 0) {
            // A job starts at 0, unless reception came late
            top_ = base_ = seq < kSeqWindow ? 0 : seq;
            if (top_ == seq) {
                mark(top_);
                counts_.unique++;
                return;
            }
        }

        // RFC 1982 serial arithmetic on 24 bits
        const qint32 diff =
            qint32((seq - quint32(top_) + 0x800000) & 0xFFFFFF) - 0x800000;
        if (diff > 0) {
            const qint64 entering = std::min<qint64>(diff, kSeqWindow);
            // Those that leave the window, then their bits for the new ones
            countGaps(oldest(), top_ + entering - kSeqWindow, run_,
                      counts_.gaps);
            forBits(top_ + 1, top_ + entering,
                    [this](int word, int shift, int count) {
                seen_[word] &= ~(~quint64(0) >> (64 - count) << shift);
            });
            run_ += quint64(diff - entering); // never in the window
            top_ += diff;
            mark(top_);
            counts_.unique++;
        } else if (-diff >= kSeqWindow || top_ + diff < base_) {
            counts_.late++; // new or not: it can't be told
        } else if (seen(top_ + diff)) {
            counts_.duplicates++;
        } else {
            mark(top_ + diff);
            counts_.unique++;
            counts_.reordered++;
            counts_.maxReorderDepth =
                std::max(counts_.maxReorderDepth, quint64(-diff));
        }
    }

    SeqCounts counts() const
    {
        SeqCounts result = counts_;
        quint64 run = run_;
        if (top_ >= 0)
            countGaps(oldest(), top_, run, result.gaps);
        return result;
    }

private:
    // The first position of the window
    qint64 oldest() const
    {
        return std::max(base_, top_ + 1 - kSeqWindow);
    }
    static int bit(qint64 position) { return int(position & (kSeqWindow - 1)); }
    bool seen(qint64 position) const
    {
        return seen_[bit(position) / 64] >> (bit(position) % 64) & 1;
    }
    void mark(qint64 position)
    {
        seen_[bit(position) / 64] |= quint64(1) << (bit(position) % 64);
    }

    // Calls fn(word, shift, count) for the bits of positions [first, last]
    template<typename Fn>
    static void forBits(qint64 first, qint64 last, Fn fn)
    {
        while (first <= last) {
            const int shift = bit(first) % 64;
            const int count =
                int(std::min<qint64>(64 - shift, last - first + 1));
            fn(bit(first) / 64, shift, count);
            first += count;
        }
    }

    // Counts the gaps that a seen one of [first, last] ends; 'run' are the
    // missing ones before 'first', and then those at the end
    void countGaps(qint64 first, qint64 last, quint64 &run,
                   std::array<quint64, 5> &gaps) const
    {
        forBits(first, last, [&](int word, int shift, int count) {
            quint64 bits = seen_[word] >> shift;
            while (count > 0) {
                const int missing = std::min(std::countr_zero(bits), count);
                run += quint64(missing);
                count -= missing;
                if (!count)
                    break;
                if (run)
                    gaps[std::min(int(std::bit_width(run)) - 1, 4)]++;
                run = 0;
                bits >>= missing;
                const int present = std::min(std::countr_one(bits), count);
                count -= present;
                if (!count)
                    break;
                bits >>= present;
            }
        });
    }

    std::array<quint64, kSeqWindow / 64> seen_{};
    SeqCounts counts_;      // gaps: those that have left the window
    quint64 run_ = 0;       // missing ones at the end of what has left it
    qint64 top_ = -1;       // highest seen, counted on past the 24 bits
    qint64 base_ = 0;       // first of the job
    quint8 job_ = 0;
    std::optional<quint8> prevJob_;
};

// All those of a RX port
class RxSequences
{
public:
    void add(uint guid, quint8 txPort, quint32 seq, quint8 job)
    {
        const auto it = guids_.constFind(guid);
        Sender *sender = it == guids_.cend() ? nullptr : it->get();
        while (sender && sender->txPort != txPort)
            sender = sender->next.get();

        if (!sender) {
            // Signatures come from the network: anyone can make them up
            if (trackers_ >= kMaxSeqTrackers) {
                if (!warned_)
                    qWarning("too many senders of sequence numbers: more than "
                             "%d GUID and TX port pairs on a port, the rest "
                             "are counted without them", kMaxSeqTrackers);
                warned_ = true;
                return;
            }
            auto added = std::make_shared<Sender>();
            sender = added.get();
            sender->txPort = txPort;
            std::shared_ptr<Sender> &first = guids_[guid];
            sender->next = std::move(first);
            first = std::move(added);
            trackers_++;
        }
        sender->tracker.add(seq, job);
    }

    // Sum of its TX ports, the largest for maxReorderDepth
    std::optional<SeqCounts> counts(uint guid) const
    {
        std::optional<SeqCounts> sum;
        for (const Sender *s = guids_.value(guid).get(); s; s = s->next.get()) {
            const SeqCounts c = s->tracker.counts();
            if (!sum)
                sum.emplace();
            sum->unique += c.unique;
            sum->duplicates += c.duplicates;
            sum->reordered += c.reordered;
            sum->maxReorderDepth =
                std::max(sum->maxReorderDepth, c.maxReorderDepth);
            sum->late += c.late;
            sum->stale += c.stale;
            for (size_t i = 0; i < c.gaps.size(); i++)
                sum->gaps[i] += c.gaps[i];
        }
        return sum;
    }

    void clear()
    {
        guids_.clear();
        trackers_ = 0;
        warned_ = false;
    }

    void clear(uint guid)
    {
        for (const Sender *s = guids_.value(guid).get(); s; s = s->next.get())
            trackers_--;
        guids_.remove(guid);
    }

private:
    // The TX ports of a GUID, chained: at most 256, and most often one
    struct Sender
    {
        SequenceTracker tracker;
        std::shared_ptr<Sender> next;
        quint8 txPort = 0;
    };

    QHash<uint, std::shared_ptr<Sender>> guids_;
    int trackers_ = 0;
    bool warned_ = false;
};

#endif
