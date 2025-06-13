#include "session.hpp"

#include <sys/wait.h>
#include <signal.h>

namespace bash_hero {

void ContainerSession::cleanup() {
    active = stdout_reading = stderr_reading = false;

    if (stdin_fd != -1) {
        close(stdin_fd);
        stdin_fd = -1;
    }

    if (stdout_fd != -1) {
        close(stdout_fd);
        stdout_fd = -1;
    }

    if (stderr_fd != -1) {
        close(stderr_fd);
        stderr_fd = -1;
    }

    if (attach_pid > 0) {
        kill(attach_pid, SIGTERM);
        waitpid(attach_pid, nullptr, WNOHANG);
        attach_pid = -1;
    }

    if (container) {
        lxc_container_put(container.get());
        container = nullptr;
    }
}


}
