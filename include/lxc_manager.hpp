/**
 * \file lxc_manager.hpp
 * \brief Manages the lifecycle and I/O of Linux containers (LXC) using epoll for PTY I/O.
 *
 * This header defines the core components for a high-performance LXC manager,
 * including data structures for sessions, a singleton class to manage the
 * containers, and a dedicated thread for asynchronous I/O operations with epoll.
 * It integrates with liblxc to create and control container instances, providing
 * a robust and scalable solution for running isolated shell environments.
 *
 * \par Thread Safety:
 * The `LxcManager` is designed as a singleton, and its methods handle
 * thread-safety internally. Access to the `sessions` map is guarded by a
 * `std::shared_mutex`. Operations modifying the map (e.g., `create_session`,
 * `destroy_session`) require a unique lock, while read-only operations
 * (e.g., `get_session_output`) use a shared lock. Individual `ContainerSession`
 * objects are protected by their own internal `std::mutex`.
 */
#pragma once

#include "config.hpp"
#include "typedef.hpp"

#include <string>
#include <memory>
#include <vector>
#include <iostream>
#include <thread>
#include <chrono>
#include <unordered_map>
#include <atomic>
#include <future>
#include <queue>
#include <mutex>
#include <shared_mutex>
#include <expected>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <lxc/attach_options.h>
#include <lxc/lxccontainer.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>

#include "pty.h"
#include "fmt/core.h"
#include "fmt/format.h"
#include "spdlog/spdlog.h"

namespace bash_hero {

using namespace uWS;

/**
 * \brief Size of the I/O buffers for reading from and writing to containers.
 *
 * This constant defines the size in bytes of the buffers used for
 * asynchronous read/write operations with epoll.
 */
constexpr static size_t BUFFER_SIZE{1024 * 4};

/**
 * \brief Interval for cleanup and idle session checks.
 *
 * This constant specifies the timeout interval in milliseconds for the
 * epoll timeout operation, which is used to periodically check for
 * and clean up inactive container sessions.
 */
constexpr static size_t CLEANUP_INTERVAL_MS{60000};

/**
 * \struct ContainerSession
 * \brief Represents a single interactive container session.
 *
 * This struct encapsulates all the state and resources required for a single
 * user's session with a dedicated Linux container. It includes the container
 * handle, I/O file descriptors, buffers, and state flags.
 *
 * \note All members of this struct are protected by `session_mutex` and
 * should only be accessed after acquiring the lock, except for the atomic
 * flags and queues which have their own mutexes.
 */
struct ContainerSession {
    SessionId session_id;                                   ///< Unique identifier for this session.
    SessionId user_id;                                      ///< Identifier for the user associated with this session (typically from PerSocketData ID).
    std::string container_name;                             ///< The name of the LXC container.

    /**
     * \brief Handle to the `lxc_container` object, with a custom deleter.
     *
     * The `std::unique_ptr` automatically calls `lxc_container_put` upon
     * destruction, decrementing the reference count of the LXC handle.
     */
    std::unique_ptr<lxc_container, decltype(&lxc_container_put)> container{nullptr, &lxc_container_put};

    pid_t attach_pid{-1};                                   ///< The process ID of the attached shell.
    int stdin_fd{-1};                                       ///< File descriptor for container's standard input (PTY master).
    int stdout_fd{-1};                                      ///< File descriptor for container's standard output (PTY master).
    int master_fd{-1};                                      ///< PTY master file descriptor for terminal emulation.
    std::unique_ptr<char[]> read_buffer;                    ///< Buffer for reading from PTY.
    WebSocket* websocket{nullptr};                          ///< Pointer to the associated WebSocket.
    us_loop_t *uws_loop_ptr{nullptr};                       ///< Pointer to the uSockets loop this session's WebSocket belongs to.
    std::chrono::steady_clock::time_point last_activity;    ///< Timestamp of the last user activity.
    std::atomic<bool> active{false};                      ///< Flag indicating if the session is currently active.
    std::atomic<bool> cleanup_in_progress{false};         ///< Flag to prevent re-entrant cleanup calls.
    mutable std::mutex session_mutex;                       ///< Mutex for thread-safe access to session data.

    // Thread-safe queues for data transfer between WebSocket thread and I/O thread
    std::queue<std::string> stdin_input_q;                  ///< Buffer for input data from WebSocket to container.
    mutable std::mutex stdin_input_q_mutex;                 ///< Mutex for stdin_input_q.

    std::queue<std::string> websocket_output_buffer;        ///< Buffer for output data from container to WebSocket.
    mutable std::mutex output_buffer_mutex;                 ///< Mutex for websocket_output_buffer.

    /**
     * \brief Constructs a ContainerSession object.
     *
     * Initializes a new session with unique IDs and pre-allocates I/O buffers.
     *
     * \param id The unique session identifier.
     * \param user The user identifier (from PerSocketData ID).
     * \param container_name The name for the container.
     * \param ws_ptr The WebSocket pointer associated with this session.
     * \param loop_ptr The uSockets loop pointer associated with the WebSocket for this session.
     */
    ContainerSession(
        const SessionId id,
        const SessionId user,
        const std::string_view
        container_name,
        WebSocket* ws_ptr,
        us_loop_t* loop_ptr)
            : session_id{id},
              user_id{user},
              container_name{container_name},
              read_buffer{std::make_unique<char[]>(BUFFER_SIZE)},
              websocket{ws_ptr},
              uws_loop_ptr{loop_ptr},
              last_activity{std::chrono::steady_clock::now()} {}

    /**
     * \brief Destructor for ContainerSession.
     *
     * Automatically calls `cleanup()` to ensure all resources are released
     * when the object is destroyed.
     */
    virtual ~ContainerSession() {
        cleanup();
    }

    /**
     * \brief Cleans up all resources associated with the session.
     *
     * This method handles the closing of file descriptors, sending termination
     * signals to the attached process, and resetting the container handle. It is
     * designed to be idempotent and thread-safe.
     *
     * \note This method uses a `std::lock_guard` to ensure thread-safe
     * access to the session's resources.
     */
    void cleanup() {
        std::lock_guard lock(session_mutex);

        if (cleanup_in_progress.exchange(true)) {
            return;
        }

        active = false;

        // Close PTY master FD
        if (master_fd != -1) {
            if (close(master_fd) == -1) {
                spdlog::debug("Failed to close master_fd {}: {}", master_fd, strerror(errno));
            }
            master_fd = -1;
            // These FDs implicitly become invalid or are the same as master_fd
            stdin_fd = -1;
            stdout_fd = -1;
        }

        if (attach_pid > 0) {
            if (kill(attach_pid, 0) == 0) { // Check if process still exists
                spdlog::info("Sending SIGTERM to attached process {} for session {:#016x}", attach_pid, session_id);
                kill(attach_pid, SIGTERM);
                // Wait briefly for graceful exit
                int status;
                if (waitpid(attach_pid, &status, WNOHANG | WUNTRACED) == 0) {
                    // Process still alive after SIGTERM, wait a bit more then SIGKILL
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    if (kill(attach_pid, 0) == 0) {
                        spdlog::warn("Attached process {} for session {:#016x} did not terminate, sending SIGKILL", attach_pid, session_id);
                        kill(attach_pid, SIGKILL);
                    }
                }
            } else if (errno == ESRCH) {
                 spdlog::debug("Attached process {} for session {:#016x} already terminated.", attach_pid, session_id);
            } else {
                 spdlog::error("Error checking status of attached process {} for session {:#016x}: {}", attach_pid, session_id, strerror(errno));
            }

            // Final waitpid to reap zombie process
            int status;
            if (waitpid(attach_pid, &status, 0) == -1 && errno != ECHILD) {
                spdlog::warn("waitpid failed for PID {}: {}", attach_pid, strerror(errno));
            }
            attach_pid = -1;
        }

        // Release the lxc_container handle unique_ptr, which calls lxc_container_put
        container.reset();
        spdlog::info("ContainerSession {:#016x} cleanup finished.", session_id);
    }
};

/**
 * \struct epoll_context_data
 * \brief Context for the dedicated I/O thread using epoll.
 *
 * This struct holds the file descriptors and atomic flags necessary for
 * the `epoll` event loop to operate and communicate with other threads.
 */
struct epoll_context_data {
    int epoll_fd{-1};                            ///< epoll instance file descriptor
    int wakeup_fd_read{-1};                      ///< Read end of the eventfd
    int wakeup_fd_write{-1};                     ///< Write end of the eventfd
    std::atomic<bool> stop_thread{false};      ///< Atomic flag to signal thread to stop
    us_loop_t *uws_main_loop_ptr{nullptr};       ///< Pointer to the main uSockets loop for us_wakeup_loop calls
};

/**
 * \class LxcManager
 * \brief A singleton class to manage all LXC container sessions.
 *
 * LxcManager orchestrates the creation, management, and destruction of container
 * sessions. It uses a dedicated thread and `epoll` to perform non-blocking I/O,
 * ensuring high performance and responsiveness.
 *
 * \par Thread-Safety:
 * - The singleton `instance()` creation is thread-safe due to C++11 static
 * local variable initialization guarantees.
 * - The `sessions` map is protected by a `std::shared_mutex` for
 * concurrent read/write access.
 * - Individual `ContainerSession` objects are protected by their own
 * `std::mutex`.
 *
 * \par Usage Example:
 * \code{.cpp}
 * // Get the singleton instance
 * auto lxc_manager = LxcManager::instance();
 *
 * // Initialize the epoll thread with the uWS main loop
 * if (auto res = lxc_manager->init_epoll_thread(uws_loop_ptr); !res) {
 * spdlog::error("Failed to initialize LXC Manager: {}", res.error());
 * return -1;
 * }
 *
 * // Create a new session for a WebSocket
 * auto result = lxc_manager->create_session(ws, ws_data.id, config.containers, uws_loop_ptr);
 * if (result.has_value()) {
 * SessionId new_session_id = result.value();
 * spdlog::info("Created new session with ID: {:#016x}", new_session_id);
 * } else {
 * spdlog::error("Failed to create session: {}", result.error());
 * }
 * \endcode
 *
 * \par Lifetime Management:
 * The manager handles the full lifecycle of containers from creation to
 * destruction. It includes a periodic cleanup mechanism to identify and
 * terminate idle sessions.
 *
 * \note The `LxcManager` is a non-copyable, non-movable singleton.
 * \warning The `init_epoll_thread` must be called exactly once after the
 * uSockets loop is running, and before any sessions are created.
 */
class LxcManager final {
public: // Made public for Server to iterate sessions safely with mutex.
    std::unordered_map<SessionId, std::shared_ptr<ContainerSession>> sessions; ///< Map of session IDs to container sessions.
    mutable std::shared_mutex sessions_mutex;                                  ///< Mutex for thread-safe access to the sessions map.

private:
    std::unordered_map<WebSocket*, SessionId> ws_to_session;                   ///< Map of WebSocket pointers to session IDs for quick lookups.
    std::atomic<SessionId> next_session_id{1};                               ///< Counter for generating unique session IDs.
    std::string container_prefix{"bash_hero_"};                              ///< Prefix for generated container names.

    std::thread io_thread;                                                     ///< The dedicated thread for the `epoll` event loop.
    epoll_context_data epoll_ctx;                                              ///< Context data for the I/O thread.
    std::atomic<bool> initialized{false};                                    ///< Flag to track initialization status.

    /**
     * \brief Private constructor for the singleton pattern.
     *
     * Initializes the basic state but does not start the epoll thread.
     */
    LxcManager() {
        spdlog::info("LxcManager initialized.");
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
     * Stops the epoll thread, cleans up all active sessions, and releases
     * the epoll resources.
     */
    ~LxcManager() {
        spdlog::info("LXC Manager shutting down...");
        shutdown();
    }

    /**
     * \brief Initializes the I/O thread using epoll.
     *
     * Creates and starts a dedicated thread that runs the `epoll` event loop.
     * It also sets up a pipe for inter-thread communication to wake up the
     * `epoll` thread when new data is available for writing. This must be
     * called after the uWS loop is set up.
     *
     * \param loop_ptr Pointer to the uSockets main event loop.
     * \retval std::expected<void, std::string> indicating success or an error message if initialization fails.
     */
    std::expected<void, std::string> init_epoll_thread(us_loop_t* loop_ptr);

    /**
     * \brief Stops and cleans up all active container sessions.
     *
     * This function signals the `epoll` thread to stop and waits for it to join.
     * It then iterates through all active sessions and calls `destroy_container`
     * on each one for a graceful shutdown. This is primarily for a clean exit.
     */
    void shutdown();

    /**
     * \brief Creates and initializes a new container session for a user.
     *
     * This method handles the entire process of provisioning a new container,
     * starting it, and attaching a shell process. It then adds the PTY master FD
     * to the epoll interest list to monitor for I/O events.
     *
     * \param ws A pointer to the WebSocket connection.
     * \param ws_data_id The SessionId from PerSocketData, used for identification.
     * \param config The container configuration settings.
     * \param uws_loop_ptr The uSockets loop pointer associated with this WebSocket.
     * \retval std::expected<SessionId, std::string> containing session ID on success.
     * \retval std::expected<SessionId, std::string> with an error message if any step of the creation fails.
     *
     * \par State Transitions:
     * - A new `ContainerSession` object is created.
     * - The container is created, started, and a shell process is attached.
     * - The PTY master file descriptor is added to the epoll loop.
     * - The session is marked as `active`.
     */
    std::expected<SessionId, std::string> create_session(WebSocket* ws,
                                                        SessionId ws_data_id,
                                                        const cfg::Containers &config,
                                                        us_loop_t* uws_loop_ptr);

    /**
     * \brief Destroys and cleans up a container session associated with a WebSocket.
     *
     * This method is responsible for terminating the container and freeing all
     * associated resources. It removes the session from the manager's internal
     * maps and triggers the cleanup process.
     *
     * \param ws A pointer to the WebSocket connection of the session to destroy.
     * \note This method should be called when a client disconnects.
     */
    void destroy_session(const WebSocket * ws);

    /**
     * \brief Writes data from the WebSocket client to the container's standard input.
     *
     * Submits a write operation by queuing data and signaling the I/O thread.
     * This method is thread-safe and is typically called from a uWS event handler.
     *
     * \param ws A pointer to the WebSocket connection.
     * \param data The string data to write to the container.
     * \retval std::expected<void, std::string> indicating success.
     * \retval std::expected<void, std::string> with an error message if the session is not found.
     */
    std::expected<void, std::string> write_to_session(const WebSocket * ws, const std::string& data);

    /**
     * \brief Retrieves queued output from a session's output buffer.
     *
     * This function is called by the `Server`'s `process_lxc_output` method
     * to pull data from the `ContainerSession`'s buffer for transmission
     * over the WebSocket.
     *
     * \param sessionId The ID of the session to retrieve output from.
     * \param output_data Reference to a string where the dequeued data will be stored.
     * \retval true if data was successfully retrieved.
     * \retval false if the buffer was empty or the session was not found.
     *
     * \par Complexity:
     * O(1) time complexity to retrieve a single message.
     */
    bool get_session_output(SessionId sessionId, std::string& output_data) const;

    /**
     * \brief Checks if the LXC manager has been properly initialized.
     *
     * \retval true if the epoll thread has been initialized and is running.
     * \retval false otherwise.
     */
    bool is_initialized() const noexcept {
        return initialized.load();
    }

private:

    /**
     * \brief The main event loop for the dedicated I/O thread.
     *
     * This function contains the `epoll_wait` loop that listens for I/O
     * events on the PTY master file descriptors of all active sessions.
     * It handles reads from the PTY and writes to the PTY from the input queue.
     * The loop also periodically checks for expired sessions.
     */
    void run_epoll_loop();

    /**
     * \brief The callback function executed inside the container for attachment.
     *
     * This static function is passed to `lxc_attach_run_wait()` and is
     * responsible for setting up the child process environment (e.g.,
     * terminal emulation) and executing the target command, typically a shell.
     *
     * \param payload A pointer to the `ContainerSession` object.
     * \retval 0 on successful execution of the shell.
     */
    static int attach_function(void* payload);

    /**
     * \brief Stops and destroys an LXC container instance.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> destroy_container(ContainerSession* session);

    /**
     * \brief Creates an LXC container if it doesn't already exist.
     *
     * This helper function is responsible for calling `lxc_container_create()`
     * with the specified template and configuration.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \param[in] distrib The name of the container's distribution.
     * \param[in] release The release version of the distribution.
     * \param[in] arch The container's architecture.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> create_container_if_needed(ContainerSession* session,
                                                                      std::string_view distrib,
                                                                      std::string_view release,
                                                                      std::string_view arch);

    /**
     * \brief Initializes the container with custom configuration.
     *
     * This function applies resource limits and other configurations to the
     * container before it is started.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \param[in] config The container configuration settings.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> initialize_container(ContainerSession* session, const cfg::Containers &config);

    /**
     * \brief Configures the container's attach options for PTY communication.
     *
     * Sets up the `lxc_attach_options_t` struct to use a PTY for I/O
     * redirection.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> configure_container_for_attachment(ContainerSession* session);

    /**
     * \brief Starts the LXC container in a new process.
     *
     * This function calls `lxc_container_start()` and performs basic error checking.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> start_container_safely(ContainerSession* session);

    /**
     * \brief Waits for the container to enter the "running" state.
     *
     * Polls the container's state until it is reported as running, with a timeout.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> wait_for_container_ready(ContainerSession* session);

    /**
     * \brief Sets up a PTY and attaches a shell process to the container.
     *
     * This is a critical step that creates the pseudo-terminal, sets up the
     * file descriptors, and uses `lxc_attach()` to run a shell inside the
     * container, redirecting its I/O to the PTY.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> setup_pty_and_attach(ContainerSession* session);

    /**
     * \brief Verifies that the shell has started successfully.
     *
     * Performs a basic check to ensure that the PTY is ready for I/O
     * after attachment.
     *
     * \param[in] session A raw pointer to the `ContainerSession` object.
     * \retval std::expected<void, std::string> on success or an error message.
     */
    static std::expected<void, std::string> verify_shell_startup(ContainerSession* session);

    /**
     * \brief Scans for and cleans up expired container sessions.
     *
     * This method is called periodically by the `run_epoll_loop` to check
     * for sessions that have been inactive for too long and terminates them.
     */
    void cleanup_expired_sessions();

    /**
     * \brief Safely closes a file descriptor and sets it to -1.
     *
     * This is a utility function to prevent double-closing of file descriptors.
     *
     * \param fd Reference to the file descriptor to close.
     */
    static void safe_close_fd(int& fd);

    /**
     * \brief Sets a file descriptor to non-blocking mode.
     *
     * \param fd The file descriptor to modify.
     * \retval std::expected<void, std::string> on success or an error message if the `fcntl` call fails.
     */
    static std::expected<void, std::string> set_non_blocking(int fd);
};

} // namespace bash_hero