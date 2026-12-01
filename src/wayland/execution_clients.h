#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>

#include <wayland-server-core.h>

namespace cutefish::wayland {

struct ExecutionIdentity {
    std::string application;
    std::string session;

    bool operator==(const ExecutionIdentity&) const = default;
};

// Identified clients are not privileged clients.
//
// Only the trusted host-side registration service may
// supply listeners and execution identities.
//
// This object must be destroyed before its wl_display.
class ExecutionClients {
public:
    explicit ExecutionClients(wl_display* display);
    ~ExecutionClients();

    ExecutionClients(const ExecutionClients&) = delete;
    ExecutionClients& operator=(const ExecutionClients&) = delete;

    // Takes ownership of fd, including on failure.
    bool addListener(ExecutionIdentity identity, int fd);

    bool closeExecution(std::string session);

    std::optional<ExecutionIdentity> identity(
        const wl_client* client
    ) const;

    void shutdown();

private:
    struct Endpoint;
    struct Client;

    static int listenerReady(
        int fd, uint32_t mask, void* data
    );

    static void clientDestroyed(
        wl_listener* listener, void* data
    );

    void adopt(const ExecutionIdentity& identity, int fd);

    wl_display* m_display;

    std::map<
        std::string,
        std::unique_ptr<Endpoint>
    > m_endpoints;

    std::map<
        const wl_client*,
        std::unique_ptr<Client>
    > m_clients;
};

} // namespace cutefish::wayland
