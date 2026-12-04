#include "process.h"
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>

namespace FarLoom {
int superviseNative(int argc, char **argv) {
    if (argc < 1 || argv[0][0] != '/') return 126;
    sigset_t mask;
    sigemptyset(&mask);
    for (int signal : {SIGCHLD,SIGTERM,SIGINT,SIGHUP,SIGUSR1}) sigaddset(&mask,signal);
    if (sigprocmask(SIG_BLOCK,&mask,nullptr) != 0) return 126;
    if (prctl(PR_SET_PDEATHSIG,SIGTERM)<0 || getppid()==1) return 126;
    const int fd=signalfd(-1,&mask,SFD_CLOEXEC);
    if (fd<0) return 126;
    int ready[2];
    if(pipe2(ready,O_CLOEXEC)<0){close(fd);return 126;}
    const pid_t child=fork();
    if(child<0){close(fd);close(ready[0]);close(ready[1]);return 126;}
    if(child==0) {
        close(fd);close(ready[0]);
        if(setsid()<0 || prctl(PR_SET_PDEATHSIG,SIGKILL)<0) _exit(126);
        if(getppid()==1)_exit(126);
        if(write(ready[1],"1",1)!=1)_exit(126);
        close(ready[1]);
        sigprocmask(SIG_UNBLOCK,&mask,nullptr);
        execv(argv[0],argv);
        const auto error=errno;
        std::perror("FarLoom native component");_exit(error==ENOENT?127:126);
    }
    close(ready[1]);
    char confirmation=0;
    ssize_t received;
    do {received=read(ready[0],&confirmation,1);} while(received<0 && errno==EINTR);
    close(ready[0]);
    if(received!=1 || confirmation!='1') {
        kill(child,SIGKILL);while(waitpid(child,nullptr,0)<0 && errno==EINTR){}close(fd);return 126;
    }
    using Clock=std::chrono::steady_clock;
    bool stopping=false;
    auto deadline=Clock::time_point::max();
    int status=126;
    bool reaped=false;
    for(;;) {
        siginfo_t info{};
        if(waitid(P_PID,static_cast<id_t>(child),&info,WEXITED|WNOHANG|WNOWAIT)<0 && errno!=EINTR) break;
        if(info.si_pid==child) {
            // Never reap the leader before the final group signal: its PID cannot
            // be recycled into an unrelated process group during cleanup.
            kill(-child,SIGKILL);
            int result=0;
            while(waitpid(child,&result,0)<0 && errno==EINTR) {}
            reaped=true;
            status=WIFEXITED(result)?WEXITSTATUS(result):128+WTERMSIG(result);
            break;
        }
        int timeout=-1;
        if(stopping) {
            timeout=static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now()).count());
            if(timeout<=0){kill(-child,SIGKILL);stopping=false;timeout=-1;}
        }
        pollfd event{fd,POLLIN,0};
        const int available=poll(&event,1,timeout);
        if(available<0){if(errno==EINTR)continue;kill(-child,SIGKILL);break;}
        if(available==0)continue;
        signalfd_siginfo signal{};
        if(read(fd,&signal,sizeof(signal))!=sizeof(signal))continue;
        if(signal.ssi_signo==SIGUSR1) {kill(-child,SIGKILL);stopping=false;}
        else if(signal.ssi_signo!=SIGCHLD && !stopping) {
            kill(-child,SIGTERM);stopping=true;deadline=Clock::now()+std::chrono::seconds(1);
        }
    }
    if(!reaped){kill(-child,SIGKILL);while(waitpid(child,nullptr,0)<0 && errno==EINTR){}}
    close(fd);
    return status;
}
}
