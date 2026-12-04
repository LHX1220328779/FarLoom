// Locate the bundled native client without a shell, interpreter, or working-directory lookup.
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include <unistd.h>

namespace {

int failure(const char* action, int error, int status = 126)
{
    std::fprintf(stderr, "FarLoom: %s: %s\n", action, std::strerror(error));
    return status;
}

} // namespace

int main(int argc, char* argv[])
{
    try {
        std::vector<char> buffer(256);
        std::string executable;
        for (;;) {
            const auto length = ::readlink("/proc/self/exe", buffer.data(), buffer.size());
            if (length < 0) {
                if (errno == EINTR) continue;
                return failure("cannot locate the installed client", errno);
            }
            if (static_cast<std::size_t>(length) < buffer.size()) {
                executable.assign(buffer.data(), static_cast<std::size_t>(length));
                break;
            }
            buffer.resize(buffer.size() * 2);
        }

        const auto binSlash = executable.rfind('/');
        if (binSlash == std::string::npos) {
            return failure("invalid client installation path", EINVAL);
        }
        const auto rootSlash = executable.rfind('/', binSlash - 1);
        if (rootSlash == std::string::npos) {
            return failure("invalid client installation path", EINVAL);
        }
        const std::string root = executable.substr(0, rootSlash);
        const std::string binary = executable.substr(0, binSlash) + "/moonlight";
        const struct { const char* name; const char* suffix; } paths[] = {
            {"LD_LIBRARY_PATH", "/lib"},
            {"QT_PLUGIN_PATH", "/plugins"},
            {"QML2_IMPORT_PATH", "/qml"},
        };
        for (const auto& path : paths) {
            const std::string value = root + path.suffix;
            if (::setenv(path.name, value.c_str(), 1) != 0) {
                return failure("cannot configure the native runtime", errno);
            }
        }

        std::vector<char*> arguments;
        arguments.reserve(static_cast<std::size_t>(argc) + 1);
        arguments.push_back(const_cast<char*>(binary.c_str()));
        for (int i = 1; i < argc; ++i) arguments.push_back(argv[i]);
        arguments.push_back(nullptr);
        ::execv(binary.c_str(), arguments.data());
        const int error = errno;
        return failure("cannot start the bundled native client; check the installation", error,
                       error == ENOENT || error == ENOTDIR ? 127 : 126);
    }
    catch (const std::exception&) {
        std::fputs("FarLoom: cannot prepare the native client launcher\n", stderr);
        return 126;
    }
}
