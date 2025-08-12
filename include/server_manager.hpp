#pragma once

#include "server.hpp"

#include <atomic>
#include <memory>

namespace bash_hero {

/**
 * \brief Thread-safe server manager for signal handling.
 *
 * This class provides a thread-safe way to manage the server instance
 * and handle graceful shutdown requests from signal handlers.
 */
class ServerManager {
    std::unique_ptr<Server> server_;                ///< The server instance.
    std::atomic<bool> shutdown_requested_{false}; ///< Flag indicating shutdown was requested.

public:
    /**
     * \brief Sets the server instance.
     * \param server Unique pointer to the server instance.
     */
    void set_server(std::unique_ptr<Server> server);

    /**
     * \brief Requests a graceful shutdown.
     */
    void request_shutdown();

    /**
     * \brief Checks if shutdown was requested.
     * \return True if shutdown was requested, false otherwise.
     */
    bool should_shutdown() const;

    /**
     * \brief Performs graceful shutdown of the server.
     */
    void shutdown();

    /**
     * \brief Runs the server.
     */
    void run();
};

}