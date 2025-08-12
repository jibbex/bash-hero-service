#include "server_manager.hpp"

#include <memory>

#include <spdlog/spdlog.h>

namespace bash_hero {

void ServerManager::set_server(std::unique_ptr<bash_hero::Server> server) {
    if (server) {
        server_ = std::move(server);
        spdlog::debug("Server instance set successfully.");
    } else {
        spdlog::warn("Attempted to set a null server instance.");
    }
}

void ServerManager::request_shutdown() {
    shutdown_requested_.store(true, std::memory_order_release);
    spdlog::debug("Shutdown requested.");
}

bool ServerManager::should_shutdown() const {
    return shutdown_requested_.load(std::memory_order_acquire);
}

void ServerManager::shutdown() {
    if (server_) {
        spdlog::debug("Shutting down server...");
        server_->~Server(); // Explicitly call destructor
        server_.reset();    // Release the server instance
        spdlog::debug("Server shutdown completed.");
    } else {
        spdlog::warn("No server instance to shutdown.");
    }
}

void ServerManager::run() {
    if (!server_) {
        spdlog::error("No server instance set, cannot run the server.");
        return;
    }
    spdlog::debug("Starting server...");
    server_->run();
    spdlog::debug("Server has stopped running.");
}

}