#ifdef NDEBUG
#undef NDEBUG
#endif

#include "wayland/execution_clients.h"
#include "wayland/execution_control.h"

#include <cassert>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace nord::wayland;

static sockaddr_un addressFor(const std::string& path)
{
    sockaddr_un address {};

    address.sun_family = AF_UNIX;

    assert(path.size() < sizeof(address.sun_path));

    std::memcpy(
        address.sun_path,
        path.c_str(),
        path.size() + 1
    );

    return address;
}

static int listener(const std::string& path)
{
    const int fd = socket(
        AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0
    );

    assert(fd >= 0);

    auto address = addressFor(path);

    assert(bind(
        fd,
        reinterpret_cast<sockaddr*>(&address),
        sizeof(address)
    ) == 0);

    assert(listen(fd, 8) == 0);

    return fd;
}

static int connectClient(const std::string& path)
{
    const int fd = socket(
        AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0
    );

    assert(fd >= 0);

    auto address = addressFor(path);

    assert(connect(
        fd,
        reinterpret_cast<sockaddr*>(&address),
        sizeof(address)
    ) == 0);

    return fd;
}

static unsigned countIdentity(
    wl_display* display,
    const ExecutionClients& registry,
    const ExecutionIdentity& expected
)
{
    unsigned count = 0;

    wl_client* client = nullptr;

    wl_client_for_each(
        client, wl_display_get_client_list(display)
    ) {
        const auto identity = registry.identity(client);

        if (identity && *identity == expected)
            ++count;
    }

    return count;
}


static int connectControl(const std::string& path)
{
    const int fd = socket(
        AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0
    );

    assert(fd >= 0);

    auto address = addressFor(path);

    assert(connect(
        fd,
        reinterpret_cast<sockaddr*>(&address),
        sizeof(address)
    ) == 0);

    return fd;
}

static void registerExecution(
    int controlFd,
    const ExecutionIdentity& identity,
    int listenerFd
)
{
    std::string payload =
        "NORD-EXECUTION-1\n"
        + identity.application
        + "\n"
        + identity.session;

    iovec vector {
        payload.data(), payload.size()
    };

    union {
        char bytes[CMSG_SPACE(sizeof(int))];
        cmsghdr alignment;
    } control {};

    msghdr message {};

    message.msg_iov = &vector;
    message.msg_iovlen = 1;

    if (listenerFd >= 0) {
        message.msg_control = control.bytes;
        message.msg_controllen = sizeof(control.bytes);

        auto* header = CMSG_FIRSTHDR(&message);

        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));

        std::memcpy(
            CMSG_DATA(header),
            &listenerFd,
            sizeof(listenerFd)
        );
    }

    assert(sendmsg(
        controlFd, &message, MSG_NOSIGNAL
    ) == static_cast<ssize_t>(payload.size()));
}

static void dispatchControl(wl_display* display)
{
    auto* loop = wl_display_get_event_loop(display);

    for (int i = 0; i < 4; ++i)
        assert(wl_event_loop_dispatch(loop, 20) == 0);
}

static void expectAcknowledgement(int fd)
{
    char response = 0;

    assert(recv(
        fd, &response, 1, MSG_DONTWAIT
    ) == 1);

    assert(response == '1');
}

static void expectClosed(int fd)
{
    char response = 0;

    assert(recv(
        fd, &response, 1, MSG_DONTWAIT
    ) == 0);
}


static wl_client* clientForIdentity(
    wl_display* display,
    const ExecutionClients& registry,
    const ExecutionIdentity& expected
)
{
    wl_client* client = nullptr;

    wl_client_for_each(
        client, wl_display_get_client_list(display)
    ) {
        const auto identity = registry.identity(client);

        if (identity && *identity == expected)
            return client;
    }

    return nullptr;
}

static void testSendFileDropRouting()
{
    char directory[] = "/tmp/nord-file-drop-test-XXXXXX";
    assert(mkdtemp(directory));

    const std::string root(directory);
    const std::string controlPath = root + "/control";
    const std::string pathA = root + "/a";
    const std::string pathB = root + "/b";

    auto* display = wl_display_create();
    assert(display);

    {
        ExecutionClients registry(display);
        ExecutionControl control(display, registry);

        assert(control.listen(controlPath));

        const ExecutionIdentity a {
            "chatgpt", std::string(32, 'a')
        };

        const ExecutionIdentity b {
            "firefox", std::string(32, 'b')
        };

        const int listenA = listener(pathA);
        const int listenB = listener(pathB);

        const int controlA = connectControl(controlPath);
        const int controlB = connectControl(controlPath);

        registerExecution(controlA, a, listenA);
        registerExecution(controlB, b, listenB);

        dispatchControl(display);

        expectAcknowledgement(controlA);
        expectAcknowledgement(controlB);

        close(listenA);
        close(listenB);

        const int clientA = connectClient(pathA);
        const int clientB = connectClient(pathB);

        dispatchControl(display);

        auto* waylandA = clientForIdentity(
            display, registry, a
        );

        auto* waylandB = clientForIdentity(
            display, registry, b
        );

        assert(waylandA);
        assert(waylandB);

        int transferPipe[2];
        assert(pipe(transferPipe) == 0);

        const std::string contents =
            "Virtual User Space descriptor routing test.";

        assert(write(
            transferPipe[1],
            contents.data(),
            contents.size()
        ) == static_cast<ssize_t>(contents.size()));

        close(transferPipe[1]);

        const std::string packet =
            "NORD-FILE-PREPARE-1 17";

        assert(control.sendFileDrop(
            waylandA, packet, transferPipe[0]
        ));

        char received[256] {};

        iovec vector {
            received, sizeof(received)
        };

        union {
            char bytes[CMSG_SPACE(sizeof(int) * 4)];
            cmsghdr alignment;
        } ancillary {};

        msghdr message {};

        message.msg_iov = &vector;
        message.msg_iovlen = 1;
        message.msg_control = ancillary.bytes;
        message.msg_controllen = sizeof(ancillary.bytes);

        const ssize_t count = recvmsg(
            controlA, &message, MSG_DONTWAIT
        );

        assert(count == static_cast<ssize_t>(packet.size()));

        assert(std::string(
            received, static_cast<size_t>(count)
        ) == packet);

        assert(!(message.msg_flags & (
            MSG_TRUNC | MSG_CTRUNC
        )));

        int receivedDescriptor = -1;
        unsigned descriptorCount = 0;

        for (auto* header = CMSG_FIRSTHDR(&message);
             header;
             header = CMSG_NXTHDR(&message, header)) {

            assert(header->cmsg_level == SOL_SOCKET);
            assert(header->cmsg_type == SCM_RIGHTS);

            const size_t bytes =
                header->cmsg_len - CMSG_LEN(0);

            assert(bytes % sizeof(int) == 0);

            for (size_t i = 0; i < bytes / sizeof(int); ++i) {
                int descriptor = -1;

                std::memcpy(
                    &descriptor,
                    CMSG_DATA(header) + i * sizeof(int),
                    sizeof(descriptor)
                );

                ++descriptorCount;

                if (receivedDescriptor < 0)
                    receivedDescriptor = descriptor;
                else
                    close(descriptor);
            }
        }

        assert(descriptorCount == 1);
        assert(receivedDescriptor >= 0);

        char contentsReceived[256] {};

        const ssize_t bytesRead = read(
            receivedDescriptor,
            contentsReceived,
            sizeof(contentsReceived)
        );

        assert(bytesRead == static_cast<ssize_t>(contents.size()));

        assert(std::string(
            contentsReceived,
            static_cast<size_t>(bytesRead)
        ) == contents);

        close(receivedDescriptor);
        close(transferPipe[0]);

        // The other execution must receive nothing.
        char unexpected = 0;
        errno = 0;

        assert(recv(
            controlB,
            &unexpected,
            1,
            MSG_DONTWAIT
        ) == -1);

        assert(errno == EAGAIN || errno == EWOULDBLOCK);

        close(controlA);
        close(controlB);
        close(clientA);
        close(clientB);

        dispatchControl(display);

        control.shutdown();
    }

    wl_display_destroy(display);

    unlink(pathA.c_str());
    unlink(pathB.c_str());

    assert(rmdir(directory) == 0);

    std::cout
        << "Execution-scoped file-drop packet routing passed.\n"
        << "SCM_RIGHTS descriptor transfer passed.\n"
        << "Cross-execution isolation passed.\n"
        << "=== FILE DROP ROUTING TESTS PASSED ===\n";
}

static void testControlChannel()
{
    char directory[] = "/tmp/nord-control-test-XXXXXX";

    assert(mkdtemp(directory));

    const std::string root(directory);
    const std::string path = root + "/control";
    const std::string pathA = root + "/a";
    const std::string pathB = root + "/b";

    auto* display = wl_display_create();

    assert(display);

    {
        ExecutionClients registry(display);

        ExecutionControl control(display, registry);

        assert(control.listen(path));

        const ExecutionIdentity a {
            "chatgpt", std::string(32, 'a')
        };

        const ExecutionIdentity b {
            "firefox", std::string(32, 'b')
        };

        const ExecutionIdentity invalid {
            "../untrusted", std::string(32, 'c')
        };

        const int listenA = listener(pathA);
        const int listenB = listener(pathB);

        const int controlA = connectControl(path);
        const int controlB = connectControl(path);

        registerExecution(controlA, a, listenA);
        registerExecution(controlB, b, listenB);

        dispatchControl(display);

        expectAcknowledgement(controlA);
        expectAcknowledgement(controlB);

        std::cout << "Descriptor registration passed.\n";

        const int duplicate = connectControl(path);

        registerExecution(
            duplicate,
            {"other", std::string(32, 'd')},
            listenA
        );

        dispatchControl(display);
        expectClosed(duplicate);
        close(duplicate);

        std::cout << "Duplicate listener rejected.\n";

        const int malformed = connectControl(path);

        registerExecution(
            malformed, invalid, listenA
        );

        dispatchControl(display);
        expectClosed(malformed);
        close(malformed);

        const int missing = connectControl(path);

        registerExecution(missing, a, -1);

        dispatchControl(display);
        expectClosed(missing);
        close(missing);

        std::cout << "Malformed registration rejected.\n";

        close(listenA);
        close(listenB);

        const int clientA = connectClient(pathA);
        const int clientB = connectClient(pathB);

        dispatchControl(display);

        assert(countIdentity(display, registry, a) == 1);
        assert(countIdentity(display, registry, b) == 1);

        close(controlA);

        dispatchControl(display);

        assert(countIdentity(display, registry, a) == 0);
        assert(countIdentity(display, registry, b) == 1);

        std::cout << "Launcher disconnect closed execution.\n";
        std::cout << "Unrelated execution preserved.\n";

        close(controlB);

        dispatchControl(display);

        assert(countIdentity(display, registry, b) == 0);

        close(clientA);
        close(clientB);

        control.shutdown();
    }

    wl_display_destroy(display);

    unlink(pathA.c_str());
    unlink(pathB.c_str());

    assert(rmdir(directory) == 0);

    std::cout << "=== EXECUTION CONTROL TESTS PASSED ===\n";
}

int main()
{
    testControlChannel();
    testSendFileDropRouting();

    char directory[] = "/tmp/nord-execution-test-XXXXXX";

    assert(mkdtemp(directory));

    const std::string pathA =
        std::string(directory) + "/a";

    const std::string pathB =
        std::string(directory) + "/b";

    wl_display* display = wl_display_create();

    assert(display);

    {
        ExecutionClients registry(display);

        const ExecutionIdentity a {
            "chatgpt", std::string(32, 'a')
        };

        const ExecutionIdentity b {
            "chatgpt", std::string(32, 'b')
        };

        const int listenA = listener(pathA);
        const int listenB = listener(pathB);

        assert(registry.addListener(a, listenA));
        assert(registry.addListener(b, listenB));

        assert(!registry.addListener(a, dup(listenA)));

        assert(!registry.addListener(
            {"../untrusted", std::string(32, 'c')},
            dup(listenA)
        ));

        std::cout << "Invalid identities rejected.\n";

        int publicPair[2];

        assert(socketpair(
            AF_UNIX,
            SOCK_STREAM | SOCK_CLOEXEC,
            0,
            publicPair
        ) == 0);

        wl_client* publicClient = wl_client_create(
            display, publicPair[0]
        );

        assert(publicClient);
        assert(!registry.identity(publicClient));

        const int clientA1 = connectClient(pathA);
        const int clientA2 = connectClient(pathA);
        const int clientB = connectClient(pathB);

        auto* loop = wl_display_get_event_loop(display);

        assert(wl_event_loop_dispatch(loop, 100) == 0);

        assert(countIdentity(display, registry, a) == 2);
        assert(countIdentity(display, registry, b) == 1);

        std::cout << "Multiple connections identified.\n";
        std::cout << "Execution identities separated.\n";
        std::cout << "Public client remains unidentified.\n";

        close(clientA1);

        assert(wl_event_loop_dispatch(loop, 100) == 0);
        assert(countIdentity(display, registry, a) == 1);

        std::cout << "Disconnected client identity removed.\n";

        assert(registry.closeExecution(a.session));

        assert(countIdentity(display, registry, a) == 0);
        assert(countIdentity(display, registry, b) == 1);

        assert(!registry.identity(publicClient));

        std::cout << "Execution-specific disconnection passed.\n";

        registry.shutdown();

        assert(countIdentity(display, registry, b) == 0);
        assert(!registry.identity(publicClient));

        wl_client_destroy(publicClient);

        close(publicPair[1]);
        close(clientA2);
        close(clientB);
    }

    wl_display_destroy(display);

    unlink(pathA.c_str());
    unlink(pathB.c_str());
    rmdir(directory);

    std::cout << "=== EXECUTION CONNECTION TESTS PASSED ===\n";
}
