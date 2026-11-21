// Link-time stubs for unit tests that pull in libostproto.
// Mirrors the "dummy stuff" in test/main.cpp: client and drone provide
// the real implementations of these hooks.
#include <QtGlobal>

quint64 getDeviceMacAddress(int /*portId*/, int /*streamId*/, int /*frameIndex*/)
{
    return 0;
}

quint64 getNeighborMacAddress(int /*portId*/, int /*streamId*/, int /*frameIndex*/)
{
    return 0;
}
