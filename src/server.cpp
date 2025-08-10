#include "server.hpp"
#include "config.hpp"

#include <string>
#include <sstream>

#include "spdlog/spdlog.h"

namespace {

auto get_str_thread_id() {
    std::stringstream stream;
    stream << std::this_thread::get_id();
    return stream.str();
}

constexpr auto WS_STATUS_ERR = 1011;

/**
 * \brief Default configuration for containers.
 *
 * \note FIXME: Workaround for not having access to instance configuration.
 */
struct ContainersCfg : public bash_hero::Config::Containers {
    std::string base_template = "bash-hero-template"; ///< Base template for containers (default: "bash-hero-template").
    int max_containers = 50; ///< Maximum number of concurrent containers (default: 50).
    double cpu_limit = 1.0; ///< CPU limit per container (default: 1.0, meaning 1 vCPU).
    std::string memory_limit = "512M"; ///< Memory limit per container (default: "512M").
    std::string storage_limit = "2G"; ///< Storage limit per container (default: "2G").
    int timeout_sec = 3600; ///< Lifetime of a container in seconds (default: 3600).
    std::string distribution = "alpine"; ///< Distribution for the container (default: "alpine").
    std::string release = "3.22" ; ///< Release version of the distribution (default: "3.22").
    std::string arch = "amd64"; ///< Architecture for the container (default: "amd64").
} DEFAULT_CONTAINER_CFG;

}

namespace bash_hero {

LxcManager *Server::lxc_manager = LxcManager::instance();

Server::Server(const Config &config) noexcept: config {config} {
    spdlog::info("Server initialized with configuration: port={}, timeout={}",
        config.server.port, config.server.timeout_sec);
    spdlog::debug("LXC Manager initialized");
    spdlog::debug("Using {} threads for WebSocket server", std::thread::hardware_concurrency());
    spdlog::debug("Max payload length: {} bytes", MAX_PAYLOAD_LEN);
    spdlog::debug("Max backpressure: {} bytes", MAX_BACKPRESSURE);
    spdlog::debug("Server timeout: {} seconds", config.server.timeout_sec);
    spdlog::debug("Server host: {}", config.server.host);
    spdlog::debug("Server port: {}", config.server.port);
    spdlog::debug("Server verbose mode: {}", config.verbose ? "enabled" : "disabled");
    spdlog::debug("Server logging level: {}", to_string_view(spdlog::get_level()).data());
}

Server::~Server() {
    lxc_manager->stop_all_sessions();
}

void Server::run() const noexcept {
    std::vector<std::thread*> threads(std::thread::hardware_concurrency());
    std::ranges::transform(threads,threads.begin(),[this](std::thread *thread) {
        return new std::thread([this]() {
            uWS::App().ws<PerSocketData>("/*", {
                .compression = uWS::SHARED_COMPRESSOR,
                .maxPayloadLength = MAX_PAYLOAD_LEN,
                .idleTimeout = config.server.timeout_sec,
                .maxBackpressure = MAX_BACKPRESSURE,
                .sendPingsAutomatically = false,
                .upgrade = nullptr,
                .open = on_open,
                .message = on_message,
                .drain = on_drain,
                .ping = on_ping,
                .pong = on_pong,
                .close = on_close
            }).listen(config.server.port, [this](const auto *listen_socket) {
                if (listen_socket) {
                    spdlog::info("Thread {} Server listening on port {}",
                        get_str_thread_id(),
                        config.server.port);
                } else {
                    spdlog::error("Thread {} failed to listen on port {}",
                        get_str_thread_id(),
                        config.server.port);
                }
            }).run();
        });
    });

    std::ranges::for_each(threads,[](std::thread *thread) {
        if (thread != nullptr) {
            thread->join();
        }
    });
}

void Server::on_open(WebSocket* ws) {
    const auto data = ws->getUserData();
    data->message_received_count = 0;
    data->message_queue = {};
    data->id = Uuid();
    spdlog::debug("Client connected: {} (ID: {:#016x})",
        ws->getRemoteAddressAsText(), data->id);
}

void Server::on_close(WebSocket *ws, int code, std::string_view message) {
    PerSocketData *data = ws->getUserData();
    spdlog::debug("Client disconnected: {} (ID: {:#016x}) with code {} and message: {}",
        ws->getRemoteAddressAsText(), data->id, code, message);
}

void Server::on_ping(WebSocket *ws, std::string_view message) {
    PerSocketData *data = ws->getUserData();
    data->message_received_count++;
    spdlog::debug("Received ping from client {} (ID: {:#016x}): {}",
        ws->getRemoteAddressAsText(), data->id, message);
    data->message_queue.emplace(std::string(message), uWS::OpCode::PONG);
    try_send(ws, data);
}

void Server::on_pong(WebSocket *ws, std::string_view message) {
    PerSocketData *data = ws->getUserData();
    data->message_received_count++;
    spdlog::debug("Received pong from client {} (ID: {:#016x}): {}",
        ws->getRemoteAddressAsText(), data->id, message);
}

void Server::on_message(WebSocket *ws, const std::string_view message, const uWS::OpCode op_code) {
    PerSocketData *data = ws->getUserData();
    data->message_received_count++;
    spdlog::debug("Received message from client {} (ID: {:#016x}): {}",
        ws->getRemoteAddressAsText(), data->id, message);

    switch (get_cmd(message)) {
        case Cmd::INIT: {
            if (lxc_manager->create_session(ws, data->id, DEFAULT_CONTAINER_CFG)) {
                spdlog::info("Session created for client {} (ID: {:#016x})",
                    ws->getRemoteAddressAsText(), data->id);
            } else {
                spdlog::error("Failed to create session for client {} (ID: {:#016x})",
                    ws->getRemoteAddressAsText(), data->id);
                ws->end(WS_STATUS_ERR, fmt::format("Failed to create session for client {}", data->id));
                ws->close();
            }
            break;
        }
        case Cmd::CLOSE: {
            lxc_manager->destroy_session(ws);
            ws->close();
            spdlog::info("Session closed for client {} (ID: {:#016x})",
                ws->getRemoteAddressAsText(), data->id);
            break;
        }
        case Cmd::MSG: {
            auto payload = get_msg_content(message);
            lxc_manager->write_to_session(ws, std::string(payload));
            break;
        }
        case Cmd::ERROR: {
            auto payload = get_msg_content(message);
            spdlog::error("Client {} received message with error: {}", data->id, payload);
            break;
        }
        default: {
            spdlog::warn("Unknown command received from client {} (ID: {:#016x}): {}",
                ws->getRemoteAddressAsText(), data->id, message);
        }
    }
}

void Server::on_drain(WebSocket *ws) {
    PerSocketData *data = ws->getUserData();
    spdlog::debug("Drain event for client {} (ID: {:#016x})",
        ws->getRemoteAddressAsText(), data->id);
    try_send(ws, data);
}

void Server::try_send(WebSocket *ws, PerSocketData *data) {
    if (ws->getBufferedAmount() < MAX_BACKPRESSURE) {
        while (!data->message_queue.empty() && ws->getBufferedAmount() < MAX_BACKPRESSURE) {
            if (const auto &[message, opCode] = data->message_queue.front(); ws->send(message, opCode)) {
                data->message_queue.pop();
            } else {
                spdlog::warn("Thread {} failed to send message: {}",
                    get_str_thread_id(),
                    message);
                break;
            }
        }
    } else {
        spdlog::warn("Thread {} backpressure limit reached, not sending messages",
            get_str_thread_id());
    }
}

Server::Cmd Server::get_cmd(const std::string_view& message) noexcept {
    if (message.size() < CMD_PREFIX_LEN) {
        return Cmd::ERROR;
    }

    uint16_t cmd_value = 0;
    auto result = std::from_chars(
            message.data(), message.data() + CMD_PREFIX_LEN, cmd_value);

    if (result.ec != std::errc{}) {
        return Cmd::ERROR;
    }

    switch (auto cmd = static_cast<Cmd>(cmd_value)) {
        case Cmd::MSG:
        case Cmd::INIT:
        case Cmd::CLOSE:
            return cmd;
        default:
            return Cmd::ERROR;
    }
}

std::string_view Server::get_msg_content(const std::string_view& message) noexcept {
    if (message.size() <= CMD_PREFIX_LEN) {
        return {};
    }
    return message.substr(CMD_PREFIX_LEN);
}

}