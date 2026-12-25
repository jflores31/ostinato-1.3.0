/*
Copyright (C) 2010 Srivats P.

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

#include "portswindow.h"
#include <QRegularExpression>

#include "applyhinttext.h"
#include "applymsg.h"
#include "certtrustdialog.h"
#include "deletebox.h"
#include "deviceswidget.h"
#include "fileformat.pb.h"
#include "log.h"
#include "portconfigdialog.h"
#include "portgrouplist.h"
#include "portviewactions.h"
#include "portwidget.h"
#include "relativefont.h"
#include "richtexticon.h"
#include "rpctlsstore.h"
#include "rpctokenstore.h"
#include "sessioncheck.h"
#include "settings.h"
#include "statuscolor.h"
#include "streamswidget.h"
#include "tokendialog.h"

#include <QApplication>
#include <QImage>
#include <QInputDialog>
#include <QMainWindow>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSortFilterProxyModel>
#include <QTimer>

extern QMainWindow *mainWindow;

namespace {

// Font sizes of the empty view as multiples of the application font: upstream
// sets 14 pt and 10 pt, which are these factors at 9 pt, the default size of
// Windows. They follow the text size of the system (WCAG 1.4.4).
const qreal kEmptyTitleFontFactor = 14.0 / 9.0;
const qreal kEmptyHintFontFactor = 10.0 / 9.0;

} // namespace

PortsWindow::PortsWindow(PortGroupList *pgl, QWidget *parent)
    : QWidget(parent), proxyPortModel(NULL)
{
    proxyPortModel = new QSortFilterProxyModel(this);

    plm = pgl;

    setupUi(this);
    portDetail->layout()->removeWidget(frame);
    portConfig->setCornerWidget(frame, Qt::TopRightCorner);
    applyHint->setResourceProvider(richTextIconProvider());    // {transmit}

    emptyLogo->setAlignment(Qt::AlignCenter);
    updateEmptyViewFonts();
    updateThemedIcons();

    applyMsg_ = new ApplyMessage();
    portWidget->setPortGroupList(plm);
    streamsWidget->setPortGroupList(plm);
    devicesWidget->setPortGroupList(plm);

    tvPortList->header()->hide();

    // Populate PortList Context Menu Actions
    tvPortList->addAction(actionNew_Port_Group);
    tvPortList->addAction(actionDelete_Port_Group);
    tvPortList->addAction(actionConnect_Port_Group);
    tvPortList->addAction(actionDisconnect_Port_Group);
    tvPortList->addAction(actionSet_Port_Group_Token);
    tvPortList->addAction(actionForget_Port_Group_Token);
    tvPortList->addAction(actionUse_TLS);
    tvPortList->addAction(actionForget_Certificate);

    tvPortList->addAction(actionExclusive_Control);
    tvPortList->addAction(actionPort_Configuration);
    tvPortList->addAction(actionBreak_Lease);

    // PortList, StreamList, DeviceWidget actions combined
    // make this window's actions
    addActions(tvPortList->actions());
    QAction *sep = new QAction(this);
    sep->setSeparator(true);
    addAction(sep);
    addActions(streamsWidget->actions());
    sep = new QAction(this);
    sep->setSeparator(true);
    addAction(sep);
    addActions(devicesWidget->actions());

    // XXX: It would be ideal if we only needed to do the below to 
    // get the proxy model to do its magic. However, the QModelIndex
    // used by the source model and the proxy model are different
    // i.e. the row, column, internalId/internalPtr used by both
    // will be different. Since our domain objects - PortGroupList,
    // PortGroup, Port etc. use these attributes, we need to map the
    // proxy's index to the source's index before invoking any domain
    // object methods
    // TODO: research if we can skip the mapping when the domain 
    // objects' design is reviewed
    if (proxyPortModel) {
        proxyPortModel->setSourceModel(plm->getPortModel());
        tvPortList->setModel(proxyPortModel);
    }
    else
        tvPortList->setModel(plm->getPortModel());
    
    connect( plm->getPortModel(), 
        SIGNAL(dataChanged(const QModelIndex&, const QModelIndex&)), 
        this, SLOT(when_portModel_dataChanged(const QModelIndex&, 
            const QModelIndex&)));

    connect(plm->getPortModel(), SIGNAL(modelReset()), 
        SLOT(when_portModel_reset()));

    // Queued, so one token dialog never opens inside another; a certificate
    // to trust waits in the same queue
    connect(plm, &PortGroupList::authenticationRequired,
            &tokenPrompts_, &TokenPromptQueue::request);
    connect(plm, &PortGroupList::certificateTrustRequired,
            &tokenPrompts_, &TokenPromptQueue::request);
    connect(&tokenPrompts_, &TokenPromptQueue::promptNeeded,
            this, &PortsWindow::showTokenPrompt, Qt::QueuedConnection);

    connect(actionPort_Configuration, SIGNAL(triggered()),
        SLOT(when_actionPort_Configuration_triggered()));
    connect(tvPortList, SIGNAL(activated(const QModelIndex&)),
        SLOT(when_actionPort_Configuration_triggered(const QModelIndex&)));
    connect(tvPortList->selectionModel(),
        SIGNAL(currentChanged(const QModelIndex&, const QModelIndex&)), 
        this, SLOT(when_portView_currentChanged(const QModelIndex&, 
            const QModelIndex&)));

    connect(this,
            SIGNAL(currentPortChanged(const QModelIndex&, const QModelIndex&)),
            portWidget,
            SLOT(setCurrentPortIndex(const QModelIndex&, const QModelIndex&)));
    connect(this,
            SIGNAL(currentPortChanged(const QModelIndex&, const QModelIndex&)),
            streamsWidget, SLOT(setCurrentPortIndex(const QModelIndex&)));
    connect(this,
            SIGNAL(currentPortChanged(const QModelIndex&, const QModelIndex&)),
            devicesWidget, SLOT(setCurrentPortIndex(const QModelIndex&)));

    // Initially we don't have any ports/streams/devices
    //  - so send signal triggers
    when_portView_currentChanged(QModelIndex(), QModelIndex());
}

// The empty-view logo and the Apply icon depend on the theme
void PortsWindow::updateThemedIcons()
{
    themedIconsUpdatePending_ = false;
    const QString theme = appSettings->value(kThemeKey).toString();

    // The logo is dark: inverted on a dark background - that of the theme
    // style sheet, or of the system palette without a theme
    QPixmap logoPx(":/icons/logo.png");
    if (palette().color(QPalette::Window).lightness() < 128) {
        QImage img = logoPx.toImage();
        img.invertPixels(QImage::InvertRgb);
        logoPx = QPixmap::fromImage(img);
    }
    emptyLogo->setPixmap(logoPx.scaled(90, 90, Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation));

    pbApply->setIcon(QIcon(theme.startsWith("material-dark", Qt::CaseInsensitive)
                ? ":/icons/apply_dark.png"      // yellow accent background
                : ":/icons/apply_white.png"));  // dark/light accent background

    // The port list shows a port with changes not applied in the error
    // colour of this theme (light or dark variant after its background)
    plm->getPortModel()->setDirtyColor(
                statusColor(StatusColor::Error, tvPortList));

    renderApplyHint();
}

// The title and the hint of the empty view are larger than the application
// font by a fixed factor, so they follow the text size of the system
void PortsWindow::updateEmptyViewFonts()
{
    const qreal base = QApplication::font().pointSizeF();
    emptyTitle->setStyleSheet(
                relativeFontStyle(base, kEmptyTitleFontFactor, 600));
    emptyHint->setStyleSheet(relativeFontStyle(base, kEmptyHintFontFactor));
}

void PortsWindow::changeEvent(QEvent *event)
{
    if ((event->type() == QEvent::ApplicationFontChange)
            || (event->type() == QEvent::FontChange))
        updateEmptyViewFonts();

    // ThemeManager::setTheme() changes the application style sheet, and the
    // style between a theme and none (several StyleChange events), and saves
    // the theme name only afterwards, so update once control is back in the
    // event loop. Without a theme, the system palette follows the light or
    // dark mode of the system (PaletteChange).
    // A screen of another scale changes the device pixel size of the icons
    const bool themeChange = (event->type() == QEvent::StyleChange)
                             || (event->type() == QEvent::PaletteChange)
                             || (event->type() == QEvent::DevicePixelRatioChange);
    if (themeChange && !themedIconsUpdatePending_) {
        themedIconsUpdatePending_ = true;
        QTimer::singleShot(0, this, &PortsWindow::updateThemedIcons);
    }
    QWidget::changeEvent(event);
}

PortsWindow::~PortsWindow()
{
    delete proxyPortModel;
    delete applyMsg_;
}

int PortsWindow::portGroupCount()
{
    return plm->numPortGroups();
}

int PortsWindow::reservedPortCount()
{
    int count = 0;
    int n = portGroupCount();

    for (int i = 0; i < n; i++)
        count += plm->portGroupByIndex(i).numReservedPorts();

    return count;
}

//! Returns false, with the reason in 'error', if the session has a port group
//! with no server port or one outside 1..65535; nothing is changed then
bool PortsWindow::openSession(
        const OstProto::SessionContent *session,
        QString &error)
{
    if (!sessionPortGroupsValid(*session, &error)) {
        error += ". The session was not opened.";
        return false;
    }

    QProgressDialog progress("Opening Session", NULL,
                             0, session->port_groups_size(), mainWindow);
    progress.show();
    progress.setEnabled(true); // since parent (mainWindow) is disabled

    plm->removeAllPortGroups();

    for (int i = 0; i < session->port_groups_size(); i++) {
        const OstProto::PortGroupContent &pgc = session->port_groups(i);
        PortGroup *pg = new PortGroup(QString::fromStdString(
                                                    pgc.server_name()),
                                      quint16(pgc.server_port()));
        pg->setConfigAtConnect(&pgc);
        plm->addPortGroup(*pg);
        progress.setValue(i+1);
    }

    return true;
}

/*!
 * Prepare content to be saved for a session
 *
 * If port reservation is in use, saves only 'my' reserved ports
 *
 * Returns false, if user cancels op; true, otherwise
 */
bool PortsWindow::saveSession(
        OstProto::SessionContent *session, // OUT param
        QString & /*error*/,
        QProgressDialog *progress)
{
    int n = portGroupCount();
    QString myself;

    if (progress) {
        progress->setLabelText("Preparing Ports and PortGroups ...");
        progress->setRange(0, n);
    }

    if (reservedPortCount())
        myself = appSettings->value(kUserKey, kUserDefaultValue).toString();

    for (int i = 0; i < n; i++)
    {
        PortGroup &pg = plm->portGroupByIndex(i);
        OstProto::PortGroupContent *pgc = session->add_port_groups();

        pgc->set_server_name(pg.serverName().toStdString());
        pgc->set_server_port(pg.serverPort());

        for (int j = 0; j < pg.numPorts(); j++)
        {
            if (myself != pg.mPorts.at(j)->userName())
                continue;

            OstProto::PortContent *pc = pgc->add_ports();
            OstProto::Port *p = pc->mutable_port_config();

            // XXX: We save the entire OstProto::Port even though some
            // fields may be ephemeral; while opening we use only relevant
            // fields
            pg.mPorts.at(j)->protoDataCopyInto(p);

            for (int k = 0; k < pg.mPorts.at(j)->numStreams(); k++)
            {
                OstProto::Stream *s = pc->add_streams();
                pg.mPorts.at(j)->streamByIndex(k)->protoDataCopyInto(*s);
            }

            for (int k = 0; k < pg.mPorts.at(j)->numDeviceGroups(); k++)
            {
                OstProto::DeviceGroup *dg = pc->add_device_groups();
                dg->CopyFrom(*(pg.mPorts.at(j)->deviceGroupByIndex(k)));
            }
        }

        if (progress) {
            if (progress->wasCanceled())
                return false;
            progress->setValue(i);
        }
        if (i % 2 == 0)
            qApp->processEvents();
    }

    return true;
}

QList<QAction*> PortsWindow::portActions()
{
    return tvPortList->actions();
}

QList<QAction*> PortsWindow::streamActions()
{
    return streamsWidget->actions();
}

QList<QAction*> PortsWindow::deviceActions()
{
    return devicesWidget->actions();
}

void PortsWindow::clearCurrentSelection()
{
    tvPortList->selectionModel()->clearCurrentIndex();
    tvPortList->clearSelection();
}

void PortsWindow::showMyReservedPortsOnly(bool enabled)
{
    if (!proxyPortModel)
        return;

    if (enabled) {
        QString rx = "Port Group|\\["
                    + QRegularExpression::escape(appSettings->value(kUserKey, 
                                            kUserDefaultValue).toString())
                    + "\\]";
        qDebug("%s: regexp: <%s>", __FUNCTION__, qPrintable(rx));
        proxyPortModel->setFilterRegularExpression(QRegularExpression(rx));
    }
    else
        proxyPortModel->setFilterRegularExpression(QRegularExpression(""));
}

void PortsWindow::when_portView_currentChanged(const QModelIndex& currentIndex,
    const QModelIndex& previousIndex)
{
    QModelIndex current = currentIndex;
    QModelIndex previous = previousIndex;

    if (proxyPortModel) {
        current = proxyPortModel->mapToSource(current);
        previous = proxyPortModel->mapToSource(previous);
    }

    updatePortViewActions(currentIndex);

    qDebug("In %s", __FUNCTION__);

    if (previous.isValid() && plm->isPort(previous))
    {
        disconnect(&(plm->port(previous)),
                   SIGNAL(localConfigChanged(int, int, bool)),
                   this,
                   SLOT(updateApplyHint(int, int, bool)));
    }

    if (!current.isValid())
    {    
        qDebug("setting stacked widget to welcome page");
        swDetail->setCurrentIndex(0); // welcome page
    }
    else
    {
        if (plm->isPortGroup(current))
        {
            swDetail->setCurrentIndex(1);    // portGroup detail page    
        }
        else if (plm->isPort(current))
        {
            swDetail->setCurrentIndex(2);    // port detail page
            connect(&(plm->port(current)),
                    SIGNAL(localConfigChanged(int, int, bool)),
                    SLOT(updateApplyHint(int, int, bool)));
            if (plm->port(current).isDirty())
                updateApplyHint(plm->port(current).portGroupId(),
                                plm->port(current).id(), true);
            else if (plm->port(current).numStreams())
                setApplyHint(tr("Click {transmit} to transmit packets"));
            else
                setApplyHint(QString());
        }
    }

    emit currentPortChanged(current, previous);
}

void PortsWindow::when_portModel_dataChanged(const QModelIndex& topLeft,
    const QModelIndex& bottomRight)
{
    qDebug("In %s %d:(%d, %d) - %d:(%d, %d)", __FUNCTION__,
            topLeft.parent().isValid(), topLeft.row(), topLeft.column(),
            bottomRight.parent().isValid(), bottomRight.row(), bottomRight.column());

    if (!topLeft.isValid() || !bottomRight.isValid())
        return;

    if (topLeft.parent() != bottomRight.parent())
        return;

    // If a port has changed, expand the port group
    if (topLeft.parent().isValid())
        tvPortList->expand(proxyPortModel ? 
                proxyPortModel->mapFromSource(topLeft.parent()) : 
                topLeft.parent());

    // topLeft and bottomRight belong to the source model, the current index
    // of the view to the proxy
    const QModelIndex currentIndex = tvPortList->currentIndex();
    const QModelIndex current = proxyPortModel ?
        proxyPortModel->mapToSource(currentIndex) : currentIndex;

    if (indexWithinRange(current, topLeft, bottomRight))
    {
        // Update the actions to reflect a potential change in connection
        // state, exclusive mode et al
        updatePortViewActions(currentIndex);
    }
}

void PortsWindow::when_portModel_reset()
{
    when_portView_currentChanged(QModelIndex(), tvPortList->currentIndex());
}

void PortsWindow::updateApplyHint(int /*portGroupId*/, int /*portId*/,
        bool configChanged)
{
    if (configChanged)
        setApplyHint(tr("Configuration has changed - "
                        "<font color='{error}'><b>click Apply</b></font> "
                        "to activate the changes"));
    else if (plm->getStreamModel()->rowCount() > 0)
        setApplyHint(tr("Configuration activated - click {transmit} "
                        "to transmit packets"));
    else
        setApplyHint(tr("Configuration activated"));
}

// The hint embeds the transmit icon and the error colour, which depend on
// the theme (font size, light or dark background): hint keeps them as
// {transmit} and {error}, rendered again by updateThemedIcons()
void PortsWindow::setApplyHint(const QString &hint)
{
    applyHintText_ = hint;
    renderApplyHint();
}

void PortsWindow::renderApplyHint()
{
    // control_play.png is 32x32: drawn at its own size it was taller than
    // the hint line and covered the text. At the text height, smoothly
    // scaled for the screen (QLabel scales an <img> without smoothing)
    QString html = applyHintText_;
    html.replace("{transmit}",
                 richTextIcon(":/icons/control_play.png",
                              applyHint->fontMetrics().height(),
                              applyHint->devicePixelRatioF(),
                              tr("Start Tx")));
    html.replace("{error}", statusColor(StatusColor::Error, applyHint).name());
    applyHint->setText(html);
    // The icon has alt text, but a screen reader still gets an object
    // replacement character for it: name the hint in words
    applyHint->setAccessibleName(applyHintAccessibleText(applyHintText_));
}

void PortsWindow::updatePortViewActions(const QModelIndex& currentIndex)
{
    QModelIndex current = currentIndex;

    if (proxyPortModel)
        current = proxyPortModel->mapToSource(current);

    // Only on a leased port (below)
    actionBreak_Lease->setDisabled(true);

    if (!current.isValid())
    {
        qDebug("current is now invalid");
        actionDelete_Port_Group->setDisabled(true);
        actionConnect_Port_Group->setDisabled(true);
        actionDisconnect_Port_Group->setDisabled(true);

        actionExclusive_Control->setDisabled(true);
        actionPort_Configuration->setDisabled(true);
    
        goto _EXIT;
    }

    qDebug("currentChanged %p", (void*)current.internalId());

    if (plm->isPortGroup(current))
    {
        actionDelete_Port_Group->setEnabled(true);

        actionExclusive_Control->setDisabled(true);
        actionPort_Configuration->setDisabled(true);

        // By the state of the socket, not of the port group: once drone
        // refused the connection the latter is -1 and Connect must be on
        const PortGroup &group = plm->portGroup(current);
        const PortGroupConnectActions connectActions = portGroupConnectActions(
            group.socketState(), group.isReconnectPending());
        actionConnect_Port_Group->setEnabled(connectActions.connect);
        actionDisconnect_Port_Group->setEnabled(connectActions.disconnect);
    }
    else if (plm->isPort(current))
    {
        actionDelete_Port_Group->setDisabled(true);
        actionConnect_Port_Group->setDisabled(true);
        actionDisconnect_Port_Group->setDisabled(true);

        actionExclusive_Control->setEnabled(true);
        if (plm->port(current).hasExclusiveControl())
            actionExclusive_Control->setChecked(true);
        else
            actionExclusive_Control->setChecked(false);
        actionPort_Configuration->setEnabled(true);
        actionBreak_Lease->setEnabled(
            plm->portGroup(current.parent()).hasLeases()
            && !plm->port(current).leaseOwner().isEmpty());
    }

_EXIT:
    updateTokenActions(current);
}

// Set and Forget go with Delete: enabled on a port group, not on a port or
// without selection. Forget only when there is a token to forget. Use TLS goes
// with them (checked when the port group uses it) and Forget Certificate needs
// a certificate to forget.
void PortsWindow::updateTokenActions(const QModelIndex &current)
{
    const bool isGroup = current.isValid() && plm->isPortGroup(current);

    actionSet_Port_Group_Token->setEnabled(isGroup);
    actionUse_TLS->setEnabled(isGroup);
    if (!isGroup) {
        actionForget_Port_Group_Token->setEnabled(false);
        actionUse_TLS->setChecked(false);
        actionForget_Certificate->setEnabled(false);
        return;
    }

    const PortGroup &pg = plm->portGroup(current);
    actionForget_Port_Group_Token->setEnabled(
        rpcTokenMemory().canForget(pg.serverName(), pg.serverPort(),
                                   appSettings));
    actionUse_TLS->setChecked(pg.useTls());
    actionForget_Certificate->setEnabled(
        appSettings && !pinnedRpcCertificate(*appSettings, pg.serverName(),
                                             pg.serverPort()).isEmpty());
}

void PortsWindow::on_pbApply_clicked()
{
    QModelIndex    curPort;
    QModelIndex curPortGroup;

    curPort = tvPortList->selectionModel()->currentIndex();
    if (proxyPortModel)
        curPort = proxyPortModel->mapToSource(curPort);
    if (!curPort.isValid())
    {
        qDebug("%s: curPort is invalid", __FUNCTION__);
        goto _exit;
    }

    if (!plm->isPort(curPort))
    {
        qDebug("%s: curPort is not a port", __FUNCTION__);
        goto _exit;
    }

    if (plm->port(curPort).getStats().state().is_transmit_on())
    {
        QMessageBox::information(0, "Configuration Change",
                "Please stop transmit on the port before applying any changes");
        goto _exit;
    }

    curPortGroup = plm->getPortModel()->parent(curPort);
    if (!curPortGroup.isValid())
    {
        qDebug("%s: curPortGroup is invalid", __FUNCTION__);
        goto _exit;
    }
    if (!plm->isPortGroup(curPortGroup))
    {
        qDebug("%s: curPortGroup is not a portGroup", __FUNCTION__);
        goto _exit;
    }

    disconnect(applyMsg_);
    connect(&(plm->portGroup(curPortGroup)), SIGNAL(applyFinished()),
            applyMsg_, SLOT(hide()));
    applyMsg_->show();

    // FIXME(HI): shd this be a signal?
    //portGroup.when_configApply(port);
    plm->portGroup(curPortGroup).when_configApply(curPort.row());

_exit:
    return;

#if 0
    // TODO (LOW): This block is for testing only
    QModelIndex    current = tvPortList->selectionModel()->currentIndex();

    if (current.isValid())
        qDebug("current =  %llx", current.internalId());
    else
        qDebug("current is invalid");
#endif
}

void PortsWindow::on_actionNew_Port_Group_triggered()
{
    bool ok;
    QString text = QInputDialog::getText(this, 
        "Add Port Group", "Port Group Address (HostName[:Port])",
        QLineEdit::Normal, lastNewPortGroup, &ok);
    
    if (ok)
    {
        QStringList addr = text.split(":");
        quint16 port = DEFAULT_SERVER_PORT;

        if (addr.size() > 2) { // IPv6 Address
            // IPv6 addresses with port number SHOULD be specified as
            // [2001:db8::1]:80 (RFC5952 Sec6) to avoid ambiguity due to ':'
            addr = text.split("]:");
            if (addr.size() > 1)
                port = addr[1].toUShort();
        }
        else if (addr.size() == 2) // Hostname/IPv4 + Port specified
            port = addr[1].toUShort();

        // Play nice and remove square brackets irrespective of addr type
        addr[0].remove(QChar('['));
        addr[0].remove(QChar(']'));

        PortGroup *pg = new PortGroup(addr[0], port);
        plm->addPortGroup(*pg);
        lastNewPortGroup = text;
    }
}

void PortsWindow::on_actionDelete_Port_Group_triggered()
{
    QModelIndex    current = tvPortList->selectionModel()->currentIndex();

    if (proxyPortModel)
        current = proxyPortModel->mapToSource(current);

    if (current.isValid()) {
        PortGroup &pg = plm->portGroup(current);

        QMessageBox box(this);
        const DeleteBoxButtons b = setupDeletePortGroupBox(box,
                QString("[%1]:%2").arg(pg.serverName()).arg(pg.serverPort()));
        box.exec();
        if (box.clickedButton() != b.del)
            return;

        plm->removePortGroup(pg);
    }
}

void PortsWindow::on_actionConnect_Port_Group_triggered()
{
    QModelIndex    current = tvPortList->selectionModel()->currentIndex();

    if (proxyPortModel)
        current = proxyPortModel->mapToSource(current);

    if (current.isValid())
        plm->portGroup(current).connectToHost();
}

void PortsWindow::on_actionDisconnect_Port_Group_triggered()
{
    QModelIndex    current = tvPortList->selectionModel()->currentIndex();

    if (proxyPortModel)
        current = proxyPortModel->mapToSource(current);

    if (current.isValid())
        plm->portGroup(current).disconnectFromHost();
}

void PortsWindow::showTokenPrompt(quint32 portGroupId)
{
    int index = plm->indexOfPortGroup(portGroupId);
    if (index < 0) {
        tokenPrompts_.finished();
        return;
    }

    const PortGroup &pg = plm->portGroupByIndex(index);
    if (!pg.pendingCertificate().isEmpty()) {
        showCertificatePrompt(portGroupId);
        return;
    }
    const QString host = pg.serverName();
    const quint16 port = pg.serverPort();

    TokenDialog dialog(pg.serverFullName(), this);
    const bool accepted = dialog.exec() == QDialog::Accepted;
    const QByteArray token = dialog.token();
    const bool remember = dialog.remember();

    // The port group may have been deleted while the dialog was open
    index = plm->indexOfPortGroup(portGroupId);
    if (accepted && index >= 0) {
        // The port group (and the ones that will replace it when a session
        // is opened) sends it from now on, remembered or not
        rpcTokenMemory().setEntered(host, port, token);
        if (appSettings) {
            if (remember)
                storeRpcToken(*appSettings, host, port, token);
            else
                removeRpcToken(*appSettings, host, port);  // not a wrong one
        }
        plm->portGroupByIndex(index).connectWithNewToken();
    }

    updateTokenActions(currentSourceIndex());
    tokenPrompts_.finished();
}

// The drone showed a certificate that was not trusted yet: the user compares
// its fingerprint with the one drone prints. The fingerprint is pinned only if
// the user trusts it.
void PortsWindow::showCertificatePrompt(quint32 portGroupId)
{
    int index = plm->indexOfPortGroup(portGroupId);
    const PortGroup &pg = plm->portGroupByIndex(index);
    const QString host = pg.serverName();
    const quint16 port = pg.serverPort();
    const QByteArray fingerprint = pg.pendingCertificate();

    // One arg(): a zone id such as "fe80::1%1" holds a placeholder
    CertTrustDialog dialog(QString("%1:%2").arg(host, QString::number(port)),
                           fingerprint, this);
    const bool accepted = dialog.exec() == QDialog::Accepted;

    // The port group may have been deleted while the dialog was open
    index = plm->indexOfPortGroup(portGroupId);
    if (index >= 0) {
        PortGroup &now = plm->portGroupByIndex(index);
        now.clearPendingCertificate();
        if (accepted && appSettings) {
            pinRpcCertificate(*appSettings, host, port, fingerprint);
            logInfo(portGroupId, "Certificate trusted");
            now.connectWithNewToken();
        }
        else {
            logInfo(portGroupId, "Certificate not trusted: the port group "
                                 "stays disconnected");
        }
    }

    updateTokenActions(currentSourceIndex());
    tokenPrompts_.finished();
}

QModelIndex PortsWindow::currentSourceIndex() const
{
    QModelIndex current = tvPortList->selectionModel()->currentIndex();

    if (proxyPortModel)
        current = proxyPortModel->mapToSource(current);
    return current;
}

void PortsWindow::on_actionSet_Port_Group_Token_triggered()
{
    const QModelIndex current = currentSourceIndex();
    if (!current.isValid() || !plm->isPortGroup(current))
        return;

    const PortGroup &pg = plm->portGroup(current);
    const quint32 portGroupId = pg.id();
    const QString host = pg.serverName();
    const quint16 port = pg.serverPort();
    const bool wasRemembered =
        appSettings && !storedRpcToken(*appSettings, host, port).isEmpty();

    TokenDialog dialog(pg.serverFullName(), TokenDialog::Purpose::Change,
                       wasRemembered, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    // The port group may have been deleted while the dialog was open
    const int index = plm->indexOfPortGroup(portGroupId);
    if (index < 0) {
        updateTokenActions(currentSourceIndex());
        return;
    }

    const QByteArray token = dialog.token();
    rpcTokenMemory().setEntered(host, port, token);
    if (appSettings) {
        if (dialog.remember())
            storeRpcToken(*appSettings, host, port, token);
        else
            removeRpcToken(*appSettings, host, port);
    }

    // Neither connects nor disconnects: the token is used from the next
    // connection
    logInfo(portGroupId, "Token set: the port group sends it from its next "
                         "connection");
    updateTokenActions(currentSourceIndex());
}

void PortsWindow::on_actionForget_Port_Group_Token_triggered()
{
    const QModelIndex current = currentSourceIndex();
    if (!current.isValid() || !plm->isPortGroup(current))
        return;

    const PortGroup &pg = plm->portGroup(current);
    rpcTokenMemory().forgetEntered(pg.serverName(), pg.serverPort());
    if (appSettings)
        removeRpcToken(*appSettings, pg.serverName(), pg.serverPort());

    logInfo(pg.id(), "Token forgotten");
    updateTokenActions(currentSourceIndex());
}

// Neither connects nor disconnects, as the token: TLS is used from the next
// connection
void PortsWindow::on_actionUse_TLS_triggered(bool checked)
{
    const QModelIndex current = currentSourceIndex();
    if (!current.isValid() || !plm->isPortGroup(current))
        return;

    PortGroup &pg = plm->portGroup(current);
    pg.setUseTls(checked);
    logInfo(pg.id(), QString("TLS %1: the port group uses it from its next "
                             "connection").arg(checked ? "on" : "off"));
    updateTokenActions(current);
}

void PortsWindow::on_actionForget_Certificate_triggered()
{
    const QModelIndex current = currentSourceIndex();
    if (!current.isValid() || !plm->isPortGroup(current) || !appSettings)
        return;

    const PortGroup &pg = plm->portGroup(current);
    forgetRpcCertificate(*appSettings, pg.serverName(), pg.serverPort());
    logInfo(pg.id(), "Certificate forgotten");
    updateTokenActions(current);
}

void PortsWindow::on_actionExclusive_Control_triggered(bool checked)
{
    QModelIndex    current = tvPortList->selectionModel()->currentIndex();

    if (proxyPortModel)
        current = proxyPortModel->mapToSource(current);

    if (plm->isPort(current))
    {
        OstProto::Port config;
        
        config.set_is_exclusive_control(checked);
        plm->portGroup(current.parent()).modifyPort(current.row(), config);
    }
}

void PortsWindow::on_actionBreak_Lease_triggered()
{
    const QModelIndex current = currentSourceIndex();
    if (!current.isValid() || !plm->isPort(current))
        return;

    const Port &port = plm->port(current);
    const quint32 portGroupId = port.portGroupId();
    const quint32 portId = port.id();
    const QString owner = port.leaseOwner();
    if (owner.isEmpty())
        return;

    QMessageBox box(this);
    const DeleteBoxButtons b = setupBreakLeaseBox(box,
            QString("%1-%2 (%3)").arg(QString::number(portGroupId),
                    QString::number(portId), port.userAlias()),
            owner);
    box.exec();
    if (box.clickedButton() != b.del)
        return;

    // The port group may have been deleted while the dialog was open ('port'
    // too); breakLease() looks at the port and at its owner again
    const int index = plm->indexOfPortGroup(portGroupId);
    if (index >= 0)
        plm->portGroupByIndex(index).breakLease(portId, owner);
}

void PortsWindow::when_actionPort_Configuration_triggered(
        const QModelIndex &portIndex)
{
    QModelIndex current = portIndex.isValid() ?
        portIndex : tvPortList->selectionModel()->currentIndex();

    if (proxyPortModel)
        current = proxyPortModel->mapToSource(current);

    if (!plm->isPort(current))
        return;

    Port &port = plm->port(current);
    OstProto::Port config;
    // XXX: we don't call Port::protoDataCopyInto() to get config b'coz
    // we want only the modifiable fields populated to send to Drone
    // TODO: extend Port::protoDataCopyInto() to accept an optional param
    // which says copy only modifiable fields
    //plm->port(current).protoDataCopyInto(&config);
    config.set_description(port.systemDescription().toStdString());
    config.set_user_description(port.userDescription().toStdString());
    config.set_transmit_mode(port.transmitMode());
    config.set_is_tracking_stream_stats(port.trackStreamStats());
    config.set_exact_interleaved_rates(port.exactRates());
    config.set_is_exclusive_control(port.hasExclusiveControl());
    config.set_user_name(port.userName().toStdString());

    PortConfigDialog dialog(config, port.getStats().state(), port, this);

    if (dialog.exec() == QDialog::Accepted)
        plm->portGroup(current.parent()).modifyPort(current.row(), config);
}
