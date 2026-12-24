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

#ifndef _LATENCY_STATS_H
#define _LATENCY_STATS_H

// Latency and IPDV of the packets of a stream, kept in a histogram so that the
// percentiles need no samples. No pcap, so that it can be unit tested

#include <QList>
#include <QtGlobal>

#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>

struct LatencySummary {
    quint64 samples = 0;
    qint64 minNs = 0, maxNs = 0;
    double meanNs = 0, stddevNs = 0;                // stddev with n - 1
    std::optional<quint64> p50Ns, p95Ns, p99Ns, p999Ns;
    // Of two samples in a row, the second minus the first (RFC 3393)
    quint64 pairs = 0;
    qint64 ipdvMinNs = 0, ipdvMaxNs = 0;
    double ipdvMeanAbsNs = 0;                       // the jitter of 1.3.0
    std::optional<quint64> ipdvP99AbsNs;
};

class LatencyStats
{
public:
    void add(qint64 delayNs)
    {
        // So that no difference of two overflows
        const qint64 limit = (qint64(1) << 62) - 1;
        const qint64 delay = std::clamp(delayNs, -limit, limit);

        // Welford's method, with the mean taken from the sum, which is exact
        // (the jitter and latency of 1.3.0 were integer divisions)
        const double before = mean();
        sum_ += double(delay);
        samples_++;
        m2_ += (double(delay) - before) * (double(delay) - mean());
        min_ = samples_ == 1 ? delay : qMin(min_, delay);
        max_ = samples_ == 1 ? delay : qMax(max_, delay);
        count(delays_, bucket(delay), 1);

        if (samples_ > 1) {
            const qint64 ipdv = delay - last_;
            addIpdv(ipdv, ipdv, std::abs(double(ipdv)), 1);
            count(ipdvs_, bucket(qAbs(ipdv)), 1);
        }
        last_ = delay;
    }

    // Of another TX port: no pair between the two
    void add(const LatencyStats &other)
    {
        if (!other.samples_)
            return;
        if (!samples_) {
            *this = other;
            return;
        }

        const double delta = other.mean() - mean();
        m2_ += other.m2_ + delta * delta * double(samples_)
            * double(other.samples_) / double(samples_ + other.samples_);
        sum_ += other.sum_;
        samples_ += other.samples_;
        min_ = qMin(min_, other.min_);
        max_ = qMax(max_, other.max_);
        for (const Bucket &b : other.delays_)
            count(delays_, b.index, b.count);

        if (other.pairs_)
            addIpdv(other.ipdvMin_, other.ipdvMax_, other.ipdvSumAbs_,
                    other.pairs_);
        for (const Bucket &b : other.ipdvs_)
            count(ipdvs_, b.index, b.count);
    }

    LatencySummary summary() const
    {
        LatencySummary s;
        if (!samples_)
            return s;

        s.samples = samples_;
        s.minNs = min_;
        s.maxNs = max_;
        s.meanNs = mean();
        if (samples_ > 1)
            s.stddevNs = std::sqrt(m2_ / double(samples_ - 1));
        // A negative delay counts as 0
        const quint64 low = quint64(qMax(min_, qint64(0)));
        const quint64 high = quint64(qMax(max_, qint64(0)));
        s.p50Ns = percentile(delays_, samples_, 50, 100, low, high);
        s.p95Ns = percentile(delays_, samples_, 95, 100, low, high);
        s.p99Ns = percentile(delays_, samples_, 99, 100, low, high);
        s.p999Ns = percentile(delays_, samples_, 999, 1000, low, high);

        if (pairs_) {
            s.pairs = pairs_;
            s.ipdvMinNs = ipdvMin_;
            s.ipdvMaxNs = ipdvMax_;
            s.ipdvMeanAbsNs = ipdvSumAbs_ / double(pairs_);
            s.ipdvP99AbsNs = percentile(ipdvs_, pairs_, 99, 100, 0,
                    quint64(qMax(qAbs(ipdvMin_), qAbs(ipdvMax_))));
        }
        return s;
    }

private:
    struct Bucket
    {
        quint16 index;
        quint32 count;
    };

    // One bucket per ns below 128 ns, 64 per power of two above: the middle of
    // a bucket is within 0.8 % of any of its values
    static quint16 bucket(qint64 value)
    {
        const quint64 v = quint64(qMax(value, qint64(0)));
        const int e = qMax(int(std::bit_width(v)) - 7, 0);
        return quint16(e * 64 + (v >> e));
    }

    static quint64 middle(quint16 index)
    {
        if (index < 128)
            return index;
        const int e = index / 64 - 1;
        return (quint64(index - e * 64) << e) + (quint64(1) << e >> 1);
    }

    // Sorted by index, only the buckets in use
    static void count(QList<Bucket> &buckets, quint16 index, quint32 n)
    {
        auto it = std::lower_bound(buckets.begin(), buckets.end(), index,
            [](const Bucket &b, quint16 i) { return b.index < i; });
        if (it != buckets.end() && it->index == index)
            it->count += n;
        else
            buckets.insert(it, {index, n});
    }

    // The value of the sample number ceil(n * num / den), only with den /
    // (den - num) samples or more: fewer would give the largest one
    static std::optional<quint64> percentile(const QList<Bucket> &buckets,
            quint64 n, quint64 num, quint64 den, quint64 low, quint64 high)
    {
        if (n * (den - num) < den)
            return std::nullopt;

        const quint64 rank = (n * num + den - 1) / den;
        quint64 seen = 0;
        for (const Bucket &b : buckets) {
            seen += b.count;
            if (seen >= rank)
                return std::clamp(middle(b.index), low, high);
        }
        return high;
    }

    double mean() const { return samples_ ? sum_ / double(samples_) : 0; }

    void addIpdv(qint64 min, qint64 max, double sumAbs, quint64 pairs)
    {
        ipdvMin_ = pairs_ ? qMin(ipdvMin_, min) : min;
        ipdvMax_ = pairs_ ? qMax(ipdvMax_, max) : max;
        ipdvSumAbs_ += sumAbs;
        pairs_ += pairs;
    }

    QList<Bucket> delays_, ipdvs_; // ipdvs_ of the absolute values
    quint64 samples_ = 0, pairs_ = 0;
    qint64 min_ = 0, max_ = 0, last_ = 0;
    qint64 ipdvMin_ = 0, ipdvMax_ = 0;
    double sum_ = 0, m2_ = 0, ipdvSumAbs_ = 0;
};

#endif
