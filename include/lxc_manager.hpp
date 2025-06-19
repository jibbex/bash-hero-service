#pragma once

#include <string>
#include <memory>
#include <liburing.h>
#include <functional>
#include <optional>
#include <vector>
#include <iostream>
#include <thread>
#include <atomic>
#include <unordered_map>
#include <mutex>
#include <chrono>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <csignal>
#include <cstring>
#include <WebSocket.h>

#include "spdlog/spdlog.h"
#include <liblxc/lxc.h>
#include <lxc/lxccontainer.h>

#include "uWebSockets/App.h"

namespace bash_hero {

constexpr static size_t BUFFER_SIZE { 1024 * 4 }; ///< Default buffer size for reading output from containers.
constexpr static size_t CLEANUP_INTERVAL_MS { 60000 }; ///< Interval for cleaning up inactive sessions in milliseconds.

/**
 * \enum UringOpType
 * \brief Represents the type of operation being performed in io_uring.
 *
 * This enum is used to differentiate between various I/O operations
 * that can be performed on LXC container sessions, such as reading from
 * standard output or standard error, writing to standard input, and handling timeouts.
 */
enum class UringOpType {
    READ_STDOUT = 0,    ///< Operation type for reading from the container's standard output.
    READ_STDERR = 1,    ///< Operation type for reading from the container's standard error.
    WRITE_STDIN = 2,    ///< Operation type for writing to the container's standard input.
    TIMEOUT = 3,        ///< Operation type for timeout operations.
};

/**
 * \struct UringUserData
 * \brief Represents user data associated with an io_uring operation.
 *
 * This struct is used to store metadata about the operation being performed,
 * including the type of operation, session ID, buffer used for I/O, and file descriptor.
 */
struct UringUserData {
    UringOpType op_type;   	///< Type of the operation being performed.
    int session_id;       	///< Unique identifier for the session associated with this operation.
    char* buffer;        	///< Pointer to the buffer used for I/O operations.
    size_t buffer_size;    	///< Size of the buffer used for I/O operations.
    int file_descriptor;   	///< File descriptor associated with the operation.
};

/**
 * \struct PerSocketData
 * \brief Represents data associated with a WebSocket connection.
 *
 * This struct is used to store session-specific data for each WebSocket connection,
 * allowing for efficient management of multiple connections.
 */
 struct PerSocketData {
     int session_id { -1 }; ///< Unique identifier for the session associated with this WebSocket connection.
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
    int session_id; ///< Unique identifier for the session.
    std::string user_id; ///< Identifier for the user associated with the session.
    std::string container_name; ///< Name of the LXC container associated with the session.

    struct lxc_container* container { nullptr }; ///< Pointer to the LXC container instance.
    pid_t attach_pid { -1 }; ///< PID of the process attached to the container, -1 if not attached.

    int stdin_fd { -1 }; ///< File descriptor for standard input of the container.
    int stdout_fd { -1 }; ///< File descriptor for standard output of the container.
    int stderr_fd { -1 }; ///< File descriptor for standard error of the container.

    std::unique_ptr<char[]> stdout_buffer; ///< Buffer for capturing standard output.
    std::unique_ptr<char[]> stderr_buffer; ///< Buffer for capturing standard error.

    uWS::WebSocket<false, true, PerSocketData>* websocket { nullptr }; ///< Pointer to the WebSocket associated with the session.

    std::chrono::steady_clock::time_point last_activity; ///< Timestamp of the last activity in the session.

    bool active { false }; ///< Flag indicating whether the session is active.
    bool stdout_reading { false }; ///< Flag indicating whether standard output is being read.
    bool stderr_reading { false }; ///< Flag indicating whether standard error is being read.

    /**
    * \brief Constructs a ContainerSession with specified parameters.
    *
    * Initializes the session with the given ID, user ID, and container name,
    * and allocates buffers for standard output and error.
    *
    * \param id Unique identifier for the session.
    * \param user User ID associated with the session.
    * \param container_name Name of the LXC container associated with the session.
    *
    * \note The buffers for standard output and error are allocated with a size defined by BUFFER_SIZE.
    *
    * \throws std::runtime_error if the session cannot be initialized properly.
    */
    ContainerSession(const int& id, std::string_view user, std::string_view container_name)
        : stdout_buffer(std::make_unique<char[]>(BUFFER_SIZE)), // Corrected unique_ptr initialization
          stderr_buffer(std::make_unique<char[]>(BUFFER_SIZE)) { // Corrected unique_ptr initialization
        this->session_id = id; // Dereference `id` removed, `id` is already an int.
        this->user_id = user;
        this->container_name = container_name;
    }

    /**
     * \brief Cleans up resources associated with the session.
     *
     * Closes file descriptors, terminates the attached process if it exists,
     * and releases the LXC container instance. Resets flags indicating reading states.
     */
    ~ContainerSession() {
        cleanup();
    }

    /**
     * \brief Cleans up resources associated with the session.
     *
     * Closes file descriptors, terminates the attached process if it exists,
     * and releases the LXC container instance. Resets flags indicating reading states.
     */
    void cleanup() {
        active = stdout_reading = stderr_reading = false;

        close_fd(stdin_fd);
        close_fd(stdout_fd);
        close_fd(stderr_fd);

        if (attach_pid > 0) {
            kill(attach_pid, SIGTERM);
            waitpid(attach_pid, nullptr, WNOHANG);
            attach_pid = -1;
        }

        if (container) {
            lxc_container_put(container);
            container = nullptr;
        }
    }

private:
    /**
    * \brief Closes a file descriptor and sets it to -1.
    *
    * This function checks if the file descriptor is valid (not -1) and closes it,
    * ensuring that it is no longer used. After closing, it sets the file descriptor
    * to -1 to indicate that it is no longer valid.

    * \param fd Reference to the file descriptor to be closed.

    * \note This function is used to manage file descriptors safely, preventing resource leaks.
    * \note It is important to call this function for any file descriptor that is no longer needed
    * to ensure proper resource management and avoid potential issues with dangling file descriptors.
    *
    * \throws std::runtime_error if the close operation fails (not handled here, but can be added).
    */
    void close_fd(int& fd) { // Return type added for close_fd
        if (fd != -1) {
            close(fd);
            fd = -1;
        }
    }
};

/**
 * \class LxcManager
 * \brief Manages LXC containers and their interactions using io_uring.
 *
 * The LxcManager class is responsible for managing LXC container sessions,
 * handling WebSocket connections, and processing asynchronous I/O operations
 * using the io_uring interface. It also provides cleanup mechanisms for inactive
 * sessions and ensures proper resource management.
 */
class LxcManager {
private:
     /**
      * \brief The io_uring instance used for asynchronous I/O operations.
      */
     struct io_uring ring;

     /**
      * \brief Thread responsible for processing io_uring events.
      */
     std::thread uring_thread;

     /**
      * \brief Atomic flag to signal the uring thread to stop.
      */
     std::atomic<bool> should_stop{false};

     /**
      * \brief Map of session IDs to their corresponding container sessions.
      */
     std::unordered_map<int, std::unique_ptr<ContainerSession>> sessions;

     /**
      * \brief Map of WebSocket connections to their associated session IDs.
      */
     std::unordered_map<uWS::WebSocket<false, true, PerSocketData>*, int> ws_to_session;

     /**
      * \brief Counter for generating unique session IDs.
      */
     int next_session_id { 1 };

     /**
      * \brief Pool of user data objects for io_uring operations.
      */
     std::vector<std::unique_ptr<UringUserData>> user_data_pool;

     /**
      * \brief Mutex for synchronizing access to the user data pool.
      */
     std::mutex user_data_mutex;

     /**
      * \brief Prefix used for naming containers.
      */
     std::string container_prefix;

     /**
      * \brief Size of the io_uring instance.
      */
     static constexpr int RING_SIZE = BUFFER_SIZE; // Changed from { BUFFER_SIZE }

     // Removed duplicate definitions of BUFFER_SIZE and CLEANUP_INTERVAL_MS, as they are already global constexpr
     // static constexpr int BUFFER_SIZE { BUFFER_SIZE };
     // static constexpr int CLEANUP_INTERVAL_MS { 0xEA60 }; // 60 seconds

public:
     /**
      * \brief Constructs an LxcManager instance.
      * \param container_prefix The prefix used for naming containers.
      *
      * Initializes the io_uring instance and starts the uring thread for
      * processing asynchronous I/O operations.
      * \throws std::runtime_error if io_uring initialization fails.
      */
     LxcManager(std::string_view container_prefix)
         : container_prefix{ container_prefix } {
         // Initialize io_uring and start the uring thread
         if (io_uring_queue_init(RING_SIZE, &ring, 0) < 0) {
             throw std::runtime_error("Failed to initialize io_uring");
         }
         uring_thread = std::thread(&LxcManager::run_io_uring_loop, this); // Corrected thread function name
         spdlog::info("io_uring LXC Manager initialized");
     }

     /**
      * \brief Destroys the LxcManager instance.
      *
      * Signals the uring thread to stop, waits for it to join, and cleans up
      * the io_uring instance. Logs the shutdown process.
      */
     ~LxcManager() {
         should_stop.store(true);
         if (uring_thread.joinable()) {
             uring_thread.join();
         }

         for (auto& [session_id, session] : sessions) {
             session->cleanup();
         }

         sessions.clear();

         io_uring_queue_exit(&ring);
         spdlog::info("io_uring LXC Manager shutdown");
     }

    /**
    * \brief Creates a new session for a user.
    *
    * This function initializes a new LXC container session for the specified user,
    * assigns a unique session ID, and sets up the necessary resources for managing
    * the container's I/O operations. It also registers the session with the io_uring
    * instance for asynchronous I/O processing.
    *
    * \param ws Pointer to the WebSocket connection associated with the session.
    * \param user_id The identifier for the user associated with the session.
    *
    * \retval true if the session was successfully created, false otherwise.
    */
    bool create_session(uWS::WebSocket<false, true, PerSocketData>* ws, const std::string& user_id) {
        auto session = std::make_unique<ContainerSession>(next_session_id, user_id, container_prefix + user_id);
        session->session_id = next_session_id++;
        session->user_id = user_id;
        session->container_name = container_prefix + user_id;
        session->websocket = ws;
        session->last_activity = std::chrono::steady_clock::now();

        if (!initialize_container(session.get())) {
            return false;
        }

        int session_id = session->session_id;
        ws_to_session[ws] = session_id;
        sessions[session_id] = std::move(session);

        submit_read_operation(sessions[session_id].get(), UringOpType::READ_STDOUT); // Corrected function name
        submit_read_operation(sessions[session_id].get(), UringOpType::READ_STDERR);

        spdlog::info(fmt::format("Created session {} for user {}", session_id, user_id));
        return true;
    }

    /**
     * \brief Destroys a session associated with the given WebSocket.
     *
     * This function cleans up all resources related to a specific container session,
     * including the LXC container itself, file descriptors, and associated data structures.
     * It looks up the session ID using the WebSocket pointer and then performs the cleanup.
     *
     * \param ws Pointer to the WebSocket connection whose session is to be destroyed.
     */
    void destroy_session(uWS::WebSocket<false, true, PerSocketData>* ws) {
        auto it = ws_to_session.find(ws);
        if (it == ws_to_session.end()) {
            return;
        }

        int session_id = it->second;
        ws_to_session.erase(it);

        if (auto session_it = sessions.find(session_id); session_it != sessions.end()) {
            session_it->second->cleanup();
            sessions.erase(session_it);

            std::cout << "Destroyed session " << session_id << std::endl;
        }
    }

    /**
     * \brief Writes data to the session associated with the given WebSocket.
     *
     * This function submits a write operation to the io_uring instance for the
     * session associated with the specified WebSocket connection. It updates the
     * last activity timestamp for the session.
     *
     * \param ws Pointer to the WebSocket connection associated with the session.
     * \param data The data to be written to the session.
     *
     * \retval true if the write operation was successfully submitted, false otherwise.
     */
    bool write_to_session(uWS::WebSocket<false, true, PerSocketData>* ws, const std::string& data) {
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
     * \brief Initializes an LXC container for the given session.
     *
     * This function sets up the LXC container with the specified parameters,
     * including resource limits and configuration options. It prepares the
     * container for use in the session.
     *
     * \param session Pointer to the ContainerSession to be initialized.
     *
     * \retval true if the container was successfully initialized, false otherwise.
     * \note This function creates pipes for stdin, stdout, and stderr, sets up
     * attach options, and attaches to the container using the specified
     * attach function. It also sets environment variables for the container.
     * \throws std::runtime_error if the container cannot be created or attached.
     */
    static bool initialize_container(ContainerSession* session) {
        session->container = lxc_container_new(session->container_name.c_str(), nullptr);
        if (!session->container) {
            std::cerr << "Failed to create container handle for " << session->container_name << std::endl;
            return false;
        }

        if (!session->container->is_running(session->container)) {
            std::cerr << "Container " << session->container_name << " is not running" << std::endl;
            return false;
        }

        int stdin_pipe[2], stdout_pipe[2], stderr_pipe[2];
        if (pipe(stdin_pipe) == -1 || pipe(stdout_pipe) == -1 || pipe(stderr_pipe) == -1) {
            std::cerr << "Failed to create pipes" << std::endl;
            return false;
        }

        lxc_attach_options_t attach_options = LXC_ATTACH_OPTIONS_DEFAULT;
        attach_options.attach_flags = 0;
        attach_options.stdin_fd = stdin_pipe[0];
        attach_options.stdout_fd = stdout_pipe[1];
        attach_options.stderr_fd = stderr_pipe[1];

        constexpr char* env_vars[] = {
            "TERM=xterm-256color",
            "PS1=\\u@\\h:\\w$ ",
            "HOME=/root",
            "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin",
            nullptr
        };
        attach_options.extra_env_vars = (char**)env_vars;

        int ret = session->container->attach(session->container,
                                           attach_function,
                                           nullptr,
                                           &attach_options,
                                           &session->attach_pid);

        if (ret != 0) {
            std::cerr << "Failed to attach to container: " << ret << std::endl;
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
     * \brief Allocates and initializes a `UringUserData` object from the pool.
     *
     * This function attempts to reuse an existing `UringUserData` object from the pool.
     * If no suitable object is available, it allocates a new one. It sets the operation
     * type, session ID, and file descriptor for the user data.
     *
     * \param op_type The type of the io_uring operation.
     * \param session_id The ID of the session associated with the operation.
     * \param fd The file descriptor involved in the operation.
     * \return A pointer to the allocated `UringUserData` object.
     */
    UringUserData* allocate_user_data(UringOpType op_type, int session_id, int fd) {
        std::lock_guard<std::mutex> lock(user_data_mutex);

        auto user_data = std::make_unique<UringUserData>();
        user_data->op_type = op_type;
        user_data->session_id = session_id;
        user_data->file_descriptor = fd; // Corrected member name
        user_data->buffer = nullptr;
        user_data->buffer_size = 0;

        UringUserData* ptr = user_data.get();
        user_data_pool.push_back(std::move(user_data));

        return ptr;
    }

    /**
     * \brief Submits a read operation to the io_uring instance.
     *
     * This function prepares and submits a read Submission Queue Entry (SQE)
     * to the `io_uring` instance for either standard output or standard error
     * of a container session. It associates `UringUserData` with the SQE to
     * track the operation's context.
     *
     * \param session Pointer to the `ContainerSession` from which to read.
     * \param op_type The type of read operation (READ_STDOUT or READ_STDERR).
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
            std::cerr << "Failed to get SQE for read operation" << std::endl;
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
     * \brief Submits a write operation to the io_uring instance.
     *
     * This function prepares and submits a write Submission Queue Entry (SQE)
     * to the `io_uring` instance for writing data to the standard input of a
     * container session. It dynamically allocates a buffer for the data, which
     * will be freed upon completion.
     *
     * \param session Pointer to the `ContainerSession` to which to write.
     * \param data The string data to be written.
     */
    void submit_write_operation(ContainerSession* session, const std::string& data) {
        if (!session->active) return;

        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) {
            std::cerr << "Failed to get SQE for write operation" << std::endl;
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
     * \brief Submits a timeout operation to the io_uring instance.
     *
     * This function prepares and submits a timeout Submission Queue Entry (SQE)
     * to the `io_uring` instance. This timeout is used to periodically trigger
     * the cleanup of expired sessions.
     */
    void submit_timeout_operation() {
        struct io_uring_sqe* sqe = io_uring_get_sqe(&ring);
        if (!sqe) return;

        struct __kernel_timespec ts;
        ts.tv_sec = CLEANUP_INTERVAL_MS / 1000;
        ts.tv_nsec = (CLEANUP_INTERVAL_MS % 1000) * 1000000;

        UringUserData* user_data = allocate_user_data(UringOpType::TIMEOUT, 0, 0);

        io_uring_prep_timeout(sqe, &ts, 0, 0);
        io_uring_sqe_set_data(sqe, user_data);
    }

    /**
     * \brief The main event loop for processing io_uring completions.
     *
     * This function runs in a separate thread and continuously submits pending
     * operations and waits for completion events from the `io_uring` instance.
     * It dispatches the completed operations to their respective handlers. The
     * loop continues until the `should_stop` flag is set.
     */
    void run_io_uring_loop() {
        std::cout << "io_uring event loop started" << std::endl;

        // Submit initial timeout for cleanup
        submit_timeout_operation();

        struct io_uring_cqe* cqe;

        while (!should_stop) {
            // Submit all pending operations
            int submitted = io_uring_submit(&ring);
            if (submitted < 0) {
                std::cerr << "io_uring_submit error: " << strerror(-submitted) << std::endl;
                break;
            }

            // Wait for completion
            int ret = io_uring_wait_cqe(&ring, &cqe);
            if (ret < 0) {
                if (ret != -EINTR) {
                    std::cerr << "io_uring_wait_cqe error: " << strerror(-ret) << std::endl;
                }
                continue;
            }

            // Process all available completions
            unsigned head;
            unsigned count = 0;

            io_uring_for_each_cqe(&ring, head, cqe) {
                handle_completion(cqe); // Corrected function name
                count++;
            }

            io_uring_cq_advance(&ring, count);
        }

        std::cout << "io_uring event loop ended" << std::endl;
    }

    /**
     * \brief Handles a completed io_uring operation.
     *
     * This function retrieves the `UringUserData` associated with the completed
     * Completion Queue Entry (CQE) and dispatches it to the appropriate handler
     * based on the `op_type` of the user data.
     *
     * \param cqe Pointer to the completed Completion Queue Entry.
     */
    void handle_completion(struct io_uring_cqe* cqe) { // Corrected function name
        UringUserData* user_data = static_cast<UringUserData*>(io_uring_cqe_get_data(cqe));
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
            std::cout << "Container died for session " << user_data->session_id << std::endl;
            if (session->websocket) {
                session->websocket->close();
            }
        } else {
            // Error
            if (result != -EAGAIN && result != -EWOULDBLOCK) {
                std::cerr << "Read error on session " << user_data->session_id
                         << ": " << strerror(-result) << std::endl;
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
    void handle_write_completion(UringUserData* user_data, int result) {
        // Free the write buffer
        if (user_data->buffer) {
            delete[] user_data->buffer;
            user_data->buffer = nullptr;
        }

        if (result < 0) {
            std::cerr << "Write error on session " << user_data->session_id
                     << ": " << strerror(-result) << std::endl;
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

        {
            std::lock_guard<std::mutex> lock(user_data_mutex);
            user_data_pool.clear(); // Simple cleanup - in production, use better strategy
        }

        if (!expired_sessions.empty()) {
            spdlog::info("Cleaned up {} expired sessions", expired_sessions.size());
            spdlog::info("Active sessions: {}", sessions.size());
        }
    }
};

}