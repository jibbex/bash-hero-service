#include "server.hpp"

#include <string>
#include <sstream>

#include "spdlog/spdlog.h"

namespace {

constexpr size_t MAX_PAYLOAD_LEN = 0x4000;
constexpr size_t MAX_BACKPRESSURE = 0x100000;

auto get_str_thread_id() {
    std::stringstream stream;
    stream << std::this_thread::get_id();
    return stream.str();
}

}

namespace bash_hero {

Server::Server(const Config &config) noexcept: config {config} {
    on_open = [this](uWS::WebSocket<false, true, PerSocketData> *ws) {
        ws->send("'HOLA");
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
                .message = [](auto *ws, std::string_view message, uWS::OpCode opCode) {
                    ws->send(message, opCode);
                },
                .drain = [](auto */*ws*/) {
                    /* Check getBufferedAmount here */
                },
                .ping = [](auto */*ws*/, std::string_view) {

                },
                .pong = [](auto */*ws*/, std::string_view) {

                },
                .close = [](auto */*ws*/, int /*code*/, std::string_view /*message*/) {

                }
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

}