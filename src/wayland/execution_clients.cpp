#include "wayland/execution_clients.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <regex>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace cutefish::wayland {

struct ExecutionClients::Endpoint {
    ExecutionClients* owner;
    ExecutionIdentity identity;
    int fd = -1;
    wl_event_source* source = nullptr;

    ~Endpoint()
    {
        if (source)
            wl_event_source_remove(source);

        if (fd >= 0)
            close(fd);
    }
};

struct ExecutionClients::Client {
    struct DestroyListener {
        wl_listener listener {};
        Client* connection = nullptr;
    };

    ExecutionClients* owner;
    ExecutionIdentity identity;
    wl_client* client;
    DestroyListener destroy;
};

ExecutionClients::ExecutionClients(wl_display* display)
    : m_display(display)
{
}

ExecutionClients::~ExecutionClients()
{
    shutdown();
}

bool ExecutionClients::addListener(
    ExecutionIdentity identity, int fd
)
{
    auto endpoint = std::make_unique<Endpoint>();

    endpoint->owner = this;
    endpoint->identity = std::move(identity);
    endpoint->fd = fd;

    const auto& id = endpoint->identity;

    static const std::regex applicationPattern(
        "[A-Za-z0-9][A-Za-z0-9._-]{0,199}"
    );

    static const std::regex sessionPattern(
        "[a-f0-9]{32}"
    );

    if (!m_display || fd < 0
        || !std::regex_match(id.application, applicationPattern)
        || !std::regex_match(id.session, sessionPattern)
        || m_endpoints.contains(id.session))
        return false;

    struct stat incoming {};

    if (fstat(fd, &incoming) != 0)
        return false;

    for (const auto& entry : m_endpoints) {
        struct stat existing {};

        if (fstat(entry.second->fd, &existing) != 0)
            return false;

        if (existing.st_dev == incoming.st_dev
            && existing.st_ino == incoming.st_ino)
            return false;
    }

    sockaddr_un address {};
    socklen_t addressLength = sizeof(address);

    int accepting = 0;
    socklen_t acceptingLength = sizeof(accepting);

    int type = 0;
    socklen_t typeLength = sizeof(type);

    if (getsockname(
            fd,
            reinterpret_cast<sockaddr*>(&address),
            &addressLength
        ) != 0
        || address.sun_family != AF_UNIX
        || address.sun_path[0] == '\0'
        || getsockopt(
            fd, SOL_SOCKET, SO_ACCEPTCONN,
            &accepting, &acceptingLength
        ) != 0
        || !accepting
        || getsockopt(
            fd, SOL_SOCKET, SO_TYPE,
            &type, &typeLength
        ) != 0
        || type != SOCK_STREAM)
        return false;

    const int flags = fcntl(fd, F_GETFL);

    if (flags < 0
        || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0
        || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0)
        return false;

    endpoint->source = wl_event_loop_add_fd(
        wl_display_get_event_loop(m_display),
        fd,
        WL_EVENT_READABLE,
        &ExecutionClients::listenerReady,
        endpoint.get()
    );

    if (!endpoint->source)
        return false;

    const auto session = id.session;

    m_endpoints.emplace(
        session, std::move(endpoint)
    );

    return true;
}

int ExecutionClients::listenerReady(
    int fd, uint32_t mask, void* data
)
{
    auto* endpoint = static_cast<Endpoint*>(data);

    if (mask & (WL_EVENT_ERROR | WL_EVENT_HANGUP)) {
        endpoint->owner->closeExecution(
            endpoint->identity.session
        );
        return 0;
    }

    // Limit each dispatch to avoid starving compositor work.
    for (int i = 0; i < 32; ++i) {
        const int connection = accept4(
            fd, nullptr, nullptr,
            SOCK_CLOEXEC | SOCK_NONBLOCK
        );

        if (connection < 0) {
            if (errno == EINTR)
                continue;

            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                endpoint->owner->closeExecution(
                    endpoint->identity.session
                );
            }

            break;
        }

        struct ucred credentials {};
        socklen_t length = sizeof(credentials);

        if (getsockopt(
                connection, SOL_SOCKET, SO_PEERCRED,
                &credentials, &length
            ) != 0
            || credentials.uid != geteuid()) {
            close(connection);
            continue;
        }

        endpoint->owner->adopt(
            endpoint->identity, connection
        );
    }

    return 0;
}

void ExecutionClients::adopt(
    const ExecutionIdentity& identity, int fd
)
{
    wl_client* client = wl_client_create(m_display, fd);

    if (!client) {
        close(fd);
        return;
    }

    auto connection = std::make_unique<Client>();

    connection->owner = this;
    connection->identity = identity;
    connection->client = client;

    connection->destroy.connection = connection.get();
    connection->destroy.listener.notify =
        &ExecutionClients::clientDestroyed;

    auto* listener = &connection->destroy.listener;

    m_clients.emplace(client, std::move(connection));

    wl_client_add_destroy_listener(client, listener);
}

void ExecutionClients::clientDestroyed(
    wl_listener* listener, void*
)
{
    auto* connection =
        reinterpret_cast<Client::DestroyListener*>(
            listener
        )->connection;

    auto* owner = connection->owner;
    auto* client = connection->client;

    wl_list_remove(&listener->link);

    owner->m_clients.erase(client);
}

std::optional<ExecutionIdentity>
ExecutionClients::identity(const wl_client* client) const
{
    const auto found = m_clients.find(client);

    if (found == m_clients.end())
        return std::nullopt;

    return found->second->identity;
}

bool ExecutionClients::closeExecution(std::string session)
{
    if (!m_endpoints.erase(session))
        return false;

    // Closing an execution also disconnects its existing
    // clients, not merely its listening socket.
    while (true) {
        auto found = std::find_if(
            m_clients.begin(), m_clients.end(),
            [&session](const auto& entry) {
                return entry.second->identity.session
                    == session;
            }
        );

        if (found == m_clients.end())
            break;

        wl_client_destroy(found->second->client);
    }

    return true;
}

void ExecutionClients::shutdown()
{
    while (!m_endpoints.empty())
        closeExecution(m_endpoints.begin()->first);

    m_display = nullptr;
}

} // namespace cutefish::wayland
