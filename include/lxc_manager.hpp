/**
 * \file lxc_manager.hpp
 * \brief Manages the lifecycle and I/O of Linux containers (LXC) using io_uring.
 *
 * This header defines the core components for a high-performance LXC manager,
 * including data structures for sessions, a singleton class to manage the
 * containers, and a dedicated thread for asynchronous I/O operations with io_uring.
 * It integrates with liblxc to create and control container instances, providing
 * a robust and scalable solution for running isolated shell environments.
 */
#pragma once

#include "config.hpp"
#include "typedef.hpp"

#include <string>
#include <memory>
#include <liburing.h>
#include <vector>
#include <iostream>
#include <thread>
#include <chrono>
#include <unordered_map>
#include <atomic>
#include <future>

#include "fmt/core.h"
#include "fmt/format.h"

#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <pty.h>
#include <termios.h>

#include <lxc/attach_options.h>
#include <lxc/lxccontainer.h>

#include <fmt/format.h>
#include <shared_mutex>
#include <fstream>

#include "spdlog/spdlog.h"

namespace bash_hero {

/**
 * \brief Size of the I/O buffers for reading from and writing to containers.
 *
 * This constant defines the size in bytes of the buffers used for
 * asynchronous read/write operations with `io_uring`.
 */
constexpr static size_t BUFFER_SIZE { 1024 * 4 };

/**
 * \brief Interval for cleanup and idle session checks.
 *
 * This constant specifies the timeout interval in milliseconds for the
 * `io_uring` timeout operation, which is used to periodically check for
 * and clean up inactive container sessions.
 */
constexpr static size_t CLEANUP_INTERVAL_MS { 60000 };

/**
 * \enum UringOpType
 * \brief Enumerates the types of operations submitted to `io_uring`.
 *
 * This enumeration provides a way to identify and handle different
 * asynchronous I/O and event operations within the `io_uring` completion queue.
 */
enum class UringOpType {
    READ_STDOUT, ///< Asynchronous read operation on the container's standard output.
    READ_STDERR, ///< Asynchronous read operation on the container's standard error.
    WRITE_STDIN, ///< Asynchronous write operation to the container's standard input.
    TIMEOUT,     ///< Timeout event, used for periodic tasks like session cleanup.
    CLEANUP      ///< A special operation type used during manager shutdown.
};

/**
 * \struct UringUserData
 * \brief Data structure to associate with an `io_uring` submission queue entry.
 *
 * This struct serves as the payload for `io_uring` operations, allowing the
 * completion queue entry to carry all the necessary context back to the
 * application, such as the operation type, session ID, and buffer pointers.
 */
struct UringUserData {
    UringOpType op_type;         ///< The type of the `io_uring` operation.
    SessionId session_id;        ///< The unique identifier of the session.
    char* buffer;                ///< A pointer to the I/O buffer.
    size_t buffer_size;          ///< The size of the I/O buffer.
    int file_descriptor;         ///< The file descriptor involved in the operation.

    /**
     * \brief Constructs a default UringUserData object.
     *
     * Initializes the object with default values, typically used for
     * cleanup operations.
     */
    UringUserData() : op_type{UringOpType::CLEANUP}, session_id{0}, buffer{nullptr},
                      buffer_size{0}, file_descriptor{-1} {}
};

/**
 * \struct ContainerSession
 * \brief Represents a single interactive container session.
 *
 * This struct encapsulates all the state and resources required for a single
 * user's session with a dedicated Linux container. It includes the container
 * handle, I/O file descriptors, buffers, and state flags.
 */
struct ContainerSession {
    SessionId session_id;                           ///< Unique identifier for this session.
    SessionId user_id;                              ///< Identifier for the user associated with this session.
    std::string container_name;                     ///< The name of the LXC container.
    /**
     * \brief Handle to the `lxc_container` object, with a custom deleter.
     */
    std::unique_ptr<struct lxc_container, decltype(&lxc_container_put)> container{nullptr, &lxc_container_put};
    pid_t attach_pid{-1};                           ///< The process ID of the attached shell.
    int stdin_fd{-1};                               ///< File descriptor for container's standard input.
    int stdout_fd{-1};                              ///< File descriptor for container's standard output.
    int stderr_fd{-1};                              ///< File descriptor for container's standard error.
    int master_fd{-1};                              ///< PTY master file descriptor for terminal emulation.
    std::unique_ptr<char[]> stdout_buffer;          ///< Buffer for reading from stdout.
    std::unique_ptr<char[]> stderr_buffer;          ///< Buffer for reading from stderr.
    WebSocket* websocket{nullptr};                  ///< Pointer to the associated WebSocket connection.
    std::chrono::steady_clock::time_point last_activity; ///< Timestamp of the last user activity.
    std::atomic<bool> active{false};                ///< Flag indicating if the session is currently active.
    std::atomic<bool> stdout_reading{false};        ///< Flag indicating if a read operation is in progress on stdout.
    std::atomic<bool> stderr_reading{false};        ///< Flag indicating if a read operation is in progress on stderr.
    std::atomic<bool> cleanup_in_progress{false};   ///< Flag to prevent re-entrant cleanup calls.
    mutable std::mutex session_mutex;               ///< Mutex for thread-safe access to session data.

    /**
     * \brief Constructs a ContainerSession object.
     *
     * Initializes a new session with unique IDs and pre-allocates I/O buffers.
     *
     * \param id The unique session identifier.
     * \param user The user identifier.
     * \param container_name The name for the container.
     */
    ContainerSession(SessionId id, SessionId user, std::string_view container_name)
            : session_id{id},
              user_id{user},
              container_name{container_name},
              stdout_buffer{std::make_unique<char[]>(BUFFER_SIZE)},
              stderr_buffer{std::make_unique<char[]>(BUFFER_SIZE)},
              last_activity{std::chrono::steady_clock::now()} {
    }

    /**
     * \brief Destructor for ContainerSession.
     *
     * Automatically calls `cleanup()` to ensure all resources are released
     * when the object is destroyed.
     */
    ~ContainerSession() {
        cleanup();
    }

    /**
     * \brief Cleans up all resources associated with the session.
     *
     * This method handles the closing of file descriptors, sending termination
     * signals to the attached process, and resetting the container handle. It is
     * designed to be idempotent and thread-safe.
     */
    void cleanup() {
        std::lock_guard<std::mutex> lock(session_mutex);

        if (cleanup_in_progress.exchange(true)) {
            return;
        }

        active = false;
        stdout_reading = false;
        stderr_reading = false;

        if (stdin_fd != -1 && stdin_fd != master_fd) {
            if (close(stdin_fd) == -1) {
                spdlog::debug("Failed to close stdin_fd: {}", strerror(errno));
            }
            stdin_fd = -1;
        }

        if (stdout_fd != -1 && stdout_fd != master_fd) {
            if (close(stdout_fd) == -1) {
                spdlog::debug("Failed to close stdout_fd: {}", strerror(errno));
            }
            stdout_fd = -1;
        }

        if (stderr_fd != -1 && stderr_fd != master_fd) {
            if (close(stderr_fd) == -1) {
                spdlog::debug("Failed to close stderr_fd: {}", strerror(errno));
            }
            stderr_fd = -1;
        }

        if (master_fd != -1) {
            if (close(master_fd) == -1) {
                spdlog::debug("Failed to close master_fd: {}", strerror(errno));
            }
            master_fd = -1;
            stdin_fd = stdout_fd = stderr_fd = -1;  // These all reference master_fd
        }

        if (attach_pid > 0) {
            if (kill(attach_pid, 0) == 0) {
                kill(attach_pid, SIGTERM);
                std::this_thread::sleep_for(std::chrono::milliseconds(100));

                if (kill(attach_pid, 0) == 0) {
                    kill(attach_pid, SIGKILL);
                }
            }

            int status;
            if (waitpid(attach_pid, &status, WNOHANG) == -1 && errno != ECHILD) {
                spdlog::debug("waitpid failed for PID {}: {}", attach_pid, strerror(errno));
            }
            attach_pid = -1;
        }

        container.reset();
    }
};

/**
 * \class LxcManager
 * \brief A singleton class to manage all LXC container sessions.
 *
 * LxcManager orchestrates the creation, management, and destruction of container
 * sessions. It uses a dedicated thread and `io_uring` to perform non-blocking I/O,
 * ensuring high performance and responsiveness.
 *
 * This class follows the singleton pattern to ensure only one instance
 * of the manager exists, providing a central point of control for all container
 * operations.
 */
class LxcManager final {
private:
    std::unordered_map<SessionId, std::unique_ptr<ContainerSession>> sessions; ///< Map of session IDs to container sessions.
    std::unordered_map<WebSocket*, SessionId> ws_to_session;                   ///< Map of WebSocket pointers to session IDs for quick lookups.
    std::atomic<SessionId> next_session_id{1};                                 ///< Counter for generating unique session IDs.
    std::string container_prefix{"bash_hero_"};                                ///< Prefix for generated container names.
    struct io_uring ring;                                                      ///< The `io_uring` instance for asynchronous I/O.
    std::thread uring_thread;                                                  ///< The dedicated thread for the `io_uring` event loop.
    std::atomic<bool> running{false};                                          ///< Flag to control the `io_uring` thread loop.
    static constexpr int RING_SIZE = 256;                                      ///< The size of the `io_uring` queue.
    std::shared_mutex sessions_mutex;                                          ///< Mutex for thread-safe access to the sessions map.
    std::mutex uring_mutex;                                                    ///< Mutex for thread-safe access to the `io_uring` submission queue.

    /**
     * \brief Private constructor for the singleton pattern.
     *
     * Initializes the `io_uring` instance and starts the dedicated I/O thread.
     */
    LxcManager(): ring{} {
        initialize_io_uring();
        running = true;
        uring_thread = std::thread(&LxcManager::run_io_uring_loop, this);
        submit_timeout_operation();
    }

public:
    // Delete copy and move constructors/assignment operators to enforce singleton pattern.
    LxcManager(const LxcManager&) = delete;
    LxcManager& operator=(const LxcManager&) = delete;
    LxcManager(LxcManager&&) = delete;
    LxcManager& operator=(LxcManager&&) = delete;

    /**
     * \brief Provides a static access point to the singleton instance.
     *
     * \return A pointer to the single `LxcManager` instance.
     */
    static LxcManager *instance() {
        static LxcManager instance;
        return &instance;
    }

    /**
     * \brief Destructor for the LxcManager.
     *
     * Stops the `io_uring` thread, cleans up all active sessions, and releases
     * the `io_uring` resources.
     */
    ~LxcManager() {
        running = false;

        if (uring_thread.joinable()) {
            uring_thread.join();
        }

        {
            std::unique_lock<std::shared_mutex> lock(sessions_mutex);
            for (auto& [id, session] : sessions) {
                if (session) {
                    session->cleanup();
                }
            }
            sessions.clear();
            ws_to_session.clear();
        }

        io_uring_queue_exit(&ring);
        spdlog::info("LXC Manager stopped");
    }

    /**
     * \brief Stops and cleans up all active container sessions.
     */
    void stop_all_sessions() {
        for(auto &pair : sessions) {
            if (pair.second) {
                pair.second->cleanup();
            }
        }
    }

    /**
     * \brief Creates and initializes a new container session for a user.
     *
     * This method handles the entire process of provisioning a new container,
     * starting it, and attaching a shell process. It then submits the initial
     * asynchronous read operation to `io_uring`.
     *
     * \param ws A pointer to the WebSocket connection.
     * \param user_id The unique ID of the user.
     * \param config The container configuration settings.
     * \retval `true` if the session was created successfully.
     * \retval `false` Otherwise.
     */
    bool create_session(WebSocket* ws, SessionId user_id, const Config::Containers &config) {
        if (!ws) {
            spdlog::error("WebSocket is null");
            return false;
        }

        SessionId session_id = Uuid();
        auto container_name = fmt::format("{}{:#016x}", container_prefix, session_id);

        auto session = std::make_unique<ContainerSession>(session_id, user_id, std::move(container_name));
        session->websocket = ws;

        if (!initialize_container(session.get(), config)) {
            spdlog::error("Failed to initialize container for session {:#016x}", session_id);
            return false;
        }

        {
            std::unique_lock<std::shared_mutex> lock(sessions_mutex);
            ws_to_session[ws] = session_id;
            sessions[session_id] = std::move(session);
        }

        // Submit read operations
        {
            std::shared_lock<std::shared_mutex> lock(sessions_mutex);
            auto it = sessions.find(session_id);
            if (it != sessions.end() && it->second) {
                submit_read_operation(it->second.get(), UringOpType::READ_STDOUT);
            }
        }

        spdlog::info("Created session {:#016x} for user {:#016x}", session_id, user_id);
        return true;
    }

    /**
     * \brief Destroys and cleans up a container session associated with a WebSocket.
     *
     * This method is responsible for terminating the container and freeing all
     * associated resources.
     *
     * \param ws A pointer to the WebSocket connection of the session to destroy.
     */
    void destroy_session(WebSocket* ws) {
        if (!ws) return;

        std::unique_lock<std::shared_mutex> lock(sessions_mutex);

        auto it = ws_to_session.find(ws);
        if (it == ws_to_session.end()) {
            return;
        }

        SessionId session_id = it->second;
        ws_to_session.erase(it);

        if (auto session_it = sessions.find(session_id); session_it != sessions.end()) {
            if (session_it->second) {
                destroy_container(session_it->second.get());
                session_it->second->cleanup();
            }
            sessions.erase(session_it);
            spdlog::debug("Destroyed session {:#016x}", session_id);
        }
    }

    /**
     * \brief Writes data from the WebSocket client to the container's standard input.
     *
     * Submits a write operation to `io_uring` to send data to the container's
     * interactive shell. This operation is non-blocking.
     *
     * \param ws A pointer to the WebSocket connection.
     * \param data The string data to write to the container.
     * \retval `true` If the write operation was submitted successfully.
     * \retval `false` Otherwise.
     */
    bool write_to_session(WebSocket* ws, const std::string& data) {
        if (!ws || data.empty()) {
            spdlog::debug("WebSocket is null or data is empty");
            return false;
        }

        std::shared_lock<std::shared_mutex> lock(sessions_mutex);

        auto it = ws_to_session.find(ws);
        if (it == ws_to_session.end()) {
            return false;
        }

        auto session_it = sessions.find(it->second);
        if (session_it == sessions.end() || !session_it->second || !session_it->second->active) {
            return false;
        }

        ContainerSession* session = session_it->second.get();
        submit_write_operation(session, data);
        session->last_activity = std::chrono::steady_clock::now();

        return true;
    }

private:
    /**
     * \brief The function executed inside the container for attachment.
     *
     * This function is executed by `liblxc` inside the target container's
     * namespace. It sets up the environment variables and attempts to execute
     * an interactive shell (`bash` or `sh`) with several fallbacks.
     *
     * \param payload A void pointer to any data passed during attachment (not used).
     * \return This function should not return, but if it fails, it exits with an error code.
     */
    static int attach_function(void* payload) {
        // Set up proper terminal environment with more comprehensive settings
        setenv("TERM", "xterm-256color", 1);
        setenv("PS1", "\\u@\\h:\\w$ ", 1);
        setenv("HOME", "/root", 1);
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
        setenv("SHELL", "/bin/bash", 1);
        setenv("USER", "root", 1);
        setenv("LOGNAME", "root", 1);
        setenv("LC_ALL", "C.UTF-8", 1);
        setenv("LANG", "C.UTF-8", 1);

        // CRITICAL: Prevent bash from exiting
        setenv("BASH_ENV", "", 1);
        setenv("ENV", "", 1);

        // Change to home directory with error checking
        if (chdir("/root") != 0) {
            if (chdir("/") != 0) {
                spdlog::error("Failed to change to any directory");
            }
        }

        // Try multiple fallback options for shell execution
        // First try: Interactive login bash
        execl("/bin/bash", "bash", "--login", "-i", nullptr);

        // Second try: Interactive bash without login
        execl("/bin/bash", "bash", "-i", nullptr);

        // Third try: Regular bash
        execl("/bin/bash", "bash", nullptr);

        // Fourth try: Bourne shell interactive
        execl("/bin/sh", "sh", "-i", nullptr);

        // Last resort: Basic shell
        execl("/bin/sh", "sh", nullptr);

        // If all fails, exit with error
        _exit(127);
    }

    /**
     * \brief Submits a timeout operation to `io_uring`.
     *
     * This is a periodic, non-blocking operation that triggers a completion
     * event after a specified interval, which is used to perform tasks like
     * checking for idle sessions.
     */
    void submit_timeout_operation() {
        std::lock_guard<std::mutex> lock(uring_mutex);

        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) return;

        static struct __kernel_timespec ts{};
        ts.tv_sec = CLEANUP_INTERVAL_MS / 1000;
        ts.tv_nsec = (CLEANUP_INTERVAL_MS % 1000) * 1000000;

        auto user_data = std::make_unique<UringUserData>();
        user_data->op_type = UringOpType::TIMEOUT;
        user_data->session_id = 0;
        user_data->file_descriptor = 0;

        io_uring_prep_timeout(sqe, &ts, 0, 0);
        io_uring_sqe_set_data(sqe, user_data.release());
        io_uring_submit(&ring);
    }

    /**
     * \brief Checks if a container exists and creates it if necessary.
     *
     * Ensures that the required base container image is available, creating it
     * using the specified distribution, release, and architecture if it does not
     * already exist.
     *
     * \param session A pointer to the `ContainerSession` struct.
     * \param distrib The distribution name (e.g., "alpine").
     * \param release The release version (e.g., "3.22").
     * \param arch The architecture (e.g., "amd64").
     * \retvaj `true` If a valid container is ready.
     * \retval `false` Otherwise.
     */
    static bool create_container_if_needed(ContainerSession* session,
                                           std::string_view distrib,
                                           std::string_view release,
                                           std::string_view arch) {
        if (!session || !session->container) {
            return false;
        }

        // Check if container already exists
        if (session->container->is_defined(session->container.get())) {
            spdlog::debug("Container {} already exists", session->container_name);

            // Verify the existing container is not corrupted
            if (!session->container->load_config(session->container.get(), nullptr)) {
                spdlog::warn("Existing container {} has corrupted config, recreating", session->container_name);

                // Try to destroy the corrupted container
                if (session->container->is_running(session->container.get())) {
                    session->container->stop(session->container.get());
                }
                session->container->destroy(session->container.get());

                // Fall through to recreate
            } else {
                return true;
            }
        }

        spdlog::info("Creating new container {}", session->container_name);
        spdlog::debug("Attempting to create container with {}/{}/{}", distrib, release, arch);
        session->container->set_config_item(session->container.get(), "lxc.net.0.type", "none"); // Disable networking
        bool creation_result = session->container->createl(session->container.get(), "download", nullptr, nullptr, 0,
                                                           "-d", "alpine", "-r", "3.22", "-a", "amd64", nullptr);

        spdlog::info("Container creation result: {}", session->container->error_num);
        if (creation_result) {
            spdlog::info("Successfully created container {} with {}/{}/{}",
                         session->container_name, distrib, release, arch);

            std::this_thread::sleep_for(std::chrono::seconds(3));

            if (session->container->is_defined(session->container.get())) {
                return true;
            }
        }

        spdlog::error("Failed to create container {} with any available template", session->container_name);
        return false;
    }

    /**
     * \brief Initializes the `io_uring` instance.
     *
     * Sets up the submission and completion queues for asynchronous I/O.
     * Throws a `std::runtime_error` if initialization fails.
     */
    void initialize_io_uring() {
        if (auto result = io_uring_queue_init(RING_SIZE, &ring, 0); result < 0) {
            throw std::runtime_error("Failed to initialize io_uring: " + std::string(strerror(-result)));
        }

        if (!(ring.features & IORING_FEAT_FAST_POLL)) {
            spdlog::warn("IORING_FEAT_FAST_POLL is not supported");
        }

        spdlog::info("io_uring initialized with queue size {}", RING_SIZE);
    }

    /**
     * \brief Initializes a new container for a session.
     *
     * This is the high-level initialization function that orchestrates the
     * container creation, configuration, startup, and attachment process.
     *
     * \param session A pointer to the `ContainerSession` struct to initialize.
     * \param config The container configuration.
     * \retval `true` If the container was successfully initialized and attached.
     * \retval `false` Otherwise.
     */
    static bool initialize_container(ContainerSession* session, const Config::Containers &config) {
        if (!session) {
            spdlog::error("Container session is null");
            return false;
        }

        if (session->container_name.empty()) {
            spdlog::error("Container name is empty");
            return false;
        }

        // Create container handle with validation
        struct lxc_container* container = lxc_container_new(session->container_name.c_str(), nullptr);
        if (!container) {
            spdlog::error("Failed to create container handle for {}", session->container_name);
            return false;
        }

        session->container.reset(container);

        if (!create_container_if_needed(session, config.distribution, config.release, config.arch)) {
            spdlog::error("Failed to create container {}", session->container_name);
            session->container.reset();
            return false;
        }

        if (!configure_container_for_attachment(session)) {
            spdlog::error("Failed to configure container {} for attachment", session->container_name);
            session->container.reset();
            return false;
        }

        if (!start_container_safely(session)) {
            spdlog::error("Failed to start container {}", session->container_name);
            session->container.reset();
            return false;
        }

        if (!wait_for_container_ready(session)) {
            spdlog::error("Container {} never became ready for attachment", session->container_name);
            session->container.reset();
            return false;
        }

        if (!setup_pty_and_attach(session)) {
            spdlog::error("Failed to set up PTY and attach to container {}", session->container_name);
            session->container.reset();
            return false;
        }

        session->active = true;
        spdlog::info("Successfully initialized container session {:#016x} for {} with PTY",
                     session->session_id, session->container_name);
        return true;
    }

    /**
     * \brief Configures a container for proper attachment.
     *
     * Sets various LXC configuration items to prepare the container for
     * an interactive shell session, including environment variables and
     * resource limits.
     *
     * \param session A pointer to the `ContainerSession` struct.
     * \retval `true` If the configuration was successful.
     * \retval `false` Otherwise.
     */
    static bool configure_container_for_attachment(ContainerSession* session) {
        if (!session->container->may_control(session->container.get())) {
            spdlog::error("No permission to control container {}", session->container_name);
            return false;
        }

        if (!session->container->load_config(session->container.get(), nullptr)) {
            spdlog::error("Failed to load config for container {}", session->container_name);
            return false;
        }

        std::vector<std::pair<std::string, std::string>> config_items = {
                {"lxc.include", "/usr/share/lxc/config/ubuntu.common.conf"},
                {"lxc.environment", "TERM=xterm-256color"},
                {"lxc.environment", "HOME=/root"},
                {"lxc.environment", "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin"},
                {"lxc.environment", "SHELL=/bin/sh"},
                {"lxc.environment", "USER=root"},
                {"lxc.environment", "LOGNAME=root"},
                {"lxc.environment", "LC_ALL=C.UTF-8"},
                {"lxc.environment", "LANG=C.UTF-8"},

                // CRITICAL: Ensure proper init system (systemd for Ubuntu)
                {"lxc.init.cmd", "/sbin/init"},

                // Console configuration
                {"lxc.console.path", "/var/log/container-console.log"},
                {"lxc.tty.max", "4"},
                {"lxc.pty.max", "1024"},

                // Networking makes some issues with attachment, disable it
                // Note: 'none' does not means disabled, it means sharing
                // hosts network namespace.
                {"lxc.net.0.type", ""},

                // IMPORTANT: Capabilities needed for attachment
                // NOTE: DOES NOT WORK IN THIS WAY!
                // "lxc.cap.keep", "sys_admin"},
                //  {"lxc.cap.keep", "sys_ptrace"},

                // Mount necessary filesystems
                {"lxc.mount.auto", "proc:rw sys:rw cgroup:rw"},

                // Ensure container doesn't exit immediately
                {"lxc.signal.halt", "SIGRTMIN+3"},
                {"lxc.signal.reboot", "SIGRTMIN+4"},
                {"lxc.signal.stop", "SIGRTMIN+5"},

                // Resource limits to prevent issues
                {"lxc.cgroup2.memory.max", "512M"},
                {"lxc.cgroup2.cpu.max", "100000 100000"},  // 1 CPU

                // Destroy on stop
                {"lxc.ephemeral", "1"},
        };

        for (const auto& [key, value] : config_items) {
            if (!session->container->set_config_item(session->container.get(), key.c_str(), value.c_str())) {
                spdlog::warn("Failed to set config item {}={}", key, value);
            }
        }

        // Save configuration
        if (!session->container->save_config(session->container.get(), nullptr)) {
            spdlog::warn("Failed to save container config, continuing anyway");
        }

        return true;
    }

    /**
     * \brief Starts the container in a safe manner.
     *
     * Checks if the container is already running and starts it if it is not.
     * It includes a `close_all_fds` flag to prevent file descriptor leaks.
     *
     * \param session A pointer to the `ContainerSession` struct.
     * \retval `true` Of the container is running after this call.
     * \retval `false` Otherwise.
     */
    static bool start_container_safely(ContainerSession* session) {
        if (session->container->is_running(session->container.get())) {
            spdlog::info("Container {} is already running", session->container_name);
            return true;
        }

        spdlog::info("Starting container {}", session->container_name);

        // Start container with close_all_fds enabled to prevent fd leaks
        if (!session->container->start(session->container.get(), 1, nullptr)) {
            spdlog::error("Could not start container {}", session->container_name);

            if (auto state = session->container->state(session->container.get())) {
                spdlog::error("Container {} state: {}", session->container_name, state);
            }

            // Try to get more detailed error information
            auto error_string = session->container->error_string ? session->container->error_string : "No error details";
            spdlog::error("Container start error details: {}", error_string);

            return false;
        }

        return true;
    }

    /**
     * \brief Waits for the container's init system to be ready.
     *
     * This function performs a series of checks and polls to ensure the
     * container is not only running but also has a stable environment
     * ready to accept an interactive shell attachment.
     *
     * \param session A pointer to the `ContainerSession` struct.
     * \retval `true` If the container is ready for attachment within the timeout.
     * \retval `false` Otherwise.
     */
    static bool wait_for_container_ready(ContainerSession* session) {
        spdlog::debug("Waiting for container {} to be ready...", session->container_name);

        // Phase 1: Wait for container to report as running
        int retries = 0;
        const int max_basic_retries = 60; // 30 seconds
        while (retries < max_basic_retries && !session->container->is_running(session->container.get())) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            retries++;

            if (retries % 10 == 0) {
                spdlog::debug("Still waiting for container {} to start (attempt {}/{})",
                              session->container_name, retries, max_basic_retries);

                // Check container state
                if (auto state = session->container->state(session->container.get())) {
                    spdlog::debug("Container {} current state: {}", session->container_name, state);
                }
            }
        }

        if (!session->container->is_running(session->container.get())) {
            spdlog::error("Container {} failed to start within timeout", session->container_name);
            return false;
        }

        spdlog::debug("Container {} is running, waiting for init system...", session->container_name);

        // Phase 2: Wait for init system to be ready (critical for attachment)
        std::this_thread::sleep_for(std::chrono::seconds(5));

        // Phase 3: Verify essential processes are running in container
        const int max_init_retries = 40; // 20 seconds
        retries = 0;

        while (retries < max_init_retries) {
            // Try to run a simple command to test if the container is ready for attachment
            pid_t test_pid;
            lxc_attach_options_t test_options = LXC_ATTACH_OPTIONS_DEFAULT;
            test_options.attach_flags = LXC_ATTACH_CLEAR_ENV;

            // Simple test command that should always work
            int test_ret = session->container->attach(session->container.get(),
                                                      [](void*) -> int {
                                                          // Just exit immediately - we're testing if attachment works
                                                          _exit(0);
                                                      },
                                                      nullptr,
                                                      &test_options,
                                                      &test_pid);

            if (test_ret == 0 && test_pid > 0) {
                // Wait for test process to complete
                int status;
                waitpid(test_pid, &status, 0);

                if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
                    spdlog::debug("Container {} attachment test successful", session->container_name);
                    return true;
                }
            }

            retries++;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));

            if (retries % 8 == 0) {
                spdlog::debug("Container {} init system not ready yet (attempt {}/{})",
                              session->container_name, retries, max_init_retries);
            }
        }

        spdlog::error("Container {} init system never became ready for attachment", session->container_name);
        return false;
    }

    /**
     * \brief Sets up a pseudo-terminal (PTY) and attaches to the container.
     *
     * This is a critical step that creates a PTY, configures it for terminal
     * emulation, and then uses `lxc_attach` to run the shell within the
     * container, redirecting its I/O through the PTY.
     *
     * \param session A pointer to the `ContainerSession` struct.
     * \retval `true` If the PTY was set up and attachment was successful.
     * \retval `false` Otherwise.
     */
    static bool setup_pty_and_attach(ContainerSession* session) {
        int master_fd, slave_fd;
        if (openpty(&master_fd, &slave_fd, nullptr, nullptr, nullptr) == -1) {
            spdlog::error("Failed to create PTY for session {:#016x}: {}",
                          session->session_id, strerror(errno));
            return false;
        }

        int flags = fcntl(master_fd, F_GETFL);
        if (flags == -1 || fcntl(master_fd, F_SETFL, flags | O_NONBLOCK) == -1) {
            spdlog::error("Failed to set master PTY to non-blocking: {}", strerror(errno));
            close(master_fd);
            close(slave_fd);
            return false;
        }


        struct termios term_attrs {};
        if (tcgetattr(slave_fd, &term_attrs) == 0) {
            // Set up proper terminal behavior for interactive shell
            term_attrs.c_lflag |= (ICANON | ECHO | ECHOE | ECHOK | ECHONL);
            term_attrs.c_iflag |= (ICRNL | IXON);
            term_attrs.c_oflag |= (OPOST | ONLCR);

            // Control characters
            term_attrs.c_cc[VEOF] = 4;     // Ctrl-D
            term_attrs.c_cc[VEOL] = 0;
            term_attrs.c_cc[VERASE] = 127; // DEL
            term_attrs.c_cc[VINTR] = 3;    // Ctrl-C
            term_attrs.c_cc[VKILL] = 21;   // Ctrl-U
            term_attrs.c_cc[VQUIT] = 28;   // Ctrl-backslash (fixed comment)
            term_attrs.c_cc[VSTART] = 17;  // Ctrl-Q
            term_attrs.c_cc[VSTOP] = 19;   // Ctrl-S
            term_attrs.c_cc[VSUSP] = 26;   // Ctrl-Z

            if (tcsetattr(slave_fd, TCSANOW, &term_attrs) == -1) {
                spdlog::warn("Failed to set terminal attributes: {}", strerror(errno));
            }
        } else {
            spdlog::warn("Failed to get terminal attributes: {}", strerror(errno));
        }

        // Set up enhanced attach options
        lxc_attach_options_t attach_options = LXC_ATTACH_OPTIONS_DEFAULT;

        // CRITICAL: Use proper attach flags for interactive sessions
        attach_options.attach_flags = LXC_ATTACH_KEEP_ENV;
        attach_options.namespaces = -1;  // Attach to all namespaces
        attach_options.personality = -1; // Keep personality
        attach_options.stdin_fd = slave_fd;
        attach_options.stdout_fd = slave_fd;
        attach_options.stderr_fd = slave_fd;

        // Enhanced environment setup
        const char* env_vars[] = {
                "TERM=xterm-256color",
                "HOME=/root",
                "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
                "SHELL=/bin/bash",
                "USER=root",
                "LOGNAME=root",
                "LC_ALL=C.UTF-8",
                "LANG=C.UTF-8",
                "DEBIAN_FRONTEND=noninteractive",
                "HISTSIZE=1000",
                "HISTCONTROL=ignoredups",
                nullptr
        };
        attach_options.extra_env_vars = const_cast<char **>(env_vars);

        spdlog::debug("Attempting to attach to container {} with enhanced options", session->container_name);

        int attach_attempts = 0;
        const int max_attach_attempts = 5;

        while (attach_attempts < max_attach_attempts) {
            int ret = session->container->attach(session->container.get(),
                                                 attach_function,
                                                 nullptr,
                                                 &attach_options,
                                                 &session->attach_pid);

            if (ret == 0 && session->attach_pid > 0) {
                spdlog::debug("Successfully attached to container {} on attempt {} (PID: {})",
                              session->container_name, attach_attempts + 1, session->attach_pid);
                break;
            }

            spdlog::warn("Attachment attempt {} failed for container {} (return code: {}, PID: {})",
                         attach_attempts + 1, session->container_name, ret, session->attach_pid);

            attach_attempts++;
            if (attach_attempts < max_attach_attempts) {
                // Wait before retrying
                std::this_thread::sleep_for(std::chrono::seconds(2));

                // Reset attach_pid for next attempt
                session->attach_pid = -1;
            }
        }

        if (attach_attempts >= max_attach_attempts) {
            spdlog::error("Failed to attach to container {} after {} attempts",
                          session->container_name, max_attach_attempts);
            close(master_fd);
            close(slave_fd);
            return false;
        }

        close(slave_fd);

        session->master_fd = master_fd;
        session->stdin_fd = master_fd;   // Write to master
        session->stdout_fd = master_fd;  // Read from master
        session->stderr_fd = -1;         // Not used with PTY

        // IMPORTANT: Verify attachment and shell startup
        if (!verify_shell_startup(session)) {
            spdlog::error("Shell startup verification failed for container {}", session->container_name);
            return false;
        }

        return true;
    }

    /**
     * \brief Verifies that the attached shell process has started and is responsive.
     *
     * This function checks the status of the attached process and sends a test
     * command to the PTY to ensure a shell prompt or a specific response is
     * received, confirming that the shell is ready for user interaction.
     *
     * \param session A pointer to the `ContainerSession` struct.
     * \reval `true` If the shell appears to be running and responsive.
     * \reval `false` Otherwise.
     */
    static bool verify_shell_startup(ContainerSession* session) {
        spdlog::debug("Verifying shell startup for container {}", session->container_name);

        std::this_thread::sleep_for(std::chrono::milliseconds(1000));

        int status;
        pid_t wait_result = waitpid(session->attach_pid, &status, WNOHANG);
        if (wait_result > 0) {
            spdlog::error("Attached process {} exited immediately with status {}",
                          session->attach_pid, status);
            return false;
        } else if (wait_result == -1 && errno != ECHILD) {
            spdlog::error("Failed to check attached process status: {}", strerror(errno));
            return false;
        }

        if (kill(session->attach_pid, 0) == -1) {
            if (errno == ESRCH) {
                spdlog::error("Attached process {} died immediately after attachment", session->attach_pid);
                return false;
            } else {
                spdlog::error("Failed to verify attached process {}: {}",
                              session->attach_pid, strerror(errno));
                return false;
            }
        }

        spdlog::debug("Testing shell responsiveness...");
        const char* test_cmd = "echo 'SHELL_READY'\n";
        ssize_t written = write(session->master_fd, test_cmd, strlen(test_cmd));
        if (written == -1) {
            spdlog::error("Failed to write test command to shell: {}", strerror(errno));
            return false;
        }

        char test_buffer[512];
        int read_attempts = 0;
        const int max_read_attempts = 20;
        bool got_response = false;

        while (read_attempts < max_read_attempts && !got_response) {
            ssize_t bytes_read = read(session->master_fd, test_buffer, sizeof(test_buffer) - 1);

            if (bytes_read > 0) {
                test_buffer[bytes_read] = '\0';
                std::string response(test_buffer);

                spdlog::debug("Shell response (attempt {}): '{}'", read_attempts + 1, response);


                if (response.find("SHELL_READY") != std::string::npos ||
                    response.find("$") != std::string::npos ||
                    response.find("#") != std::string::npos) {
                    got_response = true;
                    spdlog::debug("Shell is responsive and ready");
                    break;
                }
            } else if (bytes_read == 0) {
                spdlog::error("Shell closed during responsiveness test");
                return false;
            }

            read_attempts++;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }

        if (!got_response) {
            spdlog::warn("Shell did not respond to test command, but process is alive - continuing");
        }

        const char* newline = "\n";
        write(session->master_fd, newline, 1);

        return true;
    }

    /**
     * \brief Submits a read operation for a session's I/O stream.
     *
     * Submits an asynchronous read request to `io_uring` to read data from
     * either the standard output or standard error of the container.
     *
     * \param session A pointer to the `ContainerSession` for the operation.
     * \param op_type The type of read operation (READ_STDOUT or READ_STDERR).
     */
    void submit_read_operation(ContainerSession* session, UringOpType op_type) {
        if (!session || !session->active) return;

        if (op_type != UringOpType::READ_STDOUT) {
            return;
        }

        int fd = session->stdout_fd;
        char* buffer = session->stdout_buffer.get();
        std::atomic<bool>* reading_flag = &session->stdout_reading;

        if (reading_flag->exchange(true)) {
            return; // Already reading
        }

        std::lock_guard<std::mutex> lock(uring_mutex);

        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) {
            spdlog::error("Failed to get SQE for read operation");
            *reading_flag = false;
            return;
        }

        auto user_data = std::make_unique<UringUserData>();
        user_data->op_type = op_type;
        user_data->session_id = session->session_id;
        user_data->file_descriptor = fd;
        user_data->buffer = buffer;
        user_data->buffer_size = BUFFER_SIZE;

        io_uring_prep_read(sqe, fd, buffer, BUFFER_SIZE, 0);
        io_uring_sqe_set_data(sqe, user_data.release());
        io_uring_submit(&ring);
    }

    /**
     * \brief Submits a write operation for a session's standard input.
     *
     * Submits an asynchronous write request to `io_uring` to send data to the
     * container's standard input.
     *
     * \param session A pointer to the `ContainerSession` for the operation.
     * \param data The data string to be written.
     */
    void submit_write_operation(ContainerSession* session, const std::string& data) {
        if (!session || !session->active || data.empty()) return;

        std::lock_guard<std::mutex> lock(uring_mutex);

        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) {
            spdlog::error("Failed to get SQE for write operation");
            return;
        }

        // Allocate buffer for write data
        char* write_buffer = new char[data.size()];
        memcpy(write_buffer, data.c_str(), data.size());

        auto user_data = std::make_unique<UringUserData>();
        user_data->op_type = UringOpType::WRITE_STDIN;
        user_data->session_id = session->session_id;
        user_data->file_descriptor = session->stdin_fd;
        user_data->buffer = write_buffer;
        user_data->buffer_size = data.size();

        io_uring_prep_write(sqe, session->stdin_fd, write_buffer, data.size(), 0);
        io_uring_sqe_set_data(sqe, user_data.release());
        io_uring_submit(&ring);
    }

    /**
     * \brief The main event loop for `io_uring`.
     *
     * This method runs in a dedicated thread, continuously polling the `io_uring`
     * completion queue for finished operations and processing them.
     */
    void run_io_uring_loop() {
        spdlog::debug("Starting io_uring event loop");

        while (running) {
            struct io_uring_cqe* cqe;
            int ret = io_uring_wait_cqe(&ring, &cqe);

            if (ret < 0) {
                if (running) {
                    if (ret == -EINTR) {
                        spdlog::debug("io_uring_wait_cqe interrupted by signal");
                    } else {
                        spdlog::error("io_uring_wait_cqe failed: {}", strerror(-ret));
                    }
                }
                continue;
            }

            if (cqe) {
                process_completion(cqe);
                io_uring_cqe_seen(&ring, cqe);
            }
        }

        spdlog::debug("io_uring event loop stopped");
    }

    /**
     * \brief Handles a completed `io_uring` operation.
     *
     * Dispatches the completion event to the appropriate handler function based
     * on the operation type.
     *
     * \param cqe A pointer to the `io_uring_cqe` completion queue entry.
     */
    void process_completion(struct io_uring_cqe* cqe) {
        auto* user_data = static_cast<UringUserData*>(io_uring_cqe_get_data(cqe));
        if (!user_data) {
            spdlog::warn("Received completion with null user data");
            return;
        }

        int result = cqe->res;

        switch (user_data->op_type) {
            case UringOpType::READ_STDOUT:
            case UringOpType::READ_STDERR:
                handle_read_completion(user_data, result);
                break;

            case UringOpType::WRITE_STDIN:
                handle_write_completion(user_data, result);
                break;

            case UringOpType::TIMEOUT:
                handle_timeout_completion();
                break;

            case UringOpType::CLEANUP:
                break;
        }

        delete user_data;
    }

    /**
     * \brief Handles a completed read operation.
     *
     * Processes the data read from the container and sends it to the
     * corresponding WebSocket client. It also resubmits a new read operation
     * to continue monitoring the stream.
     *
     * \param user_data A pointer to the `UringUserData` associated with the read.
     * \param res The result code of the read operation.
     */
    void handle_read_completion(UringUserData* user_data, int result) {
        std::shared_lock<std::shared_mutex> lock(sessions_mutex);

        auto session_it = sessions.find(user_data->session_id);
        if (session_it == sessions.end() || !session_it->second) {
            return;
        }

        ContainerSession* session = session_it->second.get();

        session->stdout_reading = false;

        if (result > 0) {
            if (session->websocket && session->active) {
                try {
                    session->websocket->send(std::string_view(user_data->buffer, result), uWS::OpCode::TEXT);
                    spdlog::debug("Sent {} bytes to WebSocket for session {:#016x}",
                                  result, user_data->session_id);
                } catch (const std::exception& e) {
                    spdlog::error("Failed to send data via WebSocket: {}", e.what());
                }
            }
            session->last_activity = std::chrono::steady_clock::now();

            submit_read_operation(session, user_data->op_type);

        } else if (result == 0) {
            spdlog::warn("Container shell {} (session {:#016x}) has closed",
                         session->container_name, user_data->session_id);

            if (session->attach_pid > 0 && kill(session->attach_pid, 0) == -1 && errno == ESRCH) {
                spdlog::info("Attached process {} has terminated", session->attach_pid);
            }

            session->active = false;
            if (session->websocket) {
                try {
                    session->websocket->send("Connection to container lost\r\n", uWS::OpCode::TEXT);
                    session->websocket->close();
                } catch (const std::exception& e) {
                    spdlog::error("Failed to close WebSocket: {}", e.what());
                }
            }
        } else {
            if (result == -EAGAIN || result == -EWOULDBLOCK) {
                if (session->active) {
                    submit_read_operation(session, user_data->op_type);
                }
            } else {
                spdlog::error("Read operation failed for session {:#016x}: {}",
                              user_data->session_id, strerror(-result));

                if (result != -EBADF && session->active) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    submit_read_operation(session, user_data->op_type);
                }
            }
        }
    }

    /**
     * \brief Handles a completed write operation.
     *
     * This method logs the success or failure of a write operation to stdin.
     *
     * \param user_data A pointer to the `UringUserData` associated with the write.
     * \param res The result code of the write operation.
     */
    static void handle_write_completion(UringUserData* user_data, int result) {
        if (user_data->buffer) {
            delete[] user_data->buffer;
            user_data->buffer = nullptr;
        }

        if (result < 0) {
            if (result == -EPIPE) {
                spdlog::debug("Write failed - broken pipe for session {:#016x} (shell likely closed)",
                              user_data->session_id);
            } else {
                spdlog::error("Write operation failed for session {:#016x}: {}",
                              user_data->session_id, strerror(-result));
            }
        } else {
            spdlog::debug("Successfully wrote {} bytes to session {:#016x}",
                          result, user_data->session_id);
        }
    }

    /**
     * \brief Handles a completed timeout operation.
     *
     * Triggers the idle session cleanup routine and then resubmits a new timeout
     * operation to continue the periodic check.
     */
    void handle_timeout_completion() {
        cleanup_expired_sessions();
        submit_timeout_operation();
    }

    /**
     * \brief Processes and sends a message to the WebSocket client.
     *
     * Formats the data and queues it for sending to the WebSocket.
     *
     * \param session A pointer to the `ContainerSession` to which the message belongs.
     * \param data The message content.
     * \param op_code The WebSocket operation code.
     */
    static void destroy_container(ContainerSession* session) {
        if (!session || !session->container) {
            return;
        }

        const std::string container_name = session->container_name;

        if (session->container->is_running(session->container.get())) {
            spdlog::debug("Stopping container {}", container_name);
            if (!session->container->stop(session->container.get())) {
                spdlog::warn("Failed to stop container {} gracefully, forcing shutdown", container_name);
                if (!session->container->shutdown(session->container.get(), 10)) {
                    spdlog::error("Failed to shutdown container {} within timeout", container_name);
                }
            }

            int retries = 0;
            const int max_retries = 20;
            while (retries < max_retries && session->container->is_running(session->container.get())) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                retries++;
            }
        }

        if (session->container->is_defined(session->container.get())) {
            spdlog::debug("Destroying container {}", container_name);
            if (!session->container->destroy(session->container.get())) {
                spdlog::error("Failed to destroy container {}", container_name);
            } else {
                spdlog::info("Successfully destroyed container {}", container_name);
            }
        }
    }

    /**
     * \brief Performs cleanup on idle and dead sessions.
     *
     * This routine iterates through all sessions, checking for those that have
     * been inactive for too long and terminating them.
     */
    void cleanup_expired_sessions() {
        auto now = std::chrono::steady_clock::now();
        auto timeout = std::chrono::seconds(300); // 5 minutes

        std::vector<SessionId> expired_sessions;

        {
            std::shared_lock<std::shared_mutex> read_lock(sessions_mutex);
            for (const auto& [id, session] : sessions) {
                if (session && now - session->last_activity > timeout) {
                    expired_sessions.push_back(id);
                }
            }
        }

        if (!expired_sessions.empty()) {
            std::unique_lock<std::shared_mutex> write_lock(sessions_mutex);

            for (SessionId id : expired_sessions) {
                auto it = sessions.find(id);
                if (it != sessions.end() && it->second) {
                    spdlog::info("Cleaning up expired session {:#016x}", id);

                    if (it->second->websocket) {
                        ws_to_session.erase(it->second->websocket);
                        try {
                            it->second->websocket->send(
                                    fmt::format("Session {:#016x} has expired", id), uWS::OpCode::TEXT);
                            it->second->websocket->close();
                        } catch (const std::exception& e) {
                            spdlog::error("Failed to send expiration message or close WebSocket: {}", e.what());
                        }
                    }

                    destroy_container(it->second.get());
                    it->second->cleanup();
                    sessions.erase(it);
                }
            }

            spdlog::info("Cleaned up {} expired sessions", expired_sessions.size());
            spdlog::info("Active sessions: {}", sessions.size());
        }
    }
};

} // namespace bash_hero