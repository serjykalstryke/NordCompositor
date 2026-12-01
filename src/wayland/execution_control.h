#pragma once

#include <map>
#include <memory>
#include <string>

#include <wayland-server-core.h>

#include "wayland/execution_clients.h"

namespace cutefish::wayland {

// Host-only registration channel.
//
// One control connection owns one execution registration.
// Disconnecting the control connection ends that execution.
//
// This is distinct from the privileged shell channel.
class ExecutionControl {
public:
    ExecutionControl(
        wl_display* display,
        ExecutionClients& clients
    );

    ~ExecutionControl();

    ExecutionControl(const ExecutionControl&) = delete;
    ExecutionControl& operator=(const ExecutionControl&) = delete;

    bool listen(
        const std::string& path,
        bool removeStale = false
    );

    // Borrows both descriptors for this send.
    bool sendFileDrop(
        const wl_client* client,
        const std::string& packet,
        int descriptor = -1
    );

    void shutdown();

private:
    struct Peer;

    static int acceptReady(
        int fd, uint32_t mask, void* data
    );

    static int peerReady(
        int fd, uint32_t mask, void* data
    );

    void closePeer(int fd);

    wl_display* m_display;
    ExecutionClients& m_clients;

    int m_fd = -1;
    wl_event_source* m_source = nullptr;
    std::string m_path;

    std::map<int, std::unique_ptr<Peer>> m_peers;
};

} // namespace cutefish::wayland
