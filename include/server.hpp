/**
 * \file server.hpp
 * \brief Defines the Server class and related structures for the Bash Hero Service.
 */
#pragma once

#include <config.hpp>
#include "App.h"

namespace bash_hero {

/**
 * \struct PerSocketData
 * \brief Represents data associated with each WebSocket connection.
 *
 * This struct holds unique identification and network details for a client
 * connected via WebSocket.
 */
struct PerSocketData {
    uint64_t id;    ///< Unique identifier for the WebSocket connection.
    std::string ip; ///< IP address of the connected client.
    uint16_t port;  ///< Port number of the connected client.
};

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
     * \brief Callback function executed when a new WebSocket connection is opened.
     *
     * This function is responsible for initial handshakes or sending welcome messages
     * to newly connected clients.
     */
    std::function<void(uWS::WebSocket<false, true, PerSocketData>*)> on_open;

};

}
