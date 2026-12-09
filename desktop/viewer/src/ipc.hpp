// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace viewer {
// Parent inherits private stdin/stdout pipes. No sockets/listeners are created.
class PipeReader {
public:
    explicit PipeReader(int fd);
    ~PipeReader();
    bool next(std::string& line, size_t limit, int waitMs=0);
    bool eof() const { return eof_; }
private:
    int fd_, flags_;
    bool eof_=false;
    std::string pending_;
};

// A slow/closed parent cannot block a media/input callback. Queue or write
// failure is terminal; the SDL thread sees failed() and releases input/stops.
class EventWriter {
public:
    explicit EventWriter(int fd=1);
    ~EventWriter();
    void send(Json);
    bool failed() const { return failed_; }
    bool videoTraceEnabled() const {return traceFd_>=0;}
    bool videoTraceWriteFailed() const {return traceWriteFailed_;}
    void finish();
private:
    void run();
    int fd_, flags_;
    int traceFd_=-1;
    std::atomic<bool> traceWriteFailed_{false};
    std::atomic<bool> failed_{false};
    bool closing_=false;
    size_t bytes_=0;
    std::mutex mutex_;
    std::condition_variable ready_;
    struct PendingEvent {std::string line; bool trace;};
    std::deque<PendingEvent> queue_;
    std::thread thread_;
};
} // namespace viewer
