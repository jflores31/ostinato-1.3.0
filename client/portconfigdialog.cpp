/*
Copyright (C) 2011 Srivats P.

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

#include "portconfigdialog.h"

#include "packetlistcount.h"
#include "port.h"
#include "settings.h"

#include <algorithm>

namespace {

// The rates drone schedules, as AbstractPort::updatePacketListInterleaved()
QList<InterleavedRate> interleavedRates(Port &port)
{
    QList<InterleavedRate> rates;
    for (int i = 0; i < port.numStreams(); i++) {
        const Stream *stream = port.streamByIndex(i);
        if (!stream->isEnabled())
            continue;
        if (stream->sendUnit() == Stream::e_su_bursts)
            rates.append({true, stream->burstRate(), stream->burstSize()});
        else
            rates.append({false, stream->packetRate()});
        // drone does not send frames with no data besides the FCS
        if (stream->lenMode() == Stream::e_fl_fixed
                && stream->frameLen() <= kFcsSize)
            rates.last().burstSize = 0;
    }
    return rates;
}

} // namespace

PortConfigDialog::PortConfigDialog(
    OstProto::Port &portConfig,
    const OstProto::PortState &portState,
    Port &port,
    QWidget *parent)
        : QDialog(parent), portConfig_(portConfig)
{
    QString currentUser(portConfig_.user_name().c_str());

    qDebug("In %s", __FUNCTION__);

    setupUi(this);

    description->setPlaceholderText(portConfig_.description().c_str());
    description->setText(portConfig_.user_description().c_str());
    switch(portConfig_.transmit_mode())
    {
    case OstProto::kSequentialTransmit:
        sequentialStreamsButton->setChecked(true);
        break;
    case OstProto::kInterleavedTransmit:
        interleavedStreamsButton->setChecked(true);
        break;
    default:
        Q_ASSERT(false); // Unreachable!!!
        break;
    }

    // Port Reservation
    myself_ = appSettings->value(kUserKey, kUserDefaultValue).toString();
    // XXX: what if myself_ is empty?
    if (currentUser.isEmpty()) {
        reservedBy_ = kNone;
        reservedBy->setText(tr("Unreserved"));
        reserveButton->setText(tr("Reserve"));
    }
    else if (currentUser == myself_) {
        reservedBy_ = kSelf;
        reservedBy->setText(tr("Reserved by: me <i>(%1)</i>").arg(currentUser));
        reserveButton->setText(tr("Reserve (uncheck to unreserve)"));
        reserveButton->setChecked(true);
    }
    else {
        reservedBy_ = kOther;
        reservedBy->setText(tr("Reserved by: <i>%1</i>").arg(currentUser));
        reserveButton->setText(tr("Force reserve"));
    }
    qDebug("reservedBy_ = %d", reservedBy_);

    exclusiveControlButton->setChecked(portConfig_.is_exclusive_control());
    streamStatsButton->setChecked(portConfig_.is_tracking_stream_stats());

    // Exact rates, and how far the schedule of the streams is from their rates
    const bool hasExactRates = port.hasExactRates();
    exactRatesButton->setChecked(portConfig_.exact_interleaved_rates());
    const QString help = hasExactRates
        ? tr("Sends each stream within 1% of its rate, with a longer packet "
             "list. Without it, streams of very different rates can be far "
             "from theirs.")
        : tr("This drone does not have it.");
    exactRatesButton->setToolTip(help);
    exactRatesButton->setAccessibleDescription(help);

    const QList<InterleavedRate> rates = interleavedRates(port);
    const bool rated = std::any_of(
        rates.cbegin(), rates.cend(), [](const InterleavedRate &r) {
            return r.burstSize && interleavedUsableRate(r.rate) > 0;
        });
    // Not over some 100 Mpps, where gaps of whole ns are already further away
    const bool corrected = hasExactRates && interleavedDeviationPct(
        rates, interleavedPlan(rates, true)) <= 1;
    const QString deviation = tr("Largest deviation from the rates: %1%");
    const QString corrects = tr(" - Exact rates corrects it");
    if (rated) {
        // Room for the longest line in two, kept while hidden: no size jumps.
        // Two thirds of its width, so that word wrap never needs a third one
        deviationLabel->ensurePolished();
        const QFontMetrics metrics = deviationLabel->fontMetrics();
        deviationLabel->setMinimumSize(
            2 * metrics.horizontalAdvance(deviation.arg(9999.9) + corrects) / 3,
            2 * metrics.lineSpacing());
        QSizePolicy policy = deviationLabel->sizePolicy();
        policy.setRetainSizeWhenHidden(true);
        deviationLabel->setSizePolicy(policy);
    }
    const auto update = [this, hasExactRates, rated, corrected, rates,
                         deviation, corrects]() {
        const bool interleaved = interleavedStreamsButton->isChecked();
        exactRatesButton->setEnabled(hasExactRates && interleaved);
        deviationLabel->setVisible(interleaved && rated);
        if (!rated)
            return;

        const bool exact = exactRatesButton->isChecked();
        const double pct = interleavedDeviationPct(
            rates, interleavedPlan(rates, exact));
        QString text = deviation.arg(pct, 0, 'f', 1);
        if (corrected && !exact && pct > 1)
            text += corrects;
        deviationLabel->setText(text);
    };
    connect(interleavedStreamsButton, &QAbstractButton::toggled, this, update);
    connect(exactRatesButton, &QAbstractButton::toggled, this, update);
    update();

    // Disable UI elements based on portState
    if (portState.is_transmit_on()) {
        transmitModeBox->setDisabled(true);
        streamStatsButton->setDisabled(true);
    }
}

void PortConfigDialog::accept()
{
    OstProto::Port pc;

    pc.set_user_description(description->text().toStdString());

    if (sequentialStreamsButton->isChecked())
        pc.set_transmit_mode(OstProto::kSequentialTransmit);
    else if (interleavedStreamsButton->isChecked())
        pc.set_transmit_mode(OstProto::kInterleavedTransmit);
    else
        Q_ASSERT(false); // Unreachable!!!

    // A box disabled for a drone without it keeps the value of the port
    pc.set_exact_interleaved_rates(exactRatesButton->isChecked());

    pc.set_user_name(portConfig_.user_name());
    switch (reservedBy_) {
        case kSelf:
            if (!reserveButton->isChecked())
                pc.set_user_name(""); // unreserve
            break;

        case kOther:
        case kNone:
            if (reserveButton->isChecked())
                pc.set_user_name(myself_.toStdString()); // (force) reserve
            break;

        default:
            qWarning("Unreachable code");
            break;
    }

    pc.set_is_exclusive_control(exclusiveControlButton->isChecked());
    pc.set_is_tracking_stream_stats(streamStatsButton->isChecked());

    // Update fields that have changed, clear the rest
    if (pc.user_description() != portConfig_.user_description())
        portConfig_.set_user_description(pc.user_description());
    else
        portConfig_.clear_user_description();

    if (pc.transmit_mode() != portConfig_.transmit_mode())
        portConfig_.set_transmit_mode(pc.transmit_mode());
    else
        portConfig_.clear_transmit_mode();

    if (pc.exact_interleaved_rates() != portConfig_.exact_interleaved_rates())
        portConfig_.set_exact_interleaved_rates(pc.exact_interleaved_rates());
    else
        portConfig_.clear_exact_interleaved_rates();

    if (pc.user_name() != portConfig_.user_name())
        portConfig_.set_user_name(pc.user_name());
    else
        portConfig_.clear_user_name();

    if (pc.is_exclusive_control() != portConfig_.is_exclusive_control())
        portConfig_.set_is_exclusive_control(pc.is_exclusive_control());
    else
        portConfig_.clear_is_exclusive_control();

    if (pc.is_tracking_stream_stats() != portConfig_.is_tracking_stream_stats())
        portConfig_.set_is_tracking_stream_stats(pc.is_tracking_stream_stats());
    else
        portConfig_.clear_is_tracking_stream_stats();

    QDialog::accept();
}
