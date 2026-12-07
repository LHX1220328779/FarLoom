// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.hpp"
#include <cstring>
#include <iostream>
#include <sys/resource.h>

int main(int argc,char** argv) {
    using namespace viewer;
    struct rlimit noCore{0,0}; setrlimit(RLIMIT_CORE,&noCore);
    std::signal(SIGPIPE,SIG_IGN);
    std::signal(SIGINT,[](int){interrupted=1;});
    std::signal(SIGTERM,[](int){interrupted=1;});
    av_log_set_level(AV_LOG_ERROR);
    if (argc==2 && std::strcmp(argv[1],"capabilities")==0) {
        std::cout<<capabilities().dump()<<'\n'; return std::cout?0:5;
    }
    if (argc!=3 || (std::strcmp(argv[1],"start") && std::strcmp(argv[1],"resume")) || std::strcmp(argv[2],"--control-stdin")) {
        std::cerr<<"Usage: farloom-noqt-viewer capabilities | start|resume --control-stdin\n"; return 2;
    }
    try {
        PipeReader reader(0);
        EventWriter writer;
        std::string line;
        const auto deadline=monotonicMs()+10000;
        while (!reader.next(line,MaxStartBytes,50)) {
            if (reader.eof() || interrupted) return 4;
            if (monotonicMs()>deadline) throw std::runtime_error("Missing start record");
        }
        StartConfig config;
        try {config=StartConfig::parse(line);} catch (...) {eraseSecret(line.data(),line.size()); throw;}
        eraseSecret(line.data(),line.size()); line.clear();
        if (config.resume!=(std::strcmp(argv[1],"resume")==0)) throw std::runtime_error("Action mismatch");
        if (interrupted) return 4;
        Session session(config,reader,writer);
        return session.run();
    } catch (const std::exception&) {
        // Never echo parser exceptions: those can quote credential-bearing JSON.
        std::cerr<<"Invalid viewer bootstrap or private control transport\n"; return 2;
    }
}
