#pragma once
#include "../windows/contract.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <cstring>
#ifdef __APPLE__
#include <sys/un.h>
#endif

namespace browser {
class Session {
    static constexpr int fd = 3;
    const pid_t parent = getppid();
    const std::chrono::steady_clock::time_point born = std::chrono::steady_clock::now();
    std::string site;
    bool send_line(const std::string &line) const {
        return send(fd, line.data(), line.size(), MSG_DONTWAIT) == ssize_t(line.size());
    }
public:
    std::string initial;
    bool begin() {
        if (parent <= 1 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) return false;
        signal(SIGPIPE, SIG_IGN);
#ifdef __APPLE__
        pid_t peer = 0;
        socklen_t n = sizeof peer;
        if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &peer, &n) || peer != parent) return false;
#else
        ucred peer{};
        socklen_t n = sizeof peer;
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &n) ||
            peer.pid != parent || peer.uid != geteuid()) return false;
#endif
        pollfd p{fd, POLLIN, 0};
        if (poll(&p, 1, 3000) != 1) return false;
        char data[2060];
        auto count = recv(fd, data, sizeof data, MSG_DONTWAIT);
        if (count <= 5 || data[count-1] != '\n' || memcmp(data, "FJ1 ", 4)) return false;
        initial.assign(data+4, count-5);
        site = fjbrowser::origin(initial);
#ifdef FJ_LOCAL_TEST
        site.clear();
        if (initial.starts_with("http://127.0.0.1:") && initial.ends_with("/start")) {
            auto port = initial.substr(17, initial.size()-23);
            if (port.size() <= 5 && !port.empty() && port.find_first_not_of("0123456789") == port.npos)
                site = initial.substr(0, initial.size()-6);
        }
#endif
        return !site.empty();
    }
    bool ready() const { return send_line("FJ1 READY tabs review\n"); }
    bool alive() const {
        pollfd p{fd, POLLIN, 0};
        return getppid() == parent && poll(&p, 1, 0) == 0 &&
            std::chrono::steady_clock::now()-born < std::chrono::milliseconds(fjbrowser::lifetime_ms);
    }
    bool allows(const std::string &url) const {
#ifdef FJ_LOCAL_TEST
        return url.starts_with(site + "/") && url.size() <= fjbrowser::capacity;
#else
        return fjbrowser::origin(url) == site;
#endif
    }
    bool selectable(const std::string &url) const {
        return allows(url) && url.find_first_of("?#\r\n") == url.npos;
    }
    int offer(const std::string &url) const {
        return alive() && selectable(url) && send_line("FJ1 OFFER " + url + "\n") ? 3 : 1;
    }
};
}
