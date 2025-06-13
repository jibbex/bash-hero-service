#pragma once

#include <lxc/lxccontainer.h>
#include <lxc/attach_options.h>
#include <string>
#include <memory>

#include <WebSocket.h>

namespace bash_hero {

constexpr static size_t BUFFER_SIZE { 1024 * 4 }; ///< Default buffer size for reading output from containers.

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

    std::unique_ptr<struct lxc_container> container; ///< Pointer to the LXC container instance.
    pid_t attach_pid = -1; ///< PID of the process attached to the container, -1 if not attached.

    int stdin_fd = -1; ///< File descriptor for standard input of the container.
    int stdout_fd = -1; ///< File descriptor for standard output of the container.
    int stderr_fd = -1; ///< File descriptor for standard error of the container.

    std::unique_ptr<char[]> stdout_buffer; ///< Buffer for capturing standard output.
    std::unique_ptr<char[]> stderr_buffer; ///< Buffer for capturing standard error.

    uWS::WebSocket<false, true, struct PerSocketData>* websocket = nullptr; ///< Pointer to the WebSocket associated with the session.

    std::chrono::steady_clock::time_point last_activity; ///< Timestamp of the last activity in the session.
    bool active = false; ///< Flag indicating whether the session is active.
    bool stdout_reading = false; ///< Flag indicating whether standard output is being read.
    bool stderr_reading = false; ///< Flag indicating whether standard error is being read.

    /**
     * \brief Default constructor for ContainerSession.
     *
     * Initializes the session with default values and allocates buffers for stdout and stderr.
     */
    ContainerSession() : stdout_buffer(std::make_unique<char[]>(BUFFER_SIZE)),
                         stderr_buffer(std::make_unique<char[]>(BUFFER_SIZE)) {
        session_id = -1; // Initialize session_id to an invalid value
        user_id = "";
        container_name = "";
    }

    /**
     * \brief Destructor for ContainerSession.
     *
     * Cleans up resources associated with the session, including closing file descriptors
     * and terminating the attached process if it exists.
     */
    ~ContainerSession() {
        cleanup();
    }

    /**
     * \brief Cleans up resources associated with the session.
     *
     * Closes file descriptors, terminates the attached process, and releases the container.
     * This method should be called when the session is no longer needed to prevent resource leaks.
     */
    void cleanup();
};

}