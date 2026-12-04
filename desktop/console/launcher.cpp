// Resolve the private C++ desktop entry without invoking a shell or Python.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <unistd.h>

int main(int argc, char **argv) {
    const int first = argc > 1 && std::strcmp(argv[1],"gui") == 0 ? 2 : 1;
    if (first < argc && argv[first][0] != '-') {
        std::fputs("本入口用于图形界面；开发命令请从源码 bin/farloom 执行。\n",stderr);
        return 2;
    }
    try {
        std::vector<char> path(512);
        std::string executable;
        for (;;) {
            const auto size = readlink("/proc/self/exe",path.data(),path.size());
            if (size < 0) { if (errno == EINTR) continue; return 126; }
            if (static_cast<size_t>(size) < path.size()) { executable.assign(path.data(),size); break; }
            if (path.size() >= 65536) return 126;
            path.resize(path.size()*2);
        }
        const auto slash = executable.rfind('/');
        if (slash == std::string::npos) return 126;
        const auto bin = executable.substr(0,slash);
        // Installed /usr/bin/farloom also works in an extracted package tree.
        if (bin.size() < 8 || bin.substr(bin.size()-8) != "/usr/bin") return 126;
        const auto root = bin.substr(0,bin.size()-8) + "/opt/farloom";
        const auto target = root + "/bin/farloom-console";
        for (const auto &entry : {std::pair{"LD_LIBRARY_PATH","/lib"},
                                  std::pair{"QT_PLUGIN_PATH","/plugins"},
                                  std::pair{"QML2_IMPORT_PATH","/qml"}}) {
            if (setenv(entry.first,(root+entry.second).c_str(),1)) return 126;
        }
        if (setenv("FARLOOM_RUNTIME",root.c_str(),1)) return 126;
        std::vector<char*> args{const_cast<char*>(target.c_str())};
        for (int i = first; i < argc; ++i) args.push_back(argv[i]);
        args.push_back(nullptr);
        execv(target.c_str(),args.data());
        const int error = errno;
        std::fputs("FarLoom: native desktop component unavailable; check installation.\n",stderr);
        return error == ENOENT ? 127 : 126;
    } catch (...) {
        std::fputs("FarLoom: cannot prepare native desktop.\n",stderr);
        return 126;
    }
}
