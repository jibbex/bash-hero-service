/**
 * \file server.hpp
 * \brief Defines the Server class and related structures for the Bash Hero Service.
 */
#pragma once

#include "App.h"
#include "config.hpp"

#include <queue>

namespace bash_hero {

struct MessageQueue {
    std::string_view data;   ///< The data to be sent.
    uWS::OpCode opCode;      ///< The operation code indicating the type of message (text, binary, etc.).
};

/**
 * \struct PerSocketData
 * \brief Represents data associated with each WebSocket connection.
 *
 * This struct holds unique identification and network details for a client
 * connected via WebSocket.
 */
struct PerSocketData {
    uint32_t id;    ///< Unique identifier for the WebSocket connection.
    uint64_t message_received_count; ///< Counter for messages received.
    std::queue<MessageQueue> message_queue; ///< Queue of messages to be sent to the client.
};

/**
 * \brief Maximum payload length for WebSocket messages.
 *
 * This constant defines the maximum size of a WebSocket message payload.
 * It is set to 16384 bytes (16 KB), which is a common limit for WebSocket
 * implementations. This size is chosen to balance performance and memory usage,
 * allowing for efficient message handling without overwhelming the network stack.
 */
constexpr size_t MAX_PAYLOAD_LEN = 0x4000;

/**
 * \brief Maximum buffer size for sending messages over WebSocket.
 *
 * This constant defines the maximum size of the send buffer for WebSocket messages.
 * It is set to 65536 bytes (64 KB), which is a common limit for WebSocket implementations.
 * This size is chosen to balance performance and memory usage, allowing for efficient
 * message handling without overwhelming the network stack or the client.
 */
constexpr size_t MAX_BACKPRESSURE = 0x10000;

/**
* \typedef WebSocket
* \brief Alias for the uWS WebSocket type with specific template parameters.
*/
using WebSocket = uWS::WebSocket<false, true, PerSocketData>;

/**
 * \class Server
 * \brief Manages the WebSocket server for the Bash Hero Service.
 *
 * This class initializes and runs the WebSocket server, handling client connections,
 * messages, and disconnections. It uses the uWS library for WebSocket functionality.
 */
class Server final {
public:
    /**
     * \brief Constructs a Server object.
     * \param config A constant reference to the application's configuration.
     * This configuration includes server-specific settings like port and timeout.
     */
    explicit Server(const Config& config) noexcept;
    /**
     * \brief Starts the WebSocket server.
     *
     * This method initializes and runs the uWS application, setting up WebSocket
     * handlers for various events (open, message, close, etc.). It spawns multiple
     * threads to handle connections based on hardware concurrency.
     */
    void run() const noexcept;
private:
    const Config& config; ///< Reference to the application's configuration.
    std::uint32_t next_id; ///< Counter for generating unique WebSocket IDs.
    /**
     * \brief Attempts to send messages from the queue to the WebSocket client.
     *
     * This function checks the message queue for the WebSocket connection and sends
     * messages if the buffer is not full. It handles backpressure by checking the
     * buffered amount before sending.
     *
     * \param ws Pointer to the WebSocket instance.
     * \param data Pointer to the PerSocketData associated with the WebSocket.
     */
    static void try_send(WebSocket* ws, PerSocketData* data) const noexcept;
    /**
     * \brief Callback function executed when a new WebSocket connection is opened.
     *
     * This function is responsible for initial handshakes or sending welcome messages
     * to newly connected clients.
     */
    std::function<void(WebSocket*)> on_open;
    /**
     * \brief Callback function executed when a message is received from a WebSocket client.
     *
     * This function processes incoming messages and can send responses back to the client.
     */
    std::function<void(WebSocket*, std::string_view, uWS::OpCode)> on_message;
    /**
     * \brief Callback function executed when a WebSocket connection is closed.
     *
     * This function handles cleanup or logging when a client disconnects.
     */
    std::function<void(WebSocket*, int, std::string_view)> on_close;
    /**
     * \brief Callback function executed when the WebSocket's send buffer is drained.
     *
     * This function can be used to manage backpressure and ensure that messages are sent
     * when the buffer is ready.
     */
    std::function<void(WebSocket*)> on_drain;
    /**
     * \brief Callback function executed when a ping frame is received from a WebSocket client.
     *
     * This function can be used to respond to ping frames or perform health checks.
     */
    std::function<void(WebSocket*, std::string_view)> on_ping;
    /**
     * \brief Callback function executed when a pong frame is received from a WebSocket client.
     *
     * This function can be used to handle pong responses, typically in response to ping frames.
     */
    std::function<void(WebSocket*, std::string_view)> on_pong;
};

}
