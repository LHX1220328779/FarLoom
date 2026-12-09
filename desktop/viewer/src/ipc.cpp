// SPDX-License-Identifier: GPL-3.0-or-later
#include "ipc.hpp"
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace viewer {
PipeReader::PipeReader(int fd) : fd_(fd), flags_(fcntl(fd,F_GETFL)) {
    struct stat st{};
    if (flags_<0 || fstat(fd,&st)!=0 || (!S_ISFIFO(st.st_mode) && !S_ISSOCK(st.st_mode)) ||
        fcntl(fd,F_SETFL,flags_|O_NONBLOCK)!=0) throw std::runtime_error("Viewer requires inherited private stdin pipe");
}
PipeReader::~PipeReader() {
    eraseSecret(pending_.data(),pending_.size());
    fcntl(fd_,F_SETFL,flags_);
}
bool PipeReader::next(std::string& line, size_t limit, int waitMs) {
    auto take=[&]() {
        const auto end=pending_.find('\n');
        if ((end==std::string::npos && pending_.size()>limit) || (end!=std::string::npos && end>limit))
            throw std::runtime_error("Viewer input record exceeds limit");
        if (end==std::string::npos) return false;
        line.assign(pending_.data(),end);
        eraseSecret(pending_.data(),end+1);
        pending_.erase(0,end+1);
        return true;
    };
    if (take()) return true;
    pollfd p{fd_,POLLIN,0};
    const int ready=poll(&p,1,waitMs);
    if (ready<0 && errno!=EINTR) throw std::runtime_error("Viewer input pipe failed");
    if (ready<=0) return false;
    char buf[4096];
    const auto size=read(fd_,buf,sizeof(buf));
    if (size>0) {
        pending_.append(buf,size_t(size)); eraseSecret(buf,size_t(size));
        if (pending_.size()>limit+4096) throw std::runtime_error("Viewer input buffer exceeded");
        return take();
    }
    if (size==0) eof_=true;
    else if (errno!=EAGAIN && errno!=EINTR) throw std::runtime_error("Viewer input pipe failed");
    if (eof_ && !pending_.empty()) throw std::runtime_error("Truncated viewer input record");
    return false;
}
EventWriter::EventWriter(int fd) : fd_(fd),flags_(fcntl(fd,F_GETFL)) {
    if (flags_<0 || fcntl(fd,F_SETFL,flags_|O_NONBLOCK)!=0) throw std::runtime_error("Viewer event pipe failed");
    // Opt-in, private diagnostics only. No IO is added to media/input callbacks.
    // Each Viewer has its own file; reconnects cannot overwrite prior samples.
    if(const auto* directory=std::getenv("FARLOOM_VIDEO_TRACE_DIR");directory && *directory) {
        const int dir=open(directory,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if(dir>=0) {
            const auto name="viewer-video-"+std::to_string(getpid())+".jsonl";
            traceFd_=openat(dir,name.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
            close(dir);
        }
        if(traceFd_<0) traceWriteFailed_=true;
    }
    thread_=std::thread(&EventWriter::run,this);
}
EventWriter::~EventWriter() { finish(); if(traceFd_>=0)close(traceFd_); fcntl(fd_,F_SETFL,flags_); }
void EventWriter::send(Json j) {
    const bool trace=videoTraceEnabled() && j.value("event",std::string())=="statistics";
    auto line=j.dump(-1,' ',false,Json::error_handler_t::replace)+"\n";
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_ || closing_) return;
    if (queue_.size()>=128 || bytes_+line.size()>1024*1024 || line.size()>MaxEventBytes) { failed_=true; ready_.notify_one(); return; }
    bytes_+=line.size(); queue_.push_back({std::move(line),trace}); ready_.notify_one();
}
void EventWriter::finish() {
    { std::lock_guard<std::mutex> lock(mutex_); closing_=true; ready_.notify_one(); }
    if (thread_.joinable()) thread_.join();
}
void EventWriter::run() {
    while (!failed_) {
        PendingEvent pending;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            ready_.wait(lock,[&]{return failed_ || closing_ || !queue_.empty();});
            if (failed_ || (closing_ && queue_.empty())) break;
            pending=std::move(queue_.front()); queue_.pop_front(); bytes_-=pending.line.size();
        }
        const auto& line=pending.line;
        const auto end=std::chrono::steady_clock::now()+std::chrono::milliseconds(250);
        size_t offset=0;
        while (offset<line.size() && !failed_) {
            const auto n=write(fd_,line.data()+offset,line.size()-offset);
            if (n>0) {offset+=size_t(n); continue;}
            if (n<0 && (errno==EAGAIN || errno==EINTR) && std::chrono::steady_clock::now()<end) {
                pollfd p{fd_,POLLOUT,0}; poll(&p,1,10); continue;
            }
            failed_=true;
        }
        // Reuse the existing writer thread and batch at the statistics cadence.
        // A write error disables tracing; slow local file IO can delay this
        // writer. Incomplete traces are never credited as zero drops.
        if(pending.trace && !traceWriteFailed_) {
            size_t written=0;
            while(written<line.size()) {
                const auto n=write(traceFd_,line.data()+written,line.size()-written);
                if(n>0) written+=size_t(n);
                else if(n<0 && errno==EINTR) continue;
                else {traceWriteFailed_=true;break;}
            }
        }
    }
}
} // namespace viewer
