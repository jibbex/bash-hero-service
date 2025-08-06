#include "server.hpp"

#include <string>
#include <sstream>

#include "spdlog/spdlog.h"

namespace {

auto get_str_thread_id() {
    std::stringstream stream;
    stream << std::this_thread::get_id();
    return stream.str();
}

static UUIDv4::UUIDGenerator<std::mt19937_64> uuid_gen {};

}

namespace bash_hero {

Server::Server(const Config &config) noexcept: config {config} {}

void Server::run() const noexcept {
    std::vector<std::thread*> threads(std::thread::hardware_concurrency());
    std::ranges::transform(threads,threads.begin(),[this](std::thread *thread) {
        return new std::thread([this]() {
            uWS::App().ws<PerSocketData>("/*", {
                .compression = uWS::SHARED_COMPRESSOR,
                .maxPayloadLength = MAX_PAYLOAD_LEN,
                .idleTimeout = config.server.timeout_sec,
                .maxBackpressure = MAX_BACKPRESSURE,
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
    const auto id = uuid_gen.getUUID().str();
    data->message_received_count = 0;
    data->message_queue = {};
    std::ranges::copy(id, data->id.data());
    spdlog::debug("Client connected: {} (ID: {})",
        ws->getRemoteAddressAsText(), std::string_view(data->id));
}

void Server::on_close(WebSocket *ws, int code, std::string_view message) {
    PerSocketData *data = ws->getUserData();
    spdlog::debug("Client disconnected: {} (ID: {}) with code {} and message: {}",
        ws->getRemoteAddressAsText(), std::string_view(data->id), code, message);
}

void Server::on_ping(WebSocket *ws, std::string_view message) {
    PerSocketData *data = ws->getUserData();
    data->message_received_count++;
    spdlog::debug("Received ping from client {} (ID: {}): {}",
        ws->getRemoteAddressAsText(), std::string_view(data->id), message);
    data->message_queue.emplace(message, uWS::OpCode::PONG);
    try_send(ws, data);
}

void Server::on_pong(WebSocket *ws, std::string_view message) {
    PerSocketData *data = ws->getUserData();
    data->message_received_count++;
    spdlog::debug("Received pong from client {} (ID: {}): {}",
        ws->getRemoteAddressAsText(), std::string_view(data->id), message);
};

void Server::on_message(WebSocket *ws, const std::string_view message, const uWS::OpCode op_code) {
    PerSocketData *data = ws->getUserData();
    data->message_received_count++;
    spdlog::debug("Received message from client {} (ID: {}): {}",
        ws->getRemoteAddressAsText(), std::string_view(data->id), message);
    data->message_queue.push({message, op_code});
    try_send(ws, data);
}

void Server::on_drain(WebSocket *ws) {
    PerSocketData *data = ws->getUserData();
    spdlog::debug("Drain event for client {} (ID: {})",
        ws->getRemoteAddressAsText(), std::string_view(data->id));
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

}