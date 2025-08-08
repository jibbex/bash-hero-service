#pragma once

#include <string>
#include <string_view>
#include <array>
#include "uuid_v4.h"
#include "App.h"
#include "fmt/core.h"


namespace bash_hero {

// Forward declarations
struct PerSocketData;

/**
 * \typedef WebSocket
 * \brief Alias for the uWS WebSocket type with specific template parameters.
 */
using WebSocket = uWS::WebSocket<false, true, PerSocketData>;

/**
 * \typedef SessionId
 * \brief Type alias for session identifiers.
 */
using SessionId = size_t;

static UUIDv4::UUIDGenerator<std::mt19937_64> uuid_gen {};

/**
 * \class Uuid
 * \brief Lightweight wrapper for UUIDv4::UUID providing convenient operator overloads.
 *
 * The Uuid class encapsulates a UUIDv4::UUID object and provides implicit conversions
 * to commonly used types such as std::string, std::string_view, and size_t. This allows
 * seamless integration of UUIDs in various contexts like hashing, logging, or serialization.
 */
class Uuid final {
    UUIDv4::UUID uuid_; ///< The underlying UUID object.

public:
    /**
     * \brief Default constructor that generates a new UUID.
     *
     * This constructor uses a thread-local UUID generator to create a new UUIDv4::UUID.
     */
    Uuid() : uuid_(std::move(uuid_gen.getUUID())) {}
    /**
     * \brief Constructs a Uuid object by copying a UUIDv4::UUID.
     * \param uuid The UUIDv4::UUID to copy.
     */
    explicit Uuid(const UUIDv4::UUID& uuid) : uuid_(uuid) {}

    /**
     * \brief Constructs a Uuid object by moving a UUIDv4::UUID.
     * \param uuid The UUIDv4::UUID to move.
     */
    explicit Uuid(UUIDv4::UUID&& uuid) : uuid_(std::move(uuid)) {}

    /**
     * \brief Implicitly converts the Uuid to a std::string.
     * \return The string representation of the UUID.
     */
    operator std::string() const {
        return uuid_.str();
    }

    /**
     * \brief Implicitly converts the Uuid to a std::string_view.
     * \return A string view of the UUID.
     *
     * Note: Uses a thread-local cache to store the string representation.
     */
    operator std::string_view() const {
        thread_local std::string str_cache;
        str_cache = uuid_.str();
        return str_cache;
    }

    /**
     * \brief Implicitly converts the Uuid to a size_t for hashing.
     * \return A hash value derived from the UUID's string representation.
     */
    operator size_t() const {
        return uuid_.hash();
    }

    /**
     * \brief Provides access to the underlying UUIDv4::UUID object.
     * \return A const reference to the UUIDv4::UUID.
     */
    [[nodiscard]] const UUIDv4::UUID& get() const { return uuid_; }

    /**
     * \brief Sets the UUID to a new value.
     * \param uuid The new UUIDv4::UUID to set.
     */
    void set(UUIDv4::UUID&& uuid) { uuid_ = uuid; }

    /**
     * \brief Returns the string representation of the UUID.
     * \return The UUID as a std::string.
     */
    [[nodiscard]] std::string str() const { return uuid_.str(); }
};


} // namespace bash_hero