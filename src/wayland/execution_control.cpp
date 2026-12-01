#include "wayland/execution_control.h"

#include <cerrno>
#include <cstring>
#include <string_view>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace cutefish::wayland {

struct ExecutionControl::Peer {
    ExecutionControl* owner;
    int fd;
    wl_event_source* source = nullptr;
    std::string session;

    ~Peer()
    {
        if (source)
            wl_event_source_remove(source);

        close(fd);
    }
};

ExecutionControl::ExecutionControl(
    wl_display* display,
    ExecutionClients& clients
)
    : m_display(display)
    , m_clients(clients)
{
}

ExecutionControl::~ExecutionControl()
{
    shutdown();
}

bool ExecutionControl::listen(
    const std::string& path,
    bool removeStale
)
{
    sockaddr_un address {};

    if (!m_display || m_fd >= 0
        || path.empty()
        || path.front() != '/'
        || path.size() >= sizeof(address.sun_path))
        return false;

    // The control endpoint must be inside a private
    // host runtime directory.
    const auto parent = path.substr(
        0, path.rfind('/')
    );

    struct stat info {};

    if (lstat(parent.c_str(), &info) != 0
        || !S_ISDIR(info.st_mode)
        || info.st_uid != geteuid()
        || (info.st_mode & 0077))
        return false;

    if (lstat(path.c_str(), &info) == 0) {
        if (!removeStale
            || !S_ISSOCK(info.st_mode)
            || info.st_uid != geteuid()
            || unlink(path.c_str()) != 0)
            return false;
    } else if (errno != ENOENT) {
        return false;
    }

    address.sun_family = AF_UNIX;

    std::memcpy(
        address.sun_path,
        path.c_str(),
        path.size() + 1
    );

    m_fd = socket(
        AF_UNIX,
        SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK,
        0
    );

    if (m_fd < 0)
        return false;

    if (bind(
            m_fd,
            reinterpret_cast<sockaddr*>(&address),
            sizeof(address)
        ) != 0) {
        shutdown();
        return false;
    }

    m_path = path;

    if (chmod(path.c_str(), 0600) != 0
        || ::listen(m_fd, 32) != 0) {
        shutdown();
        return false;
    }

    m_source = wl_event_loop_add_fd(
        wl_display_get_event_loop(m_display),
        m_fd,
        WL_EVENT_READABLE,
        &ExecutionControl::acceptReady,
        this
    );

    if (!m_source) {
        shutdown();
        return false;
    }

    return true;
}

int ExecutionControl::acceptReady(
    int fd, uint32_t mask, void* data
)
{
    auto* self = static_cast<ExecutionControl*>(data);

    if (mask & (WL_EVENT_ERROR | WL_EVENT_HANGUP)) {
        self->shutdown();
        return 0;
    }

    for (int i = 0; i < 16; ++i) {
        const int connection = accept4(
            fd, nullptr, nullptr,
            SOCK_CLOEXEC | SOCK_NONBLOCK
        );

        if (connection < 0)
            break;

        struct ucred credentials {};
        socklen_t length = sizeof(credentials);

        if (self->m_peers.size() >= 256
            || getsockopt(
                connection,
                SOL_SOCKET, SO_PEERCRED,
                &credentials, &length
            ) != 0
            || credentials.uid != geteuid()) {
            close(connection);
            continue;
        }

        auto peer = std::make_unique<Peer>();

        peer->owner = self;
        peer->fd = connection;

        peer->source = wl_event_loop_add_fd(
            wl_display_get_event_loop(self->m_display),
            connection,
            WL_EVENT_READABLE,
            &ExecutionControl::peerReady,
            peer.get()
        );

        if (!peer->source)
            continue;

        self->m_peers.emplace(
            connection, std::move(peer)
        );
    }

    return 0;
}

int ExecutionControl::peerReady(
    int fd, uint32_t mask, void* data
)
{
    auto* peer = static_cast<Peer*>(data);
    auto* self = peer->owner;

    if (mask & (WL_EVENT_ERROR | WL_EVENT_HANGUP)) {
        self->closePeer(fd);
        return 0;
    }

    char payload[512] {};

    iovec vector {
        payload, sizeof(payload)
    };

    union {
        char bytes[CMSG_SPACE(sizeof(int) * 4)];
        cmsghdr alignment;
    } control {};

    msghdr message {};

    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = control.bytes;
    message.msg_controllen = sizeof(control.bytes);

    const ssize_t received = recvmsg(
        fd, &message, MSG_CMSG_CLOEXEC
    );

    if (received < 0) {
        if (errno == EAGAIN
            || errno == EWOULDBLOCK
            || errno == EINTR)
            return 0;

        self->closePeer(fd);
        return 0;
    }

    int listener = -1;
    unsigned count = 0;

    for (auto* header = CMSG_FIRSTHDR(&message);
         header;
         header = CMSG_NXTHDR(&message, header)) {

        if (header->cmsg_level != SOL_SOCKET
            || header->cmsg_type != SCM_RIGHTS
            || header->cmsg_len < CMSG_LEN(0))
            continue;

        const auto number =
            (header->cmsg_len - CMSG_LEN(0))
            / sizeof(int);

        for (size_t i = 0; i < number; ++i) {
            int descriptor = -1;

            std::memcpy(
                &descriptor,
                CMSG_DATA(header) + i * sizeof(int),
                sizeof(descriptor)
            );

            if (++count == 1)
                listener = descriptor;
            else
                close(descriptor);
        }
    }

    auto reject = [&] {
        if (listener >= 0)
            close(listener);

        self->closePeer(fd);
        return 0;
    };

    // Exactly one registration and one listener
    // per control connection.
    if (received == 0
        || !peer->session.empty()
        || count != 1
        || listener < 0
        || (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)))
        return reject();

    std::string_view packet(
        payload, static_cast<size_t>(received)
    );

    constexpr std::string_view prefix =
        "NORD-EXECUTION-1\n";

    if (!packet.starts_with(prefix))
        return reject();

    packet.remove_prefix(prefix.size());

    const auto separator = packet.find('\n');

    if (separator == std::string_view::npos)
        return reject();

    ExecutionIdentity identity {
        std::string(packet.substr(0, separator)),
        std::string(packet.substr(separator + 1))
    };

    // Ownership of the descriptor passes to the registry.
    const int descriptor = listener;
    listener = -1;

    if (!self->m_clients.addListener(
            identity, descriptor
        ))
        return reject();

    peer->session = identity.session;

    const char acknowledgement = '1';

    if (send(
            fd, &acknowledgement, 1, MSG_NOSIGNAL
        ) != 1) {
        self->closePeer(fd);
        return 0;
    }

    return 0;
}

bool ExecutionControl::sendFileDrop(
    const wl_client* client,
    const std::string& packet,
    int descriptor
)
{
    const auto identity = m_clients.identity(client);

    if (!identity)
        return false;

    for (const auto& entry : m_peers) {
        if (entry.second->session != identity->session)
            continue;

        iovec vector {
            const_cast<char*>(packet.data()),
            packet.size()
        };

        union {
            char bytes[CMSG_SPACE(sizeof(int))];
            cmsghdr alignment;
        } control {};

        msghdr message {};

        message.msg_iov = &vector;
        message.msg_iovlen = 1;

        if (descriptor >= 0) {
            message.msg_control = control.bytes;
            message.msg_controllen = sizeof(control.bytes);

            auto* header = CMSG_FIRSTHDR(&message);

            header->cmsg_level = SOL_SOCKET;
            header->cmsg_type = SCM_RIGHTS;
            header->cmsg_len = CMSG_LEN(sizeof(int));

            std::memcpy(
                CMSG_DATA(header),
                &descriptor,
                sizeof(descriptor)
            );
        }

        return sendmsg(
            entry.first, &message,
            MSG_NOSIGNAL | MSG_DONTWAIT
        ) == static_cast<ssize_t>(packet.size());
    }

    return false;
}

void ExecutionControl::closePeer(int fd)
{
    const auto found = m_peers.find(fd);

    if (found == m_peers.end())
        return;

    const auto session = found->second->session;

    m_peers.erase(found);

    if (!session.empty())
        m_clients.closeExecution(session);
}

void ExecutionControl::shutdown()
{
    while (!m_peers.empty())
        closePeer(m_peers.begin()->first);

    if (m_source) {
        wl_event_source_remove(m_source);
        m_source = nullptr;
    }

    if (m_fd >= 0) {
        close(m_fd);
        m_fd = -1;
    }

    if (!m_path.empty()) {
        unlink(m_path.c_str());
        m_path.clear();
    }
}

} // namespace cutefish::wayland
