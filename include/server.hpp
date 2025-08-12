/**
 * \file server.hpp
 * \brief WebSocket server implementation for the Bash Hero Service providing isolated shell access via LXC containers.
 *
 * This header defines the core WebSocket server class that handles client connections,
 * message routing, and integration with the LXC container management system. The server
 * uses uWebSockets for high-performance WebSocket communication and implements a multi-threaded
 * architecture for handling concurrent client sessions.
 *
 * The server processes different message types including session initialization, terminal
 * input/output, and connection management. It integrates closely with the LxcManager
 * singleton to provide isolated shell environments for each connected client.
 */
#pragma once

#include "config.hpp"
#include "typedef.hpp"
#include "lxc_manager.hpp"

#include <string>
#include <string_view>
#include <thread>
#include <queue>
#include <charconv>
#include <ranges>
#include <algorithm>

#include "App.h"
#include "fmt/core.h"
#include "spdlog/spdlog.h"

namespace bash_hero {

/**
 * \brief Maximum payload length for WebSocket messages in bytes.
 *
 * This constant defines the maximum size of individual WebSocket messages
 * that the server will accept from clients. Messages exceeding this size
 * will be rejected to prevent memory exhaustion attacks.
 */
constexpr static size_t MAX_PAYLOAD_LEN{16 * 1024};

/**
 * \brief Maximum backpressure allowed for WebSocket connections in bytes.
 *
 * This constant defines the maximum amount of buffered data that can
 * accumulate for a single WebSocket connection before the server stops
 * accepting new messages from that client.
 */
constexpr static size_t MAX_BACKPRESSURE{64 * 1024};

/**
 * \brief Length of the command prefix in WebSocket messages.
 *
 * All WebSocket messages start with a fixed-length numeric command prefix
 * that identifies the message type. This constant defines the length of
 * that prefix in characters.
 */
constexpr static size_t CMD_PREFIX_LEN{3};

/**
 * \struct PerSocketData
 * \brief Per-connection data structure for WebSocket clients.
 *
 * This structure contains all the state information associated with a single
 * WebSocket connection. It includes message queuing for handling backpressure,
 * connection statistics, and a unique identifier for the connection.
 *
 * \details The structure is used by uWebSockets to maintain per-connection
 * state and is accessible through the WebSocket's getUserData() method.
 * The message queue implements a simple buffering mechanism to handle
 * situations where the client cannot immediately receive all pending data.
 */
struct PerSocketData {
    SessionId id{0};                                                    ///< Unique identifier for this WebSocket connection.
    size_t message_received_count{0};                                  ///< Counter for received messages (for statistics/debugging).
    std::queue<std::pair<std::string, uWS::OpCode>> message_queue{};   ///< Queue for buffering outbound messages during backpressure.
};

/**
 * \class Server
 * \brief High-performance WebSocket server for the Bash Hero Service.
 *
 * The Server class implements a multi-threaded WebSocket server that provides
 * isolated shell access through LXC containers. It handles client connections,
 * message routing, and coordinates with the LxcManager for container lifecycle
 * management.
 *
 * \details The server uses a thread-per-core architecture where each thread
 * runs its own uWebSockets event loop. This design maximizes throughput and
 * minimizes lock contention. The server processes various message types:
 *
 * - INIT: Initialize a new container session for the client
 * - MSG: Forward terminal input to the container's shell
 * - CLOSE: Clean up and terminate the client's container session
 *
 * The server integrates with the LxcManager singleton to handle all container
 * operations including creation, I/O redirection, and cleanup. Each WebSocket
 * connection can have at most one associated container session.
 *
 * \par Thread Safety:
 * The server is designed to be thread-safe. Each thread operates on its own
 * uWebSockets event loop, and shared state is protected by appropriate
 * synchronization mechanisms in the LxcManager.
 *
 * \par Message Protocol:
 * WebSocket messages follow a simple protocol where the first 3 characters
 * represent a numeric command code, followed by optional payload data.
 *
 * \par Example Usage:
 * \code{.cpp}
 * cfg::Config config = cfg::Config::load_from_file("config.json");
 * Server server(config);
 * server.run(); // Starts the server and blocks
 * \endcode
 */
class Server final {
public:
    /**
     * \enum Cmd
     * \brief Enumeration of WebSocket message command types.
     *
     * This enumeration defines the different types of commands that can be
     * sent over the WebSocket connection. Each command is represented by a
     * numeric code that appears as the first 3 characters of the message.
     */
    enum class Cmd : uint16_t {
        MSG = 100,    ///< Terminal input message to be forwarded to the container shell.
        INIT = 200,   ///< Initialize a new container session for the client.
        CLOSE = 300,  ///< Close and clean up the client's container session.
        ERROR = 999   ///< Error or unknown command type.
    };

private:
    const cfg::Config& config;                  ///< Reference to the server configuration.
    static LxcManager* lxc_manager;            ///< Singleton LXC container manager instance.

public:
    /**
     * \brief Constructs a Server instance with the specified configuration.
     *
     * Initializes the server with the provided configuration settings and
     * prepares the LXC manager for container operations. The constructor
     * performs initial setup but does not start the server.
     *
     * \param config Reference to the configuration object containing server settings.
     */
    explicit Server(const cfg::Config& config) noexcept;

    /**
     * \brief Destructor that ensures proper cleanup of server resources.
     *
     * The destructor triggers shutdown of the LXC manager, which in turn
     * cleans up all active container sessions and releases system resources.
     */
    ~Server();

    // Delete copy and move constructors/assignment operators
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    Server(Server&&) = delete;
    Server& operator=(Server&&) = delete;

    /**
     * \brief Starts the WebSocket server and begins processing client connections.
     *
     * This method creates a thread pool with one thread per CPU core, where each
     * thread runs its own uWebSockets event loop. The method blocks until the
     * server is shut down (typically via signal handling).
     *
     * \details The server listens on the port specified in the configuration
     * and handles WebSocket connections with the defined message handlers.
     * Each thread maintains its own event loop to maximize performance and
     * minimize lock contention.
     *
     * \note This method blocks the calling thread until the server shuts down.
     */
    void run() const noexcept;

    /**
     * \brief Processes container output and queues it for WebSocket transmission.
     *
     * This method is called periodically by the uWebSockets event loop to
     * check for pending output from container sessions and queue it for
     * transmission to the appropriate WebSocket clients.
     *
     * \param ws Pointer to the WebSocket connection.
     * \param data Pointer to the per-socket data structure.
     */
    static void process_lxc_output(WebSocket* ws, PerSocketData* data);

private:
    /**
     * \brief Handles new WebSocket connection establishment.
     *
     * This callback is invoked when a client successfully establishes a
     * WebSocket connection. It initializes the per-socket data structure
     * and assigns a unique identifier to the connection.
     *
     * \param ws Pointer to the newly connected WebSocket.
     */
    static void on_open(WebSocket* ws);

    /**
     * \brief Handles WebSocket connection termination.
     *
     * This callback is invoked when a WebSocket connection is closed,
     * either by the client or due to an error. It performs cleanup
     * operations including destroying any associated container sessions.
     *
     * \param ws Pointer to the WebSocket being closed.
     * \param code WebSocket close code indicating the reason for closure.
     * \param message Optional close message providing additional context.
     */
    static void on_close(WebSocket* ws, int code, std::string_view message);

    /**
     * \brief Handles incoming ping frames from WebSocket clients.
     *
     * This callback responds to WebSocket ping frames by queuing an
     * appropriate pong response. It helps maintain connection health
     * and detect network issues.
     *
     * \param ws Pointer to the WebSocket that sent the ping.
     * \param message Optional ping message payload.
     */
    static void on_ping(WebSocket* ws, std::string_view message);

    /**
     * \brief Handles incoming pong frames from WebSocket clients.
     *
     * This callback processes WebSocket pong frames, typically in response
     * to pings sent by the server. It can be used for connection health
     * monitoring and round-trip time measurement.
     *
     * \param ws Pointer to the WebSocket that sent the pong.
     * \param message Optional pong message payload.
     */
    static void on_pong(WebSocket* ws, std::string_view message);

    /**
     * \brief Handles incoming WebSocket messages from clients.
     *
     * This is the main message handler that processes all incoming WebSocket
     * messages. It parses the command type from the message prefix and
     * dispatches to the appropriate handler based on the command.
     *
     * \param ws Pointer to the WebSocket that sent the message.
     * \param message The complete message payload as a string view.
     * \param op_code The WebSocket opcode (typically TEXT for this application).
     */
    static void on_message(WebSocket* ws, std::string_view message, uWS::OpCode op_code);

    /**
     * \brief Handles WebSocket drain events for backpressure management.
     *
     * This callback is invoked when the WebSocket's internal buffer has
     * sufficient space to accept more data. It attempts to send any queued
     * messages that were buffered due to backpressure.
     *
     * \param ws Pointer to the WebSocket that can now accept more data.
     */
    static void on_drain(WebSocket* ws);

    /**
     * \brief Attempts to send queued messages to a WebSocket client.
     *
     * This method tries to send as many queued messages as possible while
     * respecting backpressure limits. It stops sending if the client's
     * buffer becomes full to prevent memory exhaustion.
     *
     * \param ws Pointer to the target WebSocket connection.
     * \param data Pointer to the per-socket data containing the message queue.
     */
    static void try_send(WebSocket* ws, PerSocketData* data);

    /**
     * \brief Parses the command type from a WebSocket message.
     *
     * This utility method extracts the 3-character command prefix from
     * the beginning of a WebSocket message and converts it to the
     * corresponding Cmd enumeration value.
     *
     * \param message The complete WebSocket message.
     * \return The parsed command type, or Cmd::ERROR if parsing fails.
     */
    static Cmd get_cmd(const std::string_view& message) noexcept;

    /**
     * \brief Extracts the payload content from a WebSocket message.
     *
     * This utility method returns the portion of a WebSocket message
     * that follows the 3-character command prefix, which represents
     * the actual message payload.
     *
     * \param message The complete WebSocket message.
     * \return A string view of the message payload, or empty view if no payload.
     */
    static std::string_view get_msg_content(const std::string_view& message) noexcept;
};

} // namespace bash_hero