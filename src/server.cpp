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

}

namespace bash_hero {

Server::Server(const Config &config) noexcept: config {config}, next_id {1} {
    on_open = [this](WebSocket *ws) {
        const auto& data = ws->getUserData();
        data->id = next_id++;
        data->message_received_count = 0;
        spdlog::debug("Client connected: {} (ID: {})",
            ws->getRemoteAddressAsText(), data->id);
    };
    on_message = [this](WebSocket *ws, const std::string_view message, uWS::OpCode opCode) {
        ws->send(message, opCode);
    };
    on_drain = [this](WebSocket *ws) {
        if (ws->getBufferedAmount() < MAX_BACKPRESSURE) {

        }
    };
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

void Server::try_send(WebSocket *ws, PerSocketData *data) const noexcept {
    if (ws->getBufferedAmount() < MAX_BACKPRESSURE) {
        while (!data->message_queue.empty() && ws->getBufferedAmount() < MAX_BACKPRESSURE) {
            if (const auto &msg = data->message_queue.front(); ws->send(msg.data, msg.opCode)) {
                data->message_queue.pop();
            } else {
                spdlog::warn("Thread {} failed to send message: {}",
                    get_str_thread_id(),
                    msg);
                break;
            }
        }
    } else {
        spdlog::warn("Thread {} backpressure limit reached, not sending messages",
            get_str_thread_id());
    }
}

}