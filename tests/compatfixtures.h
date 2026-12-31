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

// The data of the compatibility fixtures in tests/compat (see its README.md):
// the same messages are built here and written there, so a test can compare
// what the code reads and writes today with the bytes of the base. Only inline
// functions, so any test can include it.
#ifndef _COMPAT_FIXTURES_H
#define _COMPAT_FIXTURES_H

#include "dot2llc.pb.h"
#include "dot2snap.pb.h"
#include "emulproto.pb.h"
#include "fileformat.pb.h"
#include "ip4over4.pb.h"
#include "ip4over6.pb.h"
#include "ip6over4.pb.h"
#include "ip6over6.pb.h"
#include "protocol.pb.h"
#include "vlanstack.pb.h"

#include <google/protobuf/descriptor.h>
#include <google/protobuf/message.h>

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>
#include <QtEndian>

#include <algorithm>
#include <string>
#include <vector>

#ifndef OST_COMPAT_DIR
#error "OST_COMPAT_DIR must name tests/compat"
#endif

// The combo protocols and the emulation messages are named in no other code of
// the executable, and the linker leaves out the *.pb.o of what is not named, which
// takes their extensions out of the generated pool: this names them. (The
// other protocols are named by ProtocolManager.)
inline std::vector<const google::protobuf::Message *> compatLinkedMessages()
{
    return {&OstProto::Dot2Llc::default_instance(),
            &OstProto::Dot2Snap::default_instance(),
            &OstProto::VlanStack::default_instance(),
            &OstProto::Ip4over4::default_instance(),
            &OstProto::Ip4over6::default_instance(),
            &OstProto::Ip6over4::default_instance(),
            &OstProto::Ip6over6::default_instance(),
            &OstEmul::VlanEmulation::default_instance()};
}

// The fields added after the fixtures of 1.3.0 were written (all optional): the
// fixtures of tests/compat do not have them, so fillMessage() leaves them out.
// Full names. Add a field here when a .proto grows one that a fixture's message
// holds (see tests/compat/README.md).
inline std::vector<std::string> compatFieldsAfterFixtures()
{
    return {"OstProto.VersionInfo.rpc_features",
            "OstProto.VersionCompatibility.rpc_features",
            "OstProto.VersionCompatibility.retry_after_sec",
            "OstProto.Port.exact_interleaved_rates",
            "OstProto.PortStats.tx_attempts",
            "OstProto.PortStats.tx_failures",
            "OstProto.PortStats.tx_duration",
            "OstProto.PortStats.tx_windows",
            "OstProto.PortStats.tx_window_pps_min",
            "OstProto.PortStats.tx_window_pps_max",
            "OstProto.PortStats.tx_error",
            "OstProto.PortStats.astf",
            "OstProto.StreamCore.random_seed",
            "OstProto.StreamCore.random_algorithm",
            "OstProto.VariableField.repeat",
            "OstProto.Sign.sequence_numbers",
            "OstProto.StreamStats.rx_unique",
            "OstProto.StreamStats.rx_duplicates",
            "OstProto.StreamStats.rx_reordered",
            "OstProto.StreamStats.rx_max_reorder_depth",
            "OstProto.StreamStats.rx_late",
            "OstProto.StreamStats.rx_stale",
            "OstProto.StreamStats.latency_samples",
            "OstProto.StreamStats.latency_min",
            "OstProto.StreamStats.latency_max",
            "OstProto.StreamStats.latency_p50",
            "OstProto.StreamStats.latency_p95",
            "OstProto.StreamStats.latency_p99",
            "OstProto.StreamStats.latency_p999",
            "OstProto.StreamStats.latency_stddev",
            "OstProto.StreamStats.ipdv_min",
            "OstProto.StreamStats.ipdv_max",
            "OstProto.StreamStats.ipdv_p99_abs",
            "OstProto.StreamStats.timestamp_source",
            "OstProto.PortCapabilitiesList.agent_json",
            "OstProto.Ack.error_code",
            "OstProto.PortState.lease_owner",
            "OstProto.PortState.lease_ttl_ms"};
}

// The same for repeated fields, which are never required
inline std::vector<std::string> compatRepeatedFieldsAfterFixtures()
{
    return {"OstProto.StreamCore.length_list",
            "OstProto.VariableField.list_values",
            "OstProto.StreamStats.rx_gap_histogram"};
}

// Enum values added after tests/compat was written: fillMessage() uses the
// last value before them
inline std::vector<std::string> compatEnumValuesAfterFixtures()
{
    return {"OstProto.StreamCore.e_fl_list", "OstProto.VariableField.kList"};
}

namespace compatdetail {

using google::protobuf::FieldDescriptor;
using google::protobuf::Message;
using google::protobuf::Reflection;

inline void fill(Message *msg, int depth, int maxDepth, bool requiredOnly);

// One value of field f of a message at `depth`, set or added
inline void putValue(Message *msg, const FieldDescriptor *f, int depth,
                     int maxDepth, bool requiredOnly, bool add)
{
    const Reflection *r = msg->GetReflection();
    const int n = f->number() + depth * 1000;

    switch (f->cpp_type()) {
    case FieldDescriptor::CPPTYPE_INT32:
        add ? r->AddInt32(msg, f, n) : r->SetInt32(msg, f, n);
        break;
    case FieldDescriptor::CPPTYPE_INT64:
        add ? r->AddInt64(msg, f, n) : r->SetInt64(msg, f, n);
        break;
    case FieldDescriptor::CPPTYPE_UINT32:
        add ? r->AddUInt32(msg, f, quint32(n)) : r->SetUInt32(msg, f, quint32(n));
        break;
    case FieldDescriptor::CPPTYPE_UINT64:
        add ? r->AddUInt64(msg, f, quint64(n)) : r->SetUInt64(msg, f, quint64(n));
        break;
    case FieldDescriptor::CPPTYPE_FLOAT:
        add ? r->AddFloat(msg, f, float(f->number()) + 0.5f)
            : r->SetFloat(msg, f, float(f->number()) + 0.5f);
        break;
    case FieldDescriptor::CPPTYPE_DOUBLE:
        add ? r->AddDouble(msg, f, f->number() + 0.5)
            : r->SetDouble(msg, f, f->number() + 0.5);
        break;
    case FieldDescriptor::CPPTYPE_BOOL:
        add ? r->AddBool(msg, f, true) : r->SetBool(msg, f, true);
        break;
    case FieldDescriptor::CPPTYPE_ENUM: {
        const auto *e = f->enum_type();
        const std::vector<std::string> after = compatEnumValuesAfterFixtures();
        int i = e->value_count() - 1;
        while (std::find(after.begin(), after.end(),
                         std::string(e->value(i)->full_name())) != after.end())
            i--;
        const auto *last = e->value(i);
        add ? r->AddEnum(msg, f, last) : r->SetEnum(msg, f, last);
        break;
    }
    case FieldDescriptor::CPPTYPE_STRING: {
        std::string v;
        if (f->type() == FieldDescriptor::TYPE_BYTES) {
            v.push_back(char(f->number()));
            v.push_back(char(depth));
            v.push_back(char(0xff));
        } else {
            v = "s" + std::to_string(f->number());
        }
        add ? r->AddString(msg, f, v) : r->SetString(msg, f, v);
        break;
    }
    case FieldDescriptor::CPPTYPE_MESSAGE: {
        // Deeper than maxDepth only what is required, and only that below it
        const bool deeper = depth + 1 > maxDepth;
        if (deeper && !f->is_required())
            break;
        Message *sub = add ? r->AddMessage(msg, f) : r->MutableMessage(msg, f);
        fill(sub, depth + 1, maxDepth, requiredOnly || deeper);
        break;
    }
    }
}

inline void fill(Message *msg, int depth, int maxDepth, bool requiredOnly)
{
    const auto *d = msg->GetDescriptor();
    std::vector<const FieldDescriptor *> fields;
    for (int i = 0; i < d->field_count(); i++)
        fields.push_back(d->field(i));

    if (!requiredOnly && d->extension_range_count() > 0) {
        std::vector<const FieldDescriptor *> exts;
        google::protobuf::DescriptorPool::generated_pool()->FindAllExtensions(
            d, &exts);
        std::sort(exts.begin(), exts.end(),
                  [](const FieldDescriptor *a, const FieldDescriptor *b) {
                      return a->number() < b->number();
                  });
        fields.insert(fields.end(), exts.begin(), exts.end());
    }

    std::vector<std::string> after = compatFieldsAfterFixtures();
    for (const std::string &name : compatRepeatedFieldsAfterFixtures())
        after.push_back(name);
    for (const FieldDescriptor *f : fields) {
        if (requiredOnly && !f->is_required())
            continue;
        if (std::find(after.begin(), after.end(), std::string(f->full_name()))
                != after.end())
            continue;
        for (int i = 0; i < (f->is_repeated() ? 2 : 1); i++)
            putValue(msg, f, depth, maxDepth, requiredOnly, f->is_repeated());
    }
}

} // namespace compatdetail

// Fills every field of msg, extensions included (every extension of its
// descriptor found in the generated pool), with values that depend only on
// the field's number and the depth: integers (number + depth*1000), bools
// true, enums the last value, strings "s<number>", bytes the 3 bytes
// {number, depth, 0xff}, floats and doubles number + 0.5, repeated fields 2
// elements, messages recursively up to maxDepth (deeper: left unset unless
// required, then filled with its required fields only). The fields of
// compatFieldsAfterFixtures() are left unset, at any depth.
inline void fillMessage(google::protobuf::Message *msg, int maxDepth = 4)
{
    compatdetail::fill(msg, 0, maxDepth, false);
}

// A stream with the protocol of the given id, whose extension is filled
inline OstProto::Stream compatStream(int streamId, int protocolId)
{
    OstProto::Stream s;
    s.mutable_stream_id()->set_id(streamId);
    fillMessage(s.mutable_core());
    fillMessage(s.mutable_control());

    OstProto::Protocol *p = s.add_protocol();
    p->mutable_protocol_id()->set_id(protocolId);
    fillMessage(p->add_variable_field());
    const auto *ext =
        google::protobuf::DescriptorPool::generated_pool()
            ->FindExtensionByNumber(OstProto::Protocol::descriptor(), protocolId);
    if (ext) // a missing extension is reported by the test
        fillMessage(p->GetReflection()->MutableMessage(p, ext));
    return s;
}

// 2 port groups x 2 ports, 2 streams and 1 device group each
inline OstProto::SessionContent compatSession()
{
    OstProto::SessionContent session;
    const auto *ids = OstProto::Protocol_k_descriptor();
    int n = 0;

    for (int g = 0; g < 2; g++) {
        OstProto::PortGroupContent *pg = session.add_port_groups();
        pg->set_server_name("compat-host-" + std::to_string(g));
        pg->set_server_port(7878 + g);
        for (int p = 0; p < 2; p++) {
            OstProto::PortContent *pc = pg->add_ports();
            fillMessage(pc->mutable_port_config());
            pc->mutable_port_config()->mutable_port_id()->set_id(p);
            pc->mutable_port_config()->set_name(
                "port" + std::to_string(g) + std::to_string(p));
            for (int s = 0; s < 2; s++, n++)
                *pc->add_streams() = compatStream(
                    s + 1, ids->value(n % ids->value_count())->number());
            OstProto::DeviceGroup *dg = pc->add_device_groups();
            fillMessage(dg);
            dg->mutable_device_group_id()->set_id(1);
        }
    }
    return session;
}

// One stream per value of OstProto::Protocol::k; stream k has stream_id k+1
inline OstProto::StreamConfigList compatStreams()
{
    OstProto::StreamConfigList list;
    const auto *ids = OstProto::Protocol_k_descriptor();

    list.mutable_port_id()->set_id(1);
    for (int k = 0; k < ids->value_count(); k++)
        *list.add_stream() = compatStream(k + 1, ids->value(k)->number());
    return list;
}

// v1 header (type u16, method or notification type u16, length u32, big endian) + payload
inline QByteArray rpcFrame(quint16 type, quint16 method, const QByteArray &payload)
{
    QByteArray frame(8, '\0');
    qToBigEndian<quint16>(type, frame.data());
    qToBigEndian<quint16>(method, frame.data() + 2);
    qToBigEndian<quint32>(quint32(payload.size()), frame.data() + 4);
    return frame + payload;
}

// A file of tests/compat; empty if it cannot be read
inline QByteArray readCompatFile(const QString &relativePath)
{
    QFile f(QDir(QStringLiteral(OST_COMPAT_DIR)).filePath(relativePath));
    if (!f.open(QIODevice::ReadOnly))
        return QByteArray();
    return f.readAll();
}

#endif
