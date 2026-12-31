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

// ostinato-controller: the REST API of the Controller, and its keys

#include "agentregistry.h"
#include "apikeys.h"
#include "httpapi.h"
#include "jobmanager.h"
#include "leasemanager.h"
#include "settings.h"
#include "store.h"

#include "auditlog.h"
#include "protocolmanager.h"
#include "version.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QSettings>

#include <cstdio>
#include <signal.h>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

extern ProtocolManager *OstProtocolManager;

// The hooks of ostproto for the addresses of the emulated devices: they are
// drone's, the Controller does not know them
quint64 getDeviceMacAddress(int /*portId*/, int /*streamId*/,
                            int /*frameIndex*/)
{
    return 0;
}

quint64 getNeighborMacAddress(int /*portId*/, int /*streamId*/,
                              int /*frameIndex*/)
{
    return 0;
}

namespace {

const char kUsage[] =
    "Usage:\n"
    "  ostinato-controller serve\n"
    "  ostinato-controller key create --role <viewer|operator|admin> "
    "--label <text> [--days N]\n"
    "  ostinato-controller key list\n"
    "  ostinato-controller key revoke <id>\n"
    "  ostinato-controller --help | --version\n"
    "\n"
    "All take --config <controller.ini>. The key commands write one JSON "
    "document.\n"
    "Exit codes: 0 done, 1 usage, 2 input.\n";

enum Exit { Ok = 0, Usage = 1, Input = 2 };

void cleanup(int /*signum*/)
{
    QCoreApplication::instance()->exit(Ok);
}

// To stderr: stdout is for the documents
void say(const QString &message)
{
    fprintf(stderr, "ostinato-controller: %s\n", qPrintable(message));
    fflush(stderr);
}

void write(const QJsonObject &doc)
{
    const QByteArray text =
        QJsonDocument(doc).toJson(QJsonDocument::Compact) + '\n';
    fwrite(text.constData(), 1, size_t(text.size()), stdout);
    fflush(stdout);
}

QJsonObject keyJson(const ApiKey &key)
{
    return {{"id", key.id}, {"role", roleName(key.role)},
            {"label", key.label}, {"created", key.created},
            {"expires", key.expires},
            {"revoked", key.revoked ? QJsonValue(key.revoked)
                                    : QJsonValue(QJsonValue::Null)}};
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("Ostinato");
    QCoreApplication::setApplicationName("Controller");
    // The RPC channel dumps each message, at every beat
    QLoggingCategory::setFilterRules(QStringLiteral("default.debug=false"));

    QCommandLineParser parser;
    parser.addOptions({{"config", QString(), "file"},
                       {"role", QString(), "role"},
                       {"label", QString(), "text"},
                       {"days", QString(), "days"},
                       {{"h", "help"}, QString()},
                       {"version", QString()}});
    const bool parsed = parser.parse(app.arguments());
    if (parser.isSet("help")) {
        fputs(kUsage, stdout);
        return Ok;
    }
    if (parser.isSet("version")) {
        printf("ostinato-controller %s %s\n", version, revision);
        return Ok;
    }

    // Only a known command goes back: anything else may be a secret
    const QStringList words = parser.positionalArguments();
    const bool isKey = words.value(0) == "key";
    const bool create = isKey && words.value(1) == "create";
    const bool list = isKey && words.value(1) == "list";
    const bool revoke = isKey && words.value(1) == "revoke";
    const bool serve = words.value(0) == "serve";
    const QString command = create ? "key create" : list ? "key list"
        : revoke ? "key revoke" : serve ? "serve" : "";
    // A key command that fails writes its document too
    const auto fail = [&](Exit exit, const QString &message) {
        if (isKey)
            write({{"command", command}, {"ok", false},
                   {"error", QJsonObject{
                       {"code", exit == Usage ? "usage" : "input"},
                       {"message", message}}}});
        else
            say(message);
        return int(exit);
    };
    const auto usage = [&fail](const QString &message) {
        return fail(Usage, message + " (see --help)");
    };

    if (!parsed)
        return usage(parser.errorText());
    if (command.isEmpty()
            || words.size() != (serve ? 1 : revoke ? 3 : 2))
        return usage("unknown command, or wrong number of arguments");
    if (!create && (parser.isSet("role") || parser.isSet("label")
                    || parser.isSet("days")))
        return usage("--role, --label and --days are for key create");

    std::optional<Role> role;
    int days = kKeyDays;
    if (create) {
        role = roleFromName(parser.value("role"));
        if (!role)
            return usage("--role must be viewer, operator or admin");
        if (!parser.isSet("label"))
            return usage("--label is missing");
        if (parser.isSet("days")) {
            bool ok;
            days = parser.value("days").toInt(&ok);
            if (!ok || days < 1 || days > kKeyMaxDays)
                return usage(QString("--days must be 1 to %1")
                                 .arg(kKeyMaxDays));
        }
    }

#ifdef Q_OS_UNIX
    // Before any file: the user could not read later what root made
    if (const auto refused = rootRefused(geteuid()))
        return fail(Input, *refused);
#endif

    // Portable as drone: controller.ini beside the program, or that of the user
    QString config = parser.value("config");
    if (parser.isSet("config")) {
        if (!QFile::exists(config))
            return fail(Input, config + ": there is no such file");
    } else {
        config = QCoreApplication::applicationDirPath() + "/controller.ini";
        if (!QFile::exists(config))
            config = QSettings(QSettings::IniFormat, QSettings::UserScope,
                               "Ostinato", "controller").fileName();
    }

    QString error;
    const auto settings = readSettings(config, &error);
    if (!settings)
        return fail(Input, error);
    Store store;
    if (!store.open(settings->folder, &error))
        return fail(Input, error);

    if (list) {
        const auto keys = listKeys(store, &error);
        if (!keys)
            return fail(Input, error);
        QJsonArray array;
        for (const ApiKey &key : *keys)
            array.append(keyJson(key));
        write({{"command", command}, {"ok", true}, {"keys", array}});
        return Ok;
    }

    // 'serve' holds its log for as long as it runs: the keys have their own
    AuditLog log;
    if (!log.open(settings->folder + (serve ? "/audit" : "/audit-keys"),
                  &error))
        return fail(Input, error);

    if (create) {
        ApiKey made;
        const auto key = createKey(store, log, *role, parser.value("label"),
                                   days, &made, &error);
        if (!key)
            return fail(Input, error);
        QJsonObject doc = keyJson(made);
        doc.remove("revoked");
        doc["command"] = command;
        doc["ok"] = true;
        doc["key"] = QString::fromLatin1(*key);  // shown this once
        write(doc);
        return Ok;
    }
    if (revoke) {
        if (!revokeKey(store, log, words.at(2), &error))
            return fail(Input, error);
        write({{"command", command}, {"ok", true}, {"id", words.at(2)}});
        return Ok;
    }

    // Links the protocols: a scenario names them
    OstProtocolManager = new ProtocolManager();

    // Before the API, whose routes ask it, and destroyed after it
    AgentRegistry agents(store, log);
    if (!agents.load(&error))
        return fail(Input, error);
    LeaseManager leases(log, agents);
    JobManager jobs(store, log, agents, leases, settings->jobs);
    if (!jobs.load(&error))
        return fail(Input, error);
    HttpApi api(apiRoutes(agents, jobs, leases), store, log,
                limitsFor(settings->address));
    if (!api.listen(settings->address, settings->port, settings->tls, &error))
        return fail(Input, QString("cannot listen on %1 port %2: %3")
                               .arg(settings->address.toString())
                               .arg(settings->port)
                               .arg(error));
    const auto keys = listKeys(store, &error);
    if (keys && keys->isEmpty())
        say("there are no keys: create one with: ostinato-controller key "
            "create --role admin --label <text>");

#ifdef Q_OS_UNIX
    struct sigaction action = {};
    action.sa_handler = cleanup;
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);
#else
    signal(SIGTERM, cleanup);
    signal(SIGINT, cleanup);
#endif

    const QString host =
        settings->address.protocol() == QAbstractSocket::IPv6Protocol
            ? '[' + settings->address.toString() + ']'
            : settings->address.toString();
    say(QString("listening on %1://%2:%3")
            .arg(settings->tls ? "https" : "http", host)
            .arg(api.port()));
    const int code = app.exec();
    // Both before 'api' goes: "closed" is the last line of the log. The jobs
    // first, and the leases in what is left of the same time
    const QDeadlineTimer closing(JobCaps().closeMs);
    jobs.close();
    leases.close(int(closing.remainingTime()));
    return code;
}
