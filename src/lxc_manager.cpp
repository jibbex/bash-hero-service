#include "lxc_manager.hpp"
#include "config.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <errno.h> // For errno
#include <poll.h>
#include <ranges>
#include <sys/epoll.h> // For epoll
#include <sys/eventfd.h> // For eventfd
#include <sys/ioctl.h> // For FIONREAD
#include <sys/wait.h>

// Include for us_wakeup_loop (part of uSockets, usually linked with uWS)
extern "C" {
    struct us_loop_t; // Forward declaration from uSockets
    void us_wakeup_loop(struct us_loop_t* loop);
}

namespace bash_hero {

using namespace uWS;

void LxcManager::safe_close_fd(int& fd) {
    if (fd != -1) {
        if (close(fd) == -1) {
            spdlog::error("Failed to close fd {}: {}", fd, strerror(errno));
        }
        fd = -1;
    }
}

std::expected<void, std::string> LxcManager::set_non_blocking(int fd) {
    if (const int flags = fcntl(fd, F_GETFL, 0); flags == -1) {
        return std::unexpected(fmt::format("fcntl(F_GETFL) failed for fd {}: {}", fd, strerror(errno)));
    } else if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1) {
        return std::unexpected(fmt::format("fcntl(F_SETFL, O_NONBLOCK) failed for fd {}: {}", fd, strerror(errno)));
    }
    return {};
}

std::expected<void, std::string> LxcManager::destroy_container(ContainerSession* session) {
    if (!session || !session->container) {
        return std::unexpected("Attempted to destroy null or uninitialized container session");
    }

    spdlog::info("Destroying container '{}' for session {:#016x}...", session->container_name, session->session_id);

    // Attempt graceful shutdown
    if (session->container->is_running(session->container.get())) {
        spdlog::info("Shutting down container '{}' gracefully...", session->container_name);
        if (!session->container->shutdown(session->container.get(), cfg::Config::instance().get_container().timeout_sec)) {
            spdlog::warn("Graceful shutdown of container '{}' failed, trying to stop...", session->container_name);
            // Force stop if graceful shutdown fails
            if (!session->container->stop(session->container.get())) {
                return std::unexpected(fmt::format("Failed to stop container '{}' forcefully", session->container_name));
            }
        }
    }

    // Destroy the container's rootfs and configuration
    if (session->container->is_defined(session->container.get())) {
        spdlog::info("Destroying container '{}' filesystem...", session->container_name);
        if (!session->container->destroy(session->container.get())) {
            return std::unexpected(fmt::format("Failed to destroy container '{}' filesystem", session->container_name));
        }
    }

    // Release the liblxc container object itself
    session->container.reset(); // Calls lxc_container_put
    spdlog::info("Container '{}' for session {:#016x} destroyed and resources released.", session->container_name, session->session_id);
    return {};
}

// Callback function executed inside the container for attachment
int LxcManager::attach_function(void* payload) {
    // Set up proper terminal environment with more comprehensive settings
    setenv("TERM", "xterm-256color", 1);
    setenv("PS1", "\\u@\\h:\\w$ ", 1);
    setenv("HOME", "/root", 1);
    setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
    setenv("SHELL", "/bin/sh", 1);
    setenv("USER", "root", 1);
    setenv("LOGNAME", "root", 1);
    setenv("LC_ALL", "C.UTF-8", 1);
    setenv("LANG", "C.UTF-8", 1);
    setenv("DEBIAN_FRONTEND", "noninteractive", 1);

    // CRITICAL: Prevent bash/shell from exiting due to environment
    unsetenv("BASH_ENV");
    unsetenv("ENV");
    unsetenv("PROMPT_COMMAND");

    if (chdir("/root") != 0) {
        if (chdir("/") != 0) {
            spdlog::error("Failed to change to any directory in container's attach_function.");
        }
    }

    const char* shells[] = {
        "/bin/bash", "/bin/sh", "/usr/bin/bash", "/usr/bin/sh", nullptr
    };
    for (int i = 0; shells[i] != nullptr; ++i) {
        spdlog::debug("Trying to exec interactive login shell: {}", shells[i]);
        // The first argument is the path to the executable, the rest are arguments.
        // The last one must be nullptr.
        if (execl(shells[i], shells[i], "--login", "-i", nullptr) == 0) return 0;

        spdlog::debug("Trying to exec interactive shell: {}", shells[i]);
        if (execl(shells[i], shells[i], "-i", nullptr) == 0) return 0;

        spdlog::debug("Trying to exec non-interactive shell (fallback): {}", shells[i]);
        if (execl(shells[i], shells[i], nullptr) == 0) return 0;
    }

    spdlog::error("Failed to exec any shell in container's attach_function.");
    _exit(127); // Command not found
}

std::expected<void, std::string> LxcManager::init_epoll_thread(us_loop_t* loop_ptr) {
    if (initialized.load()) {
        return std::unexpected("I/O thread already initialized");
    }

    if (io_thread.joinable()) {
        return std::unexpected("I/O thread already running");
    }

    if (!loop_ptr) {
        return std::unexpected("Cannot initialize I/O thread: uSockets loop pointer is null");
    }
    epoll_ctx.uws_main_loop_ptr = loop_ptr;

    epoll_ctx.epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (epoll_ctx.epoll_fd == -1) {
        return std::unexpected(fmt::format("Failed to create epoll instance: {}", strerror(errno)));
    }

    epoll_ctx.wakeup_fd_read = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (epoll_ctx.wakeup_fd_read == -1) {
        safe_close_fd(epoll_ctx.epoll_fd);
        return std::unexpected(fmt::format("Failed to create eventfd (read): {}", strerror(errno)));
    }
    epoll_ctx.wakeup_fd_write = epoll_ctx.wakeup_fd_read;

    epoll_event event_epoll = {};
    event_epoll.events = EPOLLIN | EPOLLET; // Edge-triggered for eventfd
    event_epoll.data.fd = epoll_ctx.wakeup_fd_read;
    if (epoll_ctl(epoll_ctx.epoll_fd, EPOLL_CTL_ADD, epoll_ctx.wakeup_fd_read, &event_epoll) == -1) {
        safe_close_fd(epoll_ctx.epoll_fd);
        safe_close_fd(epoll_ctx.wakeup_fd_read);
        return std::unexpected(fmt::format("Failed to add eventfd to epoll: {}", strerror(errno)));
    }

    spdlog::info("Epoll and eventfd for I/O thread initialized. Wakeup FD: {}", epoll_ctx.wakeup_fd_read);

    io_thread = std::thread(&LxcManager::run_epoll_loop, this);
    initialized.store(true);

    return {};
}

void LxcManager::run_epoll_loop() {
    spdlog::info("Pipe I/O thread started.");

    std::vector<epoll_event> events(16);
    auto last_cleanup = std::chrono::steady_clock::now();

    while (!epoll_ctx.stop_thread.load()) {
        const int num_events = epoll_wait(epoll_ctx.epoll_fd, events.data(), events.size(), 100); // 100ms timeout
        if (num_events == -1) {
            if (errno == EINTR) continue;
            spdlog::error("epoll_wait failed in I/O thread: {}", strerror(errno));
            break;
        }

        // Periodic cleanup check
        if (auto now = std::chrono::steady_clock::now(); now - last_cleanup > std::chrono::milliseconds(CLEANUP_INTERVAL_MS)) {
            cleanup_expired_sessions();
            last_cleanup = now;
        }

        for (int i = 0; i < num_events; ++i) {
            int current_fd = events[i].data.fd;
            const uint32_t current_events = events[i].events;

            if (current_fd == epoll_ctx.wakeup_fd_read) {
                uint64_t val;
                if (read(current_fd, &val, sizeof(val)) == -1) {
                    spdlog::error("Failed to read from eventfd: {}", strerror(errno));
                }
                spdlog::debug("I/O thread woke up by eventfd, value: {}", val);

                // Iterate all sessions to check for pending stdin data
                std::shared_lock<std::shared_mutex> read_lock(sessions_mutex);
                for (auto const& [id, session_ptr] : sessions) {
                    if (session_ptr && session_ptr->master_fd != -1) {
                        std::unique_lock<std::mutex> stdin_lock(session_ptr->stdin_input_q_mutex);
                        epoll_event event_epoll = {};
                        event_epoll.events = EPOLLIN | EPOLLET; // Always monitor for output
                        event_epoll.data.fd = session_ptr->master_fd;

                        if (!session_ptr->stdin_input_q.empty()) {
                            // If data is pending, enable EPOLLOUT to monitor for writability
                            event_epoll.events |= EPOLLOUT;
                            epoll_ctl(epoll_ctx.epoll_fd, EPOLL_CTL_MOD, session_ptr->master_fd, &event_epoll);
                            spdlog::debug("Enabled EPOLLOUT for master_fd {} for session {:#016x}.", session_ptr->master_fd, id);
                        }
                    }
                }

            } else { // This is a PTY master FD from a container
                std::shared_lock<std::shared_mutex> read_lock(sessions_mutex);
                auto session_it = std::ranges::find_if(
                        sessions, [&](const auto& pair){
                    return pair.second && pair.second->master_fd == current_fd;
                });
                if (session_it == sessions.end()) {
                    spdlog::warn("Received event for unknown FD {}. Closing.", current_fd);
                    close(current_fd);
                    continue;
                }
                SessionId sessionId = session_it->first;
                ContainerSession* session = session_it->second.get();
                read_lock.unlock();

                if (current_events & (EPOLLIN | EPOLLHUP | EPOLLERR)) {
                    // Data available for read or HUP/ERR
                    char buffer[BUFFER_SIZE];
                    ssize_t bytes_read;
                    bool eof = false;

                    while ((bytes_read = read(current_fd, buffer, sizeof(buffer))) > 0) {
                        std::unique_lock<std::mutex> lock(session->output_buffer_mutex);
                        session->websocket_output_buffer.push(std::string(buffer, bytes_read));
                        spdlog::debug("Read {} bytes from PTY {} for session {:#016x}", bytes_read, current_fd, sessionId);
                    }

                    if (bytes_read == -1 && (errno != EAGAIN && errno != EWOULDBLOCK)) {
                         spdlog::error("Error reading from PTY {} for session {:#016x}: {}", current_fd, sessionId, strerror(errno));
                         eof = true;
                    } else if (bytes_read == 0) {
                         spdlog::info("EOF reached on PTY {} for session {:#016x}.", current_fd, sessionId);
                         eof = true;
                    }

                    // Signal uWS loop to send data if any was read
                    if (!session->websocket_output_buffer.empty()) {
                        if (session->uws_loop_ptr) {
                            us_wakeup_loop(session->uws_loop_ptr);
                        }
                    }

                    if (eof) {
                        // Mark session for cleanup
                        std::unique_lock<std::mutex> session_lock(session->session_mutex);
                        session->active = false;
                        if (session->uws_loop_ptr) {
                            us_wakeup_loop(session->uws_loop_ptr);
                        }
                        // Remove FD from epoll
                        epoll_ctl(epoll_ctx.epoll_fd, EPOLL_CTL_DEL, current_fd, nullptr);
                    }
                }

                if (current_events & EPOLLOUT) {
                    // PTY is writable
                    std::unique_lock<std::mutex> stdin_lock(session->stdin_input_q_mutex);
                    while (!session->stdin_input_q.empty()) {
                        const std::string& msg = session->stdin_input_q.front();
                        if (const ssize_t bytes_written = write(current_fd, msg.data(), msg.size()); bytes_written == -1) {
                            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                                spdlog::debug("PTY {} pipe buffer full for session {:#016x}.", current_fd, sessionId);
                                break;
                            }
                            spdlog::error("Error writing to PTY {} for session {:#016x}: {}", current_fd, sessionId, strerror(errno));
                            session->stdin_input_q.pop();
                            break;
                        } else {
                            if (static_cast<size_t>(bytes_written) < msg.size()) {
                                session->stdin_input_q.front().erase(0, bytes_written);
                            } else {
                                session->stdin_input_q.pop();
                            }
                        }
                    }

                    // If queue is now empty, remove EPOLLOUT interest
                    if (session->stdin_input_q.empty()) {
                        epoll_event event_epoll = {};
                        event_epoll.events = EPOLLIN | EPOLLET;
                        event_epoll.data.fd = current_fd;
                        epoll_ctl(epoll_ctx.epoll_fd, EPOLL_CTL_MOD, current_fd, &event_epoll);
                        spdlog::debug("Removed EPOLLOUT from PTY {} for session {:#016x}.", current_fd, sessionId);
                    }
                }
            }
        }
    }
    spdlog::info("Pipe I/O thread stopping.");
}

std::expected<void, std::string> LxcManager::create_container_if_needed(ContainerSession* session,
                                                                       std::string_view distrib,
                                                                       std::string_view release,
                                                                       std::string_view arch) {
    if (!session || !session->container) {
        return std::unexpected("Session or container handle is null for create_container_if_needed");
    }

    if (session->container->is_defined(session->container.get())) {
        spdlog::info("Container '{}' already defined.", session->container_name);
        if (session->container->load_config(session->container.get(), nullptr)) {
            return {};
        } else {
            spdlog::warn("Existing container '{}' has corrupted config or cannot be loaded, attempting to destroy and recreate.", session->container_name);
            if (session->container->is_running(session->container.get())) {
                session->container->stop(session->container.get());
            }
            session->container->destroy(session->container.get());
        }
    }

    spdlog::info("Creating new container '{}'...", session->container_name);
    const bool creation_result = session->container->createl(session->container.get(),
                                                             "download",
                                                             nullptr,
                                                             nullptr,
                                                             0,
                                                             "-d", distrib.data(),
                                                             "-r", release.data(),
                                                             "-a", arch.data(),
                                                             nullptr);

    if (creation_result) {
        spdlog::info("Successfully created container '{}' with {}/{}/{}",
                     session->container_name, distrib, release, arch);
        std::this_thread::sleep_for(std::chrono::seconds(2));

        if (session->container->is_defined(session->container.get())) {
            return {};
        } else {
            return std::unexpected(fmt::format("Container '{}' was created but not defined after sleep", session->container_name));
        }
    } else {
        std::string error_details = session->container->error_string ? session->container->error_string : "No error details available from liblxc";
        return std::unexpected(fmt::format("Failed to create container '{}': {} - LXC error: {}",
                                         session->container_name, strerror(errno), error_details));
    }
}

std::expected<void, std::string> LxcManager::configure_container_for_attachment(ContainerSession* session) {
    if (!session || !session->container) {
        return std::unexpected("Session or container handle is null for configure_container_for_attachment");
    }

    // Config items to set on the container before starting it
    std::vector<std::pair<std::string, std::string>> config_items = {
        {"lxc.uts.name", session->container_name},
        {"lxc.cgroup2.memory.max", cfg::Config::instance().get_container().memory_limit},
        {"lxc.cgroup2.cpu.max", fmt::format("{} 100000", static_cast<int>(cfg::Config::instance().get_container().cpu_limit * 100000))},
        {"lxc.net.0.type", "none"},
        {"lxc.mount.auto", "proc:rw sys:rw cgroup:rw"},
        {"lxc.mount.entry", "/dev/pts dev/pts none defaults 0 0"},
        {"lxc.mount.entry", "/dev/shm dev/shm none defaults 0 0"},
        {"lxc.console.path", "none"},
        {"lxc.tty.max", "4"},
        {"lxc.pty.max", "1024"},
        {"lxc.ephemeral", "1"}
    };

    if (!session->container->load_config(session->container.get(), nullptr)) {
        return std::unexpected(fmt::format("Failed to load config for container '{}' before setting items", session->container_name));
    }

    for (const auto& [key, value] : config_items) {
        if (!session->container->set_config_item(session->container.get(), key.c_str(), value.c_str())) {
            spdlog::warn("Failed to set config item {}=\"{}\" for container '{}'. Error: {}",
                         key, value, session->container_name, strerror(errno));
        } else {
            spdlog::debug("Set config item {}=\"{}\" for container '{}'.", key, value, session->container_name);
        }
    }

    if (!session->container->save_config(session->container.get(), nullptr)) {
        return std::unexpected(fmt::format("Failed to save container config for '{}'. This is critical", session->container_name));
    }

    return {};
}

std::expected<void, std::string> LxcManager::start_container_safely(ContainerSession* session) {
    if (!session || !session->container) {
        return std::unexpected("Session or container handle is null for start_container_safely");
    }

    if (session->container->is_running(session->container.get())) {
        spdlog::info("Container '{}' is already running.", session->container_name);
        return {};
    }

    spdlog::info("Starting container '{}'...", session->container_name);

    if (!session->container->start(session->container.get(), 1, nullptr)) {
        std::string state_info = "unknown";
        if (const auto state = session->container->state(session->container.get())) {
            state_info = state;
        }

        std::string error_details = session->container->error_string ? session->container->error_string : "No error details available from liblxc";
        return std::unexpected(fmt::format("Could not start container '{}'. Current state: {}. Error: {} - LXC error: {}",
                                         session->container_name, state_info, strerror(errno), error_details));
    }

    spdlog::info("Container '{}' start command issued.", session->container_name);
    return {};
}

std::expected<void, std::string> LxcManager::wait_for_container_ready(ContainerSession* session) {
    if (!session || !session->container) {
        return std::unexpected("Session or container handle is null for wait_for_container_ready");
    }

    spdlog::debug("Waiting for container '{}' to be ready...", session->container_name);

    if (!session->container->wait(session->container.get(), "RUNNING", 30)) {
        return std::unexpected(fmt::format("Container '{}' failed to reach RUNNING state within timeout", session->container_name));
    }

    // Additional wait to ensure init system is ready
    int retries = 0;
    constexpr int max_retries = 20; // 10 seconds (500ms * 20)
    while (retries < max_retries) {
        pid_t test_pid = -1;
        lxc_attach_options_t test_options = LXC_ATTACH_OPTIONS_DEFAULT;
        test_options.attach_flags = LXC_ATTACH_CLEAR_ENV;
        test_options.namespaces = CLONE_NEWPID | CLONE_NEWUTS; // Test minimal namespaces

        const int test_ret = session->container->attach(session->container.get(),
                                                 [](void*){
                                                     _exit(0);
                                                     return 0; // Dummy function to test attachment
                                                 },
                                                  nullptr,
                                                  &test_options,
                                                  &test_pid);

        if (test_ret == 0 && test_pid > 0) {
            int status;
            if (waitpid(test_pid, &status, 0) != -1 && WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                spdlog::debug("Container '{}' attachment test successful.", session->container_name);
                return {};
            }
        }
        retries++;
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
    return std::unexpected(fmt::format("Container '{}' init system never became ready for attachment", session->container_name));
}

std::expected<void, std::string> LxcManager::setup_pty_and_attach(ContainerSession* session) {
    if (!session || !session->container) {
        return std::unexpected("Session or container handle is null for setup_pty_and_attach");
    }

    int master_fd, slave_fd;
    if (openpty(&master_fd, &slave_fd, nullptr, nullptr, nullptr) == -1) {
        return std::unexpected(fmt::format("Failed to create PTY for session {:#016x}: {}",
                                         session->session_id, strerror(errno)));
    }

    if (auto result = set_non_blocking(master_fd); !result) {
        close(master_fd);
        close(slave_fd);
        return std::unexpected(result.error());
    }

    termios term_attrs {};
    if (tcgetattr(slave_fd, &term_attrs) == 0) {
        // Set up terminal for interactive shell
        term_attrs.c_lflag |= (ICANON | ECHO | ECHOE | ECHOK | ECHONL);
        term_attrs.c_iflag |= (ICRNL | IXON);
        term_attrs.c_oflag |= (OPOST | ONLCR);
        if (tcsetattr(slave_fd, TCSANOW, &term_attrs) == -1) {
            spdlog::warn("Failed to set terminal attributes for slave PTY {}: {}", slave_fd, strerror(errno));
        }
    } else {
        spdlog::warn("Failed to get terminal attributes for slave PTY {}: {}", slave_fd, strerror(errno));
    }

    lxc_attach_options_t attach_options = LXC_ATTACH_OPTIONS_DEFAULT;
    attach_options.stdin_fd = slave_fd;
    attach_options.stdout_fd = slave_fd;
    attach_options.stderr_fd = slave_fd;
    attach_options.attach_flags = LXC_ATTACH_CLEAR_ENV;
    attach_options.namespaces = -1; // Attach to all namespaces
    attach_options.personality = -1;

    const char* env_vars[] = {
        "TERM=xterm-256color",
        "HOME=/root",
        "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
        "SHELL=/bin/bash",
        "USER=root",
        "LOGNAME=root",
        "LC_ALL=C.UTF-8",
        "LANG=C.UTF-8",
        nullptr
    };

    attach_options.extra_env_vars = const_cast<char **>(env_vars);

    int attach_attempts = 0;
    constexpr int max_attach_attempts = 5;
    int ret = -1;
    pid_t temp_pid = -1;

    while (attach_attempts < max_attach_attempts) {
        ret = session->container->attach(session->container.get(),
                                         attach_function,
                                         nullptr,
                                         &attach_options,
                                         &temp_pid);

        if (ret == 0 && temp_pid > 0) {
            session->attach_pid = temp_pid;
            spdlog::debug("Successfully attached to container '{}' on attempt {} (PID: {})",
                          session->container_name, attach_attempts + 1, session->attach_pid);
            break;
        }

        spdlog::warn("Attachment attempt {} failed for container '{}' (return code: {}, PID: {}). Error: {}",
                     attach_attempts + 1, session->container_name, ret, temp_pid, strerror(errno));

        attach_attempts++;
        if (attach_attempts < max_attach_attempts) {
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    }

    if (attach_attempts >= max_attach_attempts) {
        close(master_fd);
        close(slave_fd);
        return std::unexpected(fmt::format("Failed to attach to container '{}' after {} attempts",
                                         session->container_name, max_attach_attempts));
    }

    close(slave_fd);
    session->master_fd = master_fd;
    session->stdin_fd = master_fd;
    session->stdout_fd = master_fd;

    if (auto result = verify_shell_startup(session); !result) {
        session->cleanup();
        return std::unexpected(result.error());
    }

    // Add PTY master FD to epoll for monitoring
    epoll_event event_epoll = {};
    event_epoll.events = EPOLLIN | EPOLLET; // Edge-triggered input monitoring
    event_epoll.data.fd = master_fd;
    if (epoll_ctl(instance()->epoll_ctx.epoll_fd, EPOLL_CTL_ADD, master_fd, &event_epoll) == -1) {
        session->cleanup();
        return std::unexpected(fmt::format("Failed to add PTY master FD {} to epoll: {}", master_fd, strerror(errno)));
    }

    spdlog::info("PTY for session {:#016x} configured, attached, and shell verified.", session->session_id);
    session->active = true;
    return {};
}

std::expected<void, std::string> LxcManager::verify_shell_startup(ContainerSession* session) {
    if (!session || session->master_fd == -1) {
        return std::unexpected("Invalid session or master_fd for shell startup verification");
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    int status;
    if (const pid_t wait_result = waitpid(session->attach_pid, &status, WNOHANG); wait_result > 0) {
        return std::unexpected(fmt::format("Attached process {} for container '{}' exited immediately with status {}. Shell startup failed",
                                         session->attach_pid, session->container_name, status));
    }

    const auto test_cmd = "echo 'SHELL_READY_PROMPT'\n";
    write(session->master_fd, test_cmd, strlen(test_cmd));

    char test_buffer[256];
    std::string accumulated_output;
    int read_attempts = 0;
    constexpr int max_read_attempts = 40;

    while (read_attempts < max_read_attempts) {
        pollfd pfd{.fd = session->master_fd, .events = POLLIN, .revents = 0};
        if (poll(&pfd, 1, 100) > 0) { // 100ms timeout
            if (pfd.revents & POLLIN) {
                if (const ssize_t bytes_read = read(session->master_fd, test_buffer, sizeof(test_buffer) - 1); bytes_read > 0) {
                    test_buffer[bytes_read] = '\0';
                    accumulated_output.append(test_buffer, bytes_read);
                    if (accumulated_output.find("SHELL_READY_PROMPT") != std::string::npos ||
                        accumulated_output.find("$") != std::string::npos ||
                        accumulated_output.find("#") != std::string::npos) {
                        spdlog::info("Shell for container '{}' is responsive and ready.", session->container_name);
                        write(session->master_fd, "\n", 1);
                        return {};
                    }
                } else if (bytes_read == 0) {
                    return std::unexpected(fmt::format("Shell PTY {} closed unexpectedly", session->master_fd));
                }
            }
        }
        read_attempts++;
    }

    return std::unexpected(fmt::format("Shell for container '{}' did not respond to test command or show prompt", session->container_name));
}

std::expected<void, std::string> LxcManager::initialize_container(ContainerSession* session, const cfg::Containers &config) {
    if (!session) {
        return std::unexpected("Container session is null during initialization");
    }

    struct lxc_container* container_handle = lxc_container_new(session->container_name.c_str(), nullptr);
    if (!container_handle) {
        return std::unexpected(fmt::format("Failed to create lxc_container handle for '{}'", session->container_name));
    }
    session->container.reset(container_handle);

    if (auto result = create_container_if_needed(session, config.distribution, config.release, config.arch); !result) {
        return std::unexpected(fmt::format("Failed to create or verify container '{}': {}", session->container_name, result.error()));
    }

    if (auto result = configure_container_for_attachment(session); !result) {
        if (session->container->is_defined(session->container.get())) {
             session->container->destroy(session->container.get());
        }
        return std::unexpected(fmt::format("Failed to configure container '{}' for attachment: {}", session->container_name, result.error()));
    }

    if (auto result = start_container_safely(session); !result) {
        return std::unexpected(fmt::format("Failed to start container '{}': {}", session->container_name, result.error()));
    }

    if (auto result = wait_for_container_ready(session); !result) {
        return std::unexpected(fmt::format("Container '{}' never became ready for attachment: {}", session->container_name, result.error()));
    }

    if (auto result = setup_pty_and_attach(session); !result) {
        return std::unexpected(fmt::format("Failed to set up PTY and attach to container '{}': {}", session->container_name, result.error()));
    }

    return {};
}

void LxcManager::shutdown() {
    spdlog::info("LXC Manager shutdown initiated...");

    // Signal I/O thread to stop
    epoll_ctx.stop_thread.store(true);

    // Wake up the I/O thread if it's sleeping
    if (epoll_ctx.wakeup_fd_write != -1) {
        constexpr uint64_t val = 1;
        write(epoll_ctx.wakeup_fd_write, &val, sizeof(val));
    }

    // Stop all active sessions first
    std::vector<SessionId> all_sessions{std::ranges::size(sessions)};
    {
        std::shared_lock lock(sessions_mutex);
        for (const auto &pair : std::ranges::views::values(sessions)) {
            all_sessions.push_back(pair->session_id);
        }
    }

    for(SessionId id : all_sessions) {
        std::unique_lock lock(sessions_mutex);
        if (auto it = sessions.find(id); it != sessions.end()) {
             if (it->second) {
                // Remove from epoll before cleanup
                if (it->second->master_fd != -1) {
                    epoll_ctl(epoll_ctx.epoll_fd, EPOLL_CTL_DEL, it->second->master_fd, nullptr);
                }
                destroy_container(it->second.get());
                it->second->cleanup();
            }
            sessions.erase(it);
        }
    }

    // Wait for I/O thread to finish
    if (io_thread.joinable()) {
        io_thread.join();
    }

    // Clean up epoll resources
    safe_close_fd(epoll_ctx.epoll_fd);
    safe_close_fd(epoll_ctx.wakeup_fd_read);

    ws_to_session.clear();

    spdlog::info("LXC Manager shutdown completed.");
}

std::expected<SessionId, std::string> LxcManager::create_session(WebSocket* ws, SessionId ws_data_id,
                                                                const cfg::Containers &config,
                                                                us_loop_t* uws_loop_ptr) {
    if (!ws) {
        return std::unexpected("WebSocket pointer is null");
    }

    if (!initialized.load()) {
        return std::unexpected("LXC Manager not initialized. Call init_epoll_thread() first");
    }

    SessionId session_id = next_session_id.fetch_add(1);
    std::string container_name = fmt::format("{}{}", container_prefix, session_id);

    auto session = std::make_unique<ContainerSession>(session_id, ws_data_id, container_name, ws, uws_loop_ptr);

    if (auto result = initialize_container(session.get(), config); !result) {
        return std::unexpected(result.error());
    }

    // Add session to maps with proper locking
    {
        std::unique_lock lock(sessions_mutex);

        // Check if we've exceeded max containers
        if (sessions.size() >= static_cast<size_t>(config.max_containers)) {
            return std::unexpected(fmt::format("Maximum number of containers ({}) reached", config.max_containers));
        }

        sessions[session_id] = std::move(session);
        ws_to_session[ws] = session_id;
    }

    spdlog::info("Session {:#016x} created successfully for WebSocket user {:#016x}", session_id, ws_data_id);
    return session_id;
}

void LxcManager::destroy_session(const WebSocket * ws) {
    if (!ws) {
        spdlog::warn("Attempted to destroy session for null WebSocket");
        return;
    }

    SessionId session_id;
    std::shared_ptr<ContainerSession> session_to_destroy;

    {
        std::unique_lock lock(sessions_mutex);
        const auto it = ws_to_session.find(const_cast<WebSocket*>(ws));
        if (it == ws_to_session.end()) {
            spdlog::debug("No session found for WebSocket during destroy_session");
            return;
        }

        session_id = it->second;
        ws_to_session.erase(it);

        if (const auto session_it = sessions.find(session_id); session_it != sessions.end()) {
            session_to_destroy = std::move(session_it->second);
            sessions.erase(session_it);
        }
    } // Release mutex before cleanup

    if (session_to_destroy) {
        spdlog::info("Destroying session {:#016x}...", session_id);

        // Remove from epoll before cleanup
        if (session_to_destroy->master_fd != -1) {
            epoll_ctl(epoll_ctx.epoll_fd, EPOLL_CTL_DEL, session_to_destroy->master_fd, nullptr);
        }

        destroy_container(session_to_destroy.get());
        session_to_destroy->cleanup();

        spdlog::info("Session {:#016x} destroyed successfully", session_id);
    }
}

std::expected<void, std::string> LxcManager::write_to_session(const WebSocket * ws, const std::string& data) {
    if (!ws) {
        return std::unexpected("WebSocket is null for write operation");
    }

    if (data.empty()) {
        return {}; // Nothing to write, but not an error
    }

    std::shared_lock sessions_read_lock(sessions_mutex);
    const auto it = ws_to_session.find(const_cast<WebSocket*>(ws));
    if (it == ws_to_session.end()) {
        return std::unexpected("No session found for WebSocket during write operation");
    }

    const auto session_it = sessions.find(it->second);
    if (session_it == sessions.end() || !session_it->second || !session_it->second->active) {
        return std::unexpected(fmt::format("Session {:#016x} is inactive or non-existent", it->second));
    }
    ContainerSession* session = session_it->second.get();
    sessions_read_lock.unlock(); // Release lock on map before locking session specific data

    // Lock the session's input queue and push the data
    std::unique_lock<std::mutex> input_lock(session->stdin_input_q_mutex);
    session->stdin_input_q.push(data);
    input_lock.unlock();

    session->last_activity = std::chrono::steady_clock::now();

    // Signal the I/O thread to process stdin writes
    if (epoll_ctx.wakeup_fd_write != -1) {
        constexpr uint64_t val = 1;
        if (const ssize_t res = write(epoll_ctx.wakeup_fd_write, &val, sizeof(val)); res == -1) {
            return std::unexpected(fmt::format("Failed to write to wakeup_fd_write for session {:#016x}: {}",
                                             session->session_id, strerror(errno)));
        }
    }

    return {};
}

auto LxcManager::get_session_output(const SessionId sessionId, std::string &output_data) const -> bool {
    std::shared_lock sessions_read_lock(sessions_mutex);
    const auto it = sessions.find(sessionId);
    if (it == sessions.end() || !it->second) {
        return false;
    }

    ContainerSession* session = it->second.get();
    std::unique_lock output_lock(session->output_buffer_mutex);

    if (!session->websocket_output_buffer.empty()) {
        output_data = std::move(session->websocket_output_buffer.front());
        session->websocket_output_buffer.pop();
        return true;
    }
    return false;
}

auto LxcManager::cleanup_expired_sessions() -> void {
    const auto now = std::chrono::steady_clock::now();
    const auto timeout_duration = std::chrono::seconds(cfg::Config::instance().get_authentication().timeout_sec);

    std::vector<SessionId> sessions_to_cleanup;

    {
        std::shared_lock read_lock(sessions_mutex);
        for (const auto& [id, session_ptr] : sessions) {
            if (session_ptr && session_ptr->active && (now - session_ptr->last_activity > timeout_duration)) {
                sessions_to_cleanup.push_back(id);
            }
        }
    }

    for (SessionId id : sessions_to_cleanup) {
        std::unique_lock write_lock(sessions_mutex);
        if (auto it = sessions.find(id); it != sessions.end() && it->second) {
            ContainerSession* session = it->second.get();
            spdlog::info("Marking session {:#016x} as expired (container: '{}').", id, session->container_name);

            session->active = false;
            {
                std::lock_guard output_lock(session->output_buffer_mutex);
                session->websocket_output_buffer.push(fmt::format("Session {:#016x} has expired due to inactivity.\r\n", id));
            }

            if (session->uws_loop_ptr) {
                us_wakeup_loop(session->uws_loop_ptr);
            }

            // Remove from epoll
            if (session->master_fd != -1) {
                epoll_ctl(epoll_ctx.epoll_fd, EPOLL_CTL_DEL, session->master_fd, nullptr);
            }

            destroy_container(session);
            session->cleanup();
            sessions.erase(it);
        }
    }
}

} // namespace bash_hero