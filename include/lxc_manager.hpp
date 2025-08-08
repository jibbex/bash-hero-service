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

#include <lxc/attach_options.h>
#include <lxc/lxccontainer.h>

#include <fmt/format.h>

#include "spdlog/spdlog.h"

namespace bash_hero {

constexpr static size_t BUFFER_SIZE { 1024 * 4 }; ///< Default buffer size for reading output from containers.
constexpr static size_t CLEANUP_INTERVAL_MS { 60000 }; ///< Interval for cleaning up inactive sessions in milliseconds.

/**
 * \enum UringOpType
 * \brief Represents the type of operation being performed in io_uring.
 *
 * This enumeration is used to identify the type of asynchronous I/O operation
 * being performed, which helps in handling the completion of operations appropriately.
 */
enum class UringOpType {
    READ_STDOUT,  ///< Reading from the standard output of a container.
    READ_STDERR,  ///< Reading from the standard error of a container.
    WRITE_STDIN,  ///< Writing to the standard input of a container.
    TIMEOUT,      ///< Timeout happened
    CLEANUP       ///< Cleanup operation for session management.
};

/**
 * \struct UringUserData
 * \brief User data structure for io_uring operations.
 *
 * This structure contains information that is passed along with io_uring operations
 * and retrieved when the operations complete. It helps in identifying the context
 * and handling the results of asynchronous I/O operations.
 */
struct UringUserData {
    UringOpType op_type;   	///< Type of the operation being performed.
    SessionId session_id;  	///< Unique identifier for the session associated with this operation.
    char* buffer;        	///< Pointer to the buffer used for I/O operations.
    size_t buffer_size;    	///< Size of the buffer used for I/O operations.
    int file_descriptor;   	///< File descriptor associated with the operation.
};

/**
 * \struct ContainerSession
 * \brief Represents a session for managing an LXC container.
 *
 * This struct encapsulates all necessary information and resources for managing
 * a session associated with an LXC container, including file descriptors for I/O,
 * WebSocket connections, and session metadata.
 */
struct ContainerSession {
    SessionId session_id; ///< Unique identifier for the session.
    SessionId user_id; ///< Identifier for the user associated with the session.
    std::string container_name; ///< Name of the LXC container associated with the session.

    std::unique_ptr<struct lxc_container, decltype(&lxc_container_put)> container{nullptr, &lxc_container_put}; ///< Pointer to the LXC container instance with custom deleter.
    pid_t attach_pid{-1}; ///< PID of the process attached to the container, -1 if not attached.

    int stdin_fd{-1};  ///< File descriptor for standard input of the container.
    int stdout_fd{-1}; ///< File descriptor for standard output of the container.
    int stderr_fd{-1}; ///< File descriptor for standard error of the container.

    std::unique_ptr<char[]> stdout_buffer; ///< Buffer for capturing standard output.
    std::unique_ptr<char[]> stderr_buffer; ///< Buffer for capturing standard error.

    WebSocket* websocket{nullptr}; ///< Pointer to the WebSocket associated with the session.

    std::chrono::steady_clock::time_point last_activity; ///< Timestamp of the last activity in the session.

    bool active{false}; ///< Flag indicating whether the session is active.
    bool stdout_reading{false}; ///< Flag indicating whether standard output is being read.
    bool stderr_reading{false}; ///< Flag indicating whether standard error is being read.

    /**
    * \brief Constructs a ContainerSession with specified parameters.
    *
    * This constructor initializes a ContainerSession with the provided session ID,
    * user identifier, and container name. It also allocates buffers for capturing
    * standard output and standard error from the container.
    *
    * \param id The unique identifier for the session.
    * \param user The identifier for the user associated with the session.
    * \param container_name The name of the LXC container to be associated with the session.
    *
    * \throws std::runtime_error if the session cannot be initialized properly.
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
     * The destructor ensures that all resources associated with the session
     * are properly cleaned up, including file descriptors and the container instance.
     */
    ~ContainerSession() {
        cleanup();
    }

    /**
     * \brief Cleans up resources associated with the session.
     *
     * This method closes file descriptors, terminates the attached process,
     * and releases the container. It should be called when the session is
     * no longer needed to prevent resource leaks.
     */
    void cleanup() {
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


        container.reset();
    }
};

/**
 * \class LxcManager
 * \brief Manages LXC containers and their associated sessions using io_uring for asynchronous I/O.
 *
 * The LxcManager class provides functionality for creating, managing, and destroying
 * container sessions. It uses io_uring for efficient asynchronous I/O operations and
 * integrates with WebSocket connections for real-time communication with clients.
 *
 * Key features:
 * - Session lifecycle management (creation, monitoring, cleanup)
 * - Asynchronous I/O using io_uring for container stdin/stdout/stderr
 * - WebSocket integration for real-time communication
 * - Automatic cleanup of inactive sessions
 * - Thread-safe operations with proper synchronization
 */
class LxcManager final {
private:
     /**
      * \brief Map of session IDs to their corresponding ContainerSession instances.
      */
     std::unordered_map<SessionId, std::unique_ptr<ContainerSession>> sessions;

     /**
      * \brief Map of WebSocket connections to their associated session IDs.
      */
     std::unordered_map<WebSocket*, SessionId> ws_to_session;

     /**
      * \brief Counter for generating unique session IDs.
      */
     std::atomic<SessionId> next_session_id{1};

     /**
      * \brief Prefix used for container naming.
      */
     std::string container_prefix{"bash_hero_"};

     /**
      * \brief io_uring instance for asynchronous I/O operations.
      */
     struct io_uring ring;

     /**
      * \brief Thread for running the io_uring event loop.
      */
     std::thread uring_thread;

     /**
      * \brief Flag to control the io_uring event loop.
      */
     std::atomic<bool> running{false};

     /**
      * \brief Ring size for io_uring queue.
      */
     static constexpr int RING_SIZE = 256;

    /**
     * \brief Pool of user data objects for io_uring operations.
     */
    std::vector<std::unique_ptr<UringUserData>> user_data_pool;

    /**
     * \brief Mutex for synchronizing access to the user data pool.
     */
    std::mutex user_data_mutex;


    /**
     * \brief Private constructor for LxcManager (singleton pattern).
     *
     * Initializes the io_uring queue and starts the I/O processing thread.
     * Throws an exception if io_uring fails to initialize.
     */
    LxcManager(): ring{} {
        initialize_io_uring();
        running = true;
        uring_thread = std::thread(&LxcManager::run_io_uring_loop, this);
    }


public:
    LxcManager (const LxcManager&) = delete; ///< Deleted copy constructor to prevent copying.
    LxcManager& operator=(const LxcManager&) = delete; ///< Deleted copy assignment operator to prevent copying.
    LxcManager(LxcManager&&) = delete; ///< Deleted move constructor to prevent moving.
    LxcManager& operator=(LxcManager&&) = delete; ///< Deleted move assignment operator to prevent moving.

    /**
     * \brief Singleton instance accessor for LxcManager.
     *
     * This static method provides access to the singleton instance of LxcManager.
     * It ensures that only one instance of LxcManager exists throughout the application.
     *
     * \return Pointer to the singleton instance of LxcManager.
     */
    static LxcManager *instance() {
        static LxcManager instance;
        return &instance;
    }

     /**
      * \brief Destructor for LxcManager.
      *
      * Stops the io_uring event loop, cleans up all active sessions, and releases
      * all allocated resources. This ensures a clean shutdown of the manager.
      */
     ~LxcManager() {
         running = false;

         if (uring_thread.joinable()) {
             uring_thread.join();
         }


         for (auto& [id, session] : sessions) {
             session->cleanup();
         }
         sessions.clear();

         io_uring_queue_exit(&ring);
         spdlog::info("LXC Manager stopped");
     }

    /**
    * \brief Creates a new container session for the specified WebSocket and user.
    *
    * This method creates and initializes a new ContainerSession associated with
    * the provided WebSocket connection and user identifier. It sets up the
    * necessary container, file descriptors, and starts asynchronous I/O operations
    * for reading from the container's stdout and stderr.
    *
    * \param ws Pointer to the WebSocket connection to associate with the session.
    * \param user_id Identifier for the user requesting the session.
    *
    * \retval true if the session was successfully created, false otherwise.
    */
    bool create_session(WebSocket* ws, SessionId user_id) {
        SessionId session_id = Uuid();
        auto container_name = fmt::format("{}{:#016x}", container_prefix, session_id);
        auto session = std::make_unique<ContainerSession>(session_id, user_id, std::move(container_name));

        session->websocket = ws;


        if (!initialize_container(session.get())) {
            spdlog::error("Failed to initialize container for session {:#016x}", session_id);
            return false;
        }

        ws_to_session[ws] = session_id;
        sessions[session_id] = std::move(session);

        submit_read_operation(sessions[session_id].get(), UringOpType::READ_STDOUT);
        submit_read_operation(sessions[session_id].get(), UringOpType::READ_STDERR);

        spdlog::info("Created session {:#016x} for user {:#016x}", session_id, user_id);
        return true;
    }

    /**
     * \brief Destroys the container session associated with the specified WebSocket.
     *
     * This method cleans up and removes the container session associated with the
     * provided WebSocket connection. It ensures that all resources are properly
     * released and the session is removed from the manager's tracking structures.
     *
     * \param ws Pointer to the WebSocket connection whose session is to be destroyed.
     */
    void destroy_session(WebSocket* ws) {
        auto it = ws_to_session.find(ws);
        if (it == ws_to_session.end()) {
            return;
        }

        SessionId session_id = it->second;
        ws_to_session.erase(it);

        if (auto session_it = sessions.find(session_id); session_it != sessions.end()) {
            session_it->second->cleanup();
            sessions.erase(session_it);
            spdlog::debug("Destroyed session {:#016x}", session_id);
        }
    }

    /**
     * \brief Writes data to the container session associated with the specified WebSocket.
     *
     * This method submits an asynchronous write operation to send the provided data
     * to the standard input of the container associated with the WebSocket connection.
     * It also updates the session's last activity timestamp.
     *
     * \param ws Pointer to the WebSocket connection whose associated session will receive the data.
     * \param data The data to be written to the container's standard input.
     *
     * \retval true if the write operation was successfully submitted, false otherwise.
     */
    bool write_to_session(WebSocket* ws, const std::string& data) {
        auto it = ws_to_session.find(ws);
        if (it == ws_to_session.end()) {
            return false;
        }

        auto session_it = sessions.find(it->second);
        if (session_it == sessions.end() || !session_it->second->active) {
            return false;
        }

        ContainerSession* session = session_it->second.get();

        submit_write_operation(session, data);
        session->last_activity = std::chrono::steady_clock::now();

        return true;
    }

private:

    /**
    * \brief Attaches to the LXC container and starts a bash shell.
    *
    * This function sets up the environment variables for the bash shell,
    * such as TERM, PS1, HOME, and PATH. It then executes the bash shell in
    * interactive mode. If the execution fails, it exits with an error code.
    *
    * \param payload Pointer to the payload data (not used in this context).
    *
    * \retval 0 on success, exits with an error code on failure.
    */
    static int attach_function(void* payload) {
        setenv("TERM", "xterm-256color", 1);
        setenv("PS1", "\\u@\\h:\\w$ ", 1);
        setenv("HOME", "/root", 1);
        setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);

        execl("/bin/bash", "bash", "-i", nullptr);
        exit(1);
    }

    /**
     * \brief Submits a timeout operation to the io_uring instance.
     *
     * This function prepares and submits a timeout Submission Queue Entry (SQE)
     * to the `io_uring` instance. This timeout is used to periodically trigger
     * the cleanup of expired sessions.
     */
    void submit_timeout_operation() {
        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) return;

        struct __kernel_timespec ts {};
        ts.tv_sec = CLEANUP_INTERVAL_MS / 1000;
        ts.tv_nsec = (CLEANUP_INTERVAL_MS % 1000) * 1000000;

        UringUserData* user_data = allocate_user_data(UringOpType::TIMEOUT, 0, 0);

        io_uring_prep_timeout(sqe, &ts, 0, 0);
        io_uring_sqe_set_data(sqe, user_data);
    }

    /**
     * \brief Initializes the io_uring instance.
     *
     * This function sets up the `io_uring` queue with a specified size. It checks
     * for `IORING_FEAT_FAST_POLL` support and logs relevant information or errors.
     * This is typically called during the construction of the `LxcManager`.
     *
     * \throws std::runtime_error if `io_uring` initialization fails.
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
     * \brief Allocates and stores a new UringUserData instance.
     *
     * This function creates a new `UringUserData` object, initializes it with the provided operation type,
     * session ID, and file descriptor, and stores it in an internal pool to ensure its lifetime is extended.
     * A raw pointer to the stored object is returned for later use in io_uring operations.
     *
     * Thread safety is ensured via a mutex to protect concurrent access to the pool.
     *
     * \param op_type The type of io_uring operation this user data represents.
     * \param session_id The ID of the session associated with this operation.
     * \param fd The file descriptor associated with the operation (if applicable).
     * \retval UringUserData* A raw pointer to the allocated and stored UringUserData object.
     */
    UringUserData* allocate_user_data(UringOpType op_type, SessionId session_id, int fd) {
        std::lock_guard<std::mutex> lock(user_data_mutex);

        auto user_data = std::make_unique<UringUserData>();
        user_data->op_type = op_type;
        user_data->session_id = session_id;
        user_data->file_descriptor = fd; // Corrected member name
        user_data->buffer = nullptr;
        user_data->buffer_size = 0;

        auto ptr = user_data.get();
        user_data_pool.push_back(std::move(user_data));
        return user_data_pool.back().get();
    }


    /**
     * \brief Initializes an LXC container for the given session.
     *
     * \param session Pointer to the ContainerSession to initialize.
     * \return true if initialization was successful, false otherwise.
     */
    static bool initialize_container(ContainerSession* session) {
        session->container.reset(lxc_container_new(session->container_name.c_str(), nullptr));
        if (!session->container) {
            spdlog::error("Failed to create container handle for {}", session->container_name);
            session->container_name = ""; // Clear the name to avoid confusion
            return false;
        }

        if (!session->container->is_running(session->container.get())) {
            spdlog::error("Container {} is not running", session->container_name);
            return false;
        }

        int stdin_pipe[2], stdout_pipe[2], stderr_pipe[2];
        if (pipe(stdin_pipe) == -1 || pipe(stdout_pipe) == -1 || pipe(stderr_pipe) == -1) {
            spdlog::error("Failed to create pipes for container session {:#016x}", session->session_id);
            return false;
        }

        lxc_attach_options_t attach_options = LXC_ATTACH_OPTIONS_DEFAULT;
        attach_options.attach_flags = 0;
        attach_options.stdin_fd = stdin_pipe[0];
        attach_options.stdout_fd = stdout_pipe[1];
        attach_options.stderr_fd = stderr_pipe[1];

        const char* env_vars[] = {
            "TERM=xterm-256color",
            "PS1=\\u@\\h:\\w$ ",
            "HOME=/root",
            "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
            nullptr
        };
        attach_options.extra_env_vars = const_cast<char **>(env_vars);

        int ret = session->container->attach(session->container.get(),
                                           attach_function,
                                           nullptr,
                                           &attach_options,
                                           &session->attach_pid);

        if (ret != 0) {
            spdlog::error("Failed to attach to container {}", session->container_name);
            close(stdin_pipe[0]); close(stdin_pipe[1]);
            close(stdout_pipe[0]); close(stdout_pipe[1]);
            close(stderr_pipe[0]); close(stderr_pipe[1]);
            return false;
        }

        close(stdin_pipe[0]);
        close(stdout_pipe[1]);
        close(stderr_pipe[1]);

        session->stdin_fd = stdin_pipe[1];
        session->stdout_fd = stdout_pipe[0];
        session->stderr_fd = stderr_pipe[0];

        fcntl(session->stdin_fd, F_SETFL, O_NONBLOCK);
        fcntl(session->stdout_fd, F_SETFL, O_NONBLOCK);
        fcntl(session->stderr_fd, F_SETFL, O_NONBLOCK);

        session->active = true;
        return true;
    }

    /**
     * \brief Submits a read operation to the io_uring queue.
     *
     * \param session Pointer to the ContainerSession.
     * \param op_type Type of read operation (stdout or stderr).
     */
    void submit_read_operation(ContainerSession* session, UringOpType op_type) {
        if (!session->active) return;

        int fd;
        char* buffer;
        bool* reading_flag;

        if (op_type == UringOpType::READ_STDOUT) {
            fd = session->stdout_fd;
            buffer = session->stdout_buffer.get();
            reading_flag = &session->stdout_reading;
        } else if (op_type == UringOpType::READ_STDERR) {
            fd = session->stderr_fd;
            buffer = session->stderr_buffer.get();
            reading_flag = &session->stderr_reading;
        } else {
            return;
        }

        if (*reading_flag) return; // Already reading

        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) {
            spdlog::error("Failed to get SQE for read operation");
            return;
        }

        UringUserData* user_data = allocate_user_data(op_type, session->session_id, fd);
        user_data->buffer = buffer;
        user_data->buffer_size = BUFFER_SIZE;

        io_uring_prep_read(sqe, fd, buffer, BUFFER_SIZE, 0);
        io_uring_sqe_set_data(sqe, user_data);

        *reading_flag = true;
    }

    /**
     * \brief Submits a write operation to the io_uring queue.
     *
     * \param session Pointer to the ContainerSession.
     * \param data The data to write.
     */
    void submit_write_operation(ContainerSession* session, const std::string& data) {
        if (!session->active) return;

        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) {
            spdlog::error("Failed to get SQE for write operation");
            return;
        }

        // Allocate buffer for write data (will be freed after completion)
        char* write_buffer = new char[data.size()];
        memcpy(write_buffer, data.c_str(), data.size());

        UringUserData* user_data = allocate_user_data(UringOpType::WRITE_STDIN, session->session_id, session->stdin_fd);
        user_data->buffer = write_buffer;
        user_data->buffer_size = data.size();

        io_uring_prep_write(sqe, session->stdin_fd, write_buffer, data.size(), 0);
        io_uring_sqe_set_data(sqe, user_data);
    }

    /**
     * \brief Main loop for processing io_uring events.
     */
    void run_io_uring_loop() {
        while (running) {
            struct io_uring_cqe* cqe;
            int ret = io_uring_wait_cqe(&ring, &cqe);

            if (ret < 0) {
                if (running) {
                    spdlog::error("io_uring_wait_cqe failed: {}", strerror(-ret));
                }
                continue;
            }

            // Process the completion event
            process_completion(cqe);
            io_uring_cqe_seen(&ring, cqe);
        }
    }

    /**
     * \brief Processes a completion event from io_uring.
     *
     * \param cqe Pointer to the completion queue entry.
     */
    void process_completion(struct io_uring_cqe* cqe) {
        auto* user_data = static_cast<UringUserData*>(io_uring_cqe_get_data(cqe));
        if (!user_data) return;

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
    }

    /**
     * \brief Handles the completion of a read operation.
     *
     * This function processes the result of a completed read operation from
     * either standard output or standard error of a container. It sends the
     * read data to the associated WebSocket, updates the session's last activity
     * timestamp, and re-submits another read operation if necessary. It also
     * handles EOF conditions (container dying) and read errors.
     *
     * \param user_data Pointer to the `UringUserData` associated with the read operation.
     * \param result The result of the read operation (number of bytes read or an error code).
     */
    void handle_read_completion(UringUserData* user_data, int result) {
        auto session_it = sessions.find(user_data->session_id);
        if (session_it == sessions.end()) return;

        ContainerSession* session = session_it->second.get();

        // Reset reading flag
        if (user_data->op_type == UringOpType::READ_STDOUT) {
            session->stdout_reading = false;
        } else {
            session->stderr_reading = false;
        }

        if (result > 0) {
            // Successfully read data
            if (session->websocket && session->active) {
                session->websocket->send(std::string_view(user_data->buffer, result), uWS::OpCode::TEXT);
            }
            session->last_activity = std::chrono::steady_clock::now();

            // Submit next read operation
            submit_read_operation(session, user_data->op_type);

        } else if (result == 0) {
            // EOF - container died
            spdlog::info("Container {} (session {:#016x}) has closed its output",
                session->container_name, user_data->session_id);
            session->active = false;
            if (session->websocket) {
                session->websocket->close();
            }
        } else {
            // Error
            if (result != -EAGAIN && result != -EWOULDBLOCK) {
                spdlog::error("Read operation failed for session {:#016x}: {}",
                    user_data->session_id, strerror(-result));
            }

            // Retry read operation after a short delay
            submit_read_operation(session, user_data->op_type);
        }
    }

    /**
     * \brief Handles the completion of a write operation.
     *
     * This function processes the result of a completed write operation to
     * the standard input of a container. It frees the dynamically allocated
     * buffer used for the write data and logs any errors encountered.
     *
     * \param user_data Pointer to the `UringUserData` associated with the write operation.
     * \param result The result of the write operation (number of bytes written or an error code).
     */
    static void handle_write_completion(UringUserData* user_data, int result) {
        // Free the write buffer
        if (user_data->buffer) {
            delete[] user_data->buffer;
            user_data->buffer = nullptr;
        }

        if (result < 0) {
            spdlog::error("Write operation failed for session {}: {}",
                user_data->session_id, strerror(-result));
        }
    }

    /**
     * \brief Handles the completion of a timeout operation.
     *
     * This function is called when a timeout operation completes. It triggers
     * the `cleanup_expired_sessions` function to remove inactive sessions and
     * then re-submits another timeout operation to continue periodic cleanup.
     */
    void handle_timeout_completion() {
        cleanup_expired_sessions();

        // Submit next timeout
        submit_timeout_operation();
    }

    /**
     * \brief Cleans up expired container sessions.
     *
     * This function iterates through all active container sessions and identifies
     * those that have exceeded a predefined inactivity timeout. Expired sessions
     * are then cleaned up, including closing their WebSocket connections,
     * releasing LXC container resources, and removing them from the active sessions map.
     */
    void cleanup_expired_sessions() {
        auto now = std::chrono::steady_clock::now();
        auto timeout = std::chrono::seconds(300); // 5 minutes

        std::vector<int> expired_sessions;

        for (auto& [id, session] : sessions) {
            if (now - session->last_activity > timeout) {
                expired_sessions.push_back(id);
            }
        }

        for (int id : expired_sessions) {
            auto it = sessions.find(id);
            if (it != sessions.end()) {
                std::cout << "Cleaning up expired session " << id << std::endl;
                if (it->second->websocket) {
                    ws_to_session.erase(it->second->websocket);
                    it->second->websocket->close();
                }
                it->second->cleanup();
                sessions.erase(it);
            }
        }

        // {
        //     std::lock_guard<std::mutex> lock(user_data_mutex);
        //     user_data_pool.clear(); // Simple cleanup - in production, use better strategy
        // }

        if (!expired_sessions.empty()) {
            spdlog::info("Cleaned up {} expired sessions", expired_sessions.size());
            spdlog::info("Active sessions: {}", sessions.size());
        }
    }
};

} // namespace bash_hero