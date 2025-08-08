/**
 * \file server.hpp
 * \brief Server class for handling WebSocket connections in the Bash Hero Service.
 */
#pragma once

#include "lxc_manager.hpp"
#include "config.hpp"
#include "typedef.hpp"

#include <queue>

#include "App.h"

namespace bash_hero {

/**
 * \struct MessageQueue
 * \brief Represents a message in the queue to be sent to a WebSocket client.
 *
 * This struct encapsulates a message along with its operation code,
 * which is used to queue messages for transmission to clients.
 */
struct MessageQueue {
    std::string message;        ///< The message content to be sent.
    uWS::OpCode op_code;        ///< The WebSocket operation code for the message.
};

/**
 * \struct PerSocketData
 * \brief Represents data associated with each WebSocket connection.
 *
 * This struct stores per-connection data for each WebSocket client
 * connected via WebSocket.
 */
struct PerSocketData {
    SessionId id;                           ///< Unique identifier for the WebSocket connection.
    uint64_t message_received_count;        ///< Counter for messages received.
    std::queue<MessageQueue> message_queue; ///< Queue of messages to be sent to the client.
};

/**
 * \brief Maximum length of a WebSocket message payload.
 *
 * This constant defines the maximum size in bytes that a single WebSocket
 * message payload can have. Messages exceeding this size will be rejected.
 */
constexpr size_t MAX_PAYLOAD_LEN = 0x4000;

/**
 * \brief Maximum backpressure allowed for WebSocket connections.
 *
 * This constant defines the maximum amount of backpressure (in bytes)
 * allowed for a WebSocket connection before it is considered overloaded.
 */
constexpr size_t MAX_BACKPRESSURE = 0x10000;

/**
 * \class Server
 * \brief Manages the WebSocket server for the Bash Hero Service.
 *
 * The Server class encapsulates all functionality related to running
 * a WebSocket server, including handling client connections, message
 * processing, and integration with the LXC container management system.
 *
 * Key features:
 * - WebSocket connection management
 * - Message routing and processing
 * - Integration with LXC container sessions
 * - Configurable server parameters
 */
class Server {
public:
    /**
     * \brief Constructs a Server instance with the given configuration.
     *
     * \param config Reference to the configuration object containing server settings.
     */
    explicit Server(const Config& config) noexcept;

    /**
     * \brief Starts the WebSocket server and begins listening for connections.
     *
     * This method initializes the WebSocket server with the configured parameters
     * and starts the event loop to handle incoming connections and messages.
     * The method blocks until the server is shut down.
     */
    void run() const noexcept;

private:
    /**
     * \enum Cmd
     * \brief Represents command types for WebSocket communication.
     *
     * This enumeration defines various command types that can be sent or received
     * over a WebSocket connection. Each command is represented as a 16-bit unsigned
     * integer value.
     */
    enum class Cmd : uint16_t {
        MSG     = 0x0000u, ///< Message command, used for sending or receiving messages.
        INIT    = 0x0001u, ///< Initialization command, used for setting up a connection.
        CLOSE   = 0x0002u, ///< Close command, used to terminate a connection.
        ERROR   = 0xFFFFu, ///< Error command, used to indicate an error state.
    };

    const Config& config; ///< Reference to the application's configuration.
    static LxcManager* lxc_manager; ///< Instance of the LXC manager for handling container sessions.

    /**
     * \brief Handles a ping message received from a WebSocket client.
     *
     * This method processes ping messages from clients and responds appropriately.
     * It can be used for connection health monitoring and keep-alive functionality.
     *
     * \param ws Pointer to the WebSocket connection that sent the ping.
     * \param message The ping message content.
     */
    static void on_ping(WebSocket* ws, std::string_view message);

    /**
     * \brief Handles a pong message received from a WebSocket client.
     *
     * This method processes pong messages from clients, typically in response
     * to ping messages sent by the server for connection health monitoring.
     *
     * \param ws Pointer to the WebSocket connection that sent the pong.
     * \param message The pong message content.
     */
    static void on_pong(WebSocket* ws, std::string_view message);

    /**
     * \brief Handles the opening of a new WebSocket connection.
     *
     * This method is called when a new client establishes a WebSocket connection.
     * It initializes the per-socket data and prepares the connection for communication.
     *
     * \param ws Pointer to the newly opened WebSocket connection.
     */
    static void on_open(WebSocket* ws);

    /**
     * \brief Handles the closing of a WebSocket connection.
     *
     * This method is called when a client disconnects or when a WebSocket connection
     * is terminated. It performs cleanup operations and releases associated resources.
     *
     * \param ws Pointer to the WebSocket connection being closed.
     * \param code The close code indicating the reason for closure.
     * \param message Optional close message providing additional context.
     */
    static void on_close(WebSocket* ws, int code, std::string_view message);

    /**
     * \brief Handles messages received from WebSocket clients.
     *
     * This method processes incoming messages from clients and routes them
     * appropriately based on the message content and connection context.
     *
     * \param ws Pointer to the WebSocket connection that sent the message.
     * \param message The message content received from the client.
     * \param op_code The WebSocket operation code for the message.
     */
    static void on_message(WebSocket* ws, std::string_view message, uWS::OpCode op_code);

    /**
     * \brief Handles drain events for WebSocket connections.
     *
     * This method is called when the WebSocket connections send buffer has been
     * drained and is ready to accept more data. It's used for flow control and
     * managing backpressure in high-throughput scenarios.
     *
     * \param ws Pointer to the WebSocket connection experiencing the drain event.
     */
    static void on_drain(WebSocket* ws);

    /**
    * \brief Attempts to send queued messages to a WebSocket client.
    *
    * This method processes the message queue for a given WebSocket connection
    * and attempts to send pending messages while respecting backpressure limits.
    * It ensures that the connection doesn't become overwhelmed with outgoing data.
    *
    * \param ws Pointer to the WebSocket connection to send messages to.
    * \param data Pointer to the PerSocketData associated with the WebSocket.
    */
    static void try_send(WebSocket* ws, PerSocketData* data);

    /**
     * \brief Extracts the command type from a WebSocket message.
     *
     * \param message The message to parse.
     * \return The command type extracted from the message.
     */
    static Cmd get_cmd(const std::string_view& message) noexcept {
        if (message.size() < 2) {
            return Cmd::ERROR;
        }
        return static_cast<Cmd>(static_cast<uint16_t>(message[0]) << 8 | static_cast<uint16_t>(message[1]));
    }

    /**
     * \brief Extracts the message content (payload) from a WebSocket message.
     *
     * \param message The message to parse.
     * \return The content portion of the message (after the command bytes).
     */
    static std::string_view get_msg_content(const std::string_view& message) noexcept {
        if (message.size() < 2) {
            return {};
        }
        return message.substr(2);
    }
};

} // namespace bash_hero