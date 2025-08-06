/**
 * \file server.hpp
 * \brief Defines the Server class and related structures for the Bash Hero Service.
 */
#pragma once

#include "App.h"
#include "config.hpp"

#include <queue>

#include "uuid_v4.h"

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
    std::array<char, 36> id;                ///< Unique identifier for the WebSocket connection.
    uint64_t message_received_count;        ///< Counter for messages received.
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
    /**
     * \brief Handles a ping message received from a WebSocket client.
     *
     * This function processes a ping message by incrementing the message count
     * for the client, logging the received ping, and adding a corresponding pong
     * message to the client's message queue. It then attempts to send messages
     * from the queue using the try_send function.
     *
     * \param ws Pointer to the WebSocket instance that received the ping.
     * \param message The ping message received from the client.
     */
    static void on_ping(WebSocket* ws, std::string_view message);
    /**
     * \brief Handles a pong message received from a WebSocket client.
     *
     * This function processes a pong message by incrementing the message count
     * for the client and logging the received pong message along with the client's
     * remote address and unique ID.
     *
     * \param ws Pointer to the WebSocket instance that received the pong.
     * \param message The pong message received from the client.
     */
    static void on_pong(WebSocket* ws, std::string_view message);
    /**
     * \brief Handles a new WebSocket connection.
     *
     * This function is called when a new WebSocket client connects to the server.
     * It assigns a unique ID to the client, initializes the message count to zero,
     * and logs the connection details.
     *
     * \param ws Pointer to the WebSocket instance representing the connected client.
     */
    static void on_open(WebSocket* ws);
    /**
     * \brief Handles the closure of a WebSocket connection.
     *
     * This function is called when a WebSocket client disconnects from the server.
     * It logs the disconnection details, including the client's remote address,
     * unique ID, disconnection code, and message. Additionally, it cleans up
     * the user data associated with the WebSocket connection.
     *
     * \param ws Pointer to the WebSocket instance that was closed.
     * \param code The disconnection code provided by the client.
     * \param message The disconnection message provided by the client.
     */
    static void on_close(WebSocket* ws, int code, std::string_view message);
    /**
     * \brief Handles incoming messages from a WebSocket client.
     *
     * This function processes a message received from a WebSocket client. It increments
     * the message count for the client, logs the received message, and adds it to the
     * client's message queue. Afterward, it attempts to send messages from the queue
     * using the try_send function.
     *
     * \param ws Pointer to the WebSocket instance that received the message.
     * \param message The message received from the client.
     * \param op_code The operation code of the received message.
     */
    static void on_message(WebSocket* ws, std::string_view message, uWS::OpCode op_code);
    /**
     * \brief Handles the drain event for a WebSocket connection.
     *
     * This function is called when the WebSocket's send buffer is drained,
     * indicating that the server can attempt to send more messages to the client.
     * It logs the drain event and invokes the try_send function to process
     * the client's message queue.
     *
     * \param ws Pointer to the WebSocket instance that triggered the drain event.
     */
    static void on_drain(WebSocket* ws);
    /**
    * \brief Attempts to send messages from the WebSocket's message queue.
    *
    * This function checks if the WebSocket's buffered amount is below the
    * maximum backpressure limit. If so, it iterates through the message queue
    * and sends messages until the queue is empty or the backpressure limit is reached.
    * If a message fails to send, the function logs a warning and stops processing.
    *
    * \param ws Pointer to the WebSocket instance.
    * \param data Pointer to the PerSocketData associated with the WebSocket.
    */
    static void try_send(WebSocket* ws, PerSocketData* data);
};

}
