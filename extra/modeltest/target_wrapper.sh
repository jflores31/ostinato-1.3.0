#!/bin/sh
LD_LIBRARY_PATH=/home/jeshu/mxe/usr/x86_64-w64-mingw32.shared/qt5/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export LD_LIBRARY_PATH
QT_PLUGIN_PATH=/home/jeshu/mxe/usr/x86_64-w64-mingw32.shared/qt5/plugins${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}
export QT_PLUGIN_PATH
exec "$@"
