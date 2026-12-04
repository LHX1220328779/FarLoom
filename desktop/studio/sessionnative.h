#pragma once
#include <QString>

namespace StudioNative {
QString executable();
QString consoleRuntime();
int supervised(int argc, char **argv);
}
