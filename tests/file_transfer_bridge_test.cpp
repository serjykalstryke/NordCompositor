#include "wayland/execution_clients.h"
#include "wayland/execution_control.h"

#include <wayland-server-core.h>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <poll.h>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace nord::wayland;

static void require(bool condition, const std::string& message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static void writeAll(int descriptor, const std::string& payload)
{
    size_t offset = 0;

    while (offset < payload.size()) {
        const ssize_t written = write(
            descriptor,
            payload.data() + offset,
            payload.size() - offset
        );

        if (written < 0 && errno == EINTR)
            continue;

        require(written > 0, "Pipe write failed.");

        offset += static_cast<size_t>(written);
    }
}

static std::string readPipe(int descriptor)
{
    const auto deadline =
        std::chrono::steady_clock::now()
        + std::chrono::seconds(10);

    std::string payload;
    char buffer[4096];

    while (true) {
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()
            ).count();

        require(remaining > 0, "Pipe read timed out.");

        pollfd event {
            descriptor,
            POLLIN | POLLHUP,
            0
        };

        const int ready = poll(
            &event,
            1,
            static_cast<int>(std::min<long long>(remaining, 10000))
        );

        if (ready < 0 && errno == EINTR)
            continue;

        require(ready > 0, "Pipe read timed out.");

        const ssize_t count = read(
            descriptor,
            buffer,
            sizeof(buffer)
        );

        if (count == 0)
            return payload;

        if (count < 0 && errno == EINTR)
            continue;

        require(count > 0, "Pipe read failed.");

        payload.append(buffer, static_cast<size_t>(count));

        require(payload.size() <= 8192, "Unexpected pipe payload size.");
    }
}

static int connectWaylandClient(const std::string& path)
{
    sockaddr_un address {};

    require(
        path.size() < sizeof(address.sun_path),
        "Wayland socket path is too long."
    );

    address.sun_family = AF_UNIX;

    std::memcpy(
        address.sun_path,
        path.c_str(),
        path.size() + 1
    );

    const int descriptor = socket(
        AF_UNIX,
        SOCK_STREAM | SOCK_CLOEXEC,
        0
    );

    require(descriptor >= 0, "Cannot create Wayland client socket.");

    if (connect(
            descriptor,
            reinterpret_cast<sockaddr*>(&address),
            sizeof(address)
        ) != 0) {
        close(descriptor);
        throw std::runtime_error("Cannot connect to execution Wayland socket.");
    }

    return descriptor;
}

static wl_client* clientForIdentity(
    wl_display* display,
    const ExecutionClients& registry,
    const ExecutionIdentity& expected
)
{
    wl_client* client = nullptr;

    wl_client_for_each(
        client,
        wl_display_get_client_list(display)
    ) {
        const auto identity = registry.identity(client);

        if (identity && *identity == expected)
            return client;
    }

    return nullptr;
}

static void sendDrop(
    ExecutionControl& control,
    wl_client* client,
    const std::string& packet,
    int descriptor
)
{
    require(
        control.sendFileDrop(client, packet, descriptor),
        "ExecutionControl rejected file-drop delivery: " + packet
    );
}

static void sendPrepare(
    ExecutionControl& control,
    wl_client* client,
    const std::string& fileUri
)
{
    int descriptors[2];

    require(pipe2(descriptors, O_CLOEXEC) == 0, "Cannot create PREPARE pipe.");

    try {
        writeAll(descriptors[1], fileUri + "\r\n");
        close(descriptors[1]);
        descriptors[1] = -1;

        sendDrop(
            control,
            client,
            "NORD-FILE-PREPARE-1 17",
            descriptors[0]
        );

        close(descriptors[0]);
    } catch (...) {
        if (descriptors[0] >= 0)
            close(descriptors[0]);

        if (descriptors[1] >= 0)
            close(descriptors[1]);

        throw;
    }
}

static int sendRecipient(
    ExecutionControl& control,
    wl_client* client
)
{
    int descriptors[2];

    require(pipe2(descriptors, O_CLOEXEC) == 0, "Cannot create URI pipe.");

    try {
        sendDrop(
            control,
            client,
            "NORD-FILE-URI-1 17",
            descriptors[1]
        );

        close(descriptors[1]);

        return descriptors[0];
    } catch (...) {
        close(descriptors[0]);
        close(descriptors[1]);
        throw;
    }
}

static int sendAcknowledgement(
    ExecutionControl& control,
    wl_client* client
)
{
    int descriptors[2];

    require(pipe2(descriptors, O_CLOEXEC) == 0, "Cannot create COMMIT pipe.");

    try {
        sendDrop(
            control,
            client,
            "NORD-FILE-COMMIT-1 17",
            descriptors[1]
        );

        close(descriptors[1]);

        return descriptors[0];
    } catch (...) {
        close(descriptors[0]);
        close(descriptors[1]);
        throw;
    }
}

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "Expected execution control socket path.\n";
        return 2;
    }

    wl_display* display = wl_display_create();

    if (!display) {
        std::cerr << "Cannot create Wayland display.\n";
        return 1;
    }

    int result = 1;

    {
        ExecutionClients registry(display);
        ExecutionControl control(display, registry);

        int clientDescriptor = -1;
        int recipientDescriptor = -1;
        int acknowledgementDescriptor = -1;

        try {
            require(
                control.listen(argv[1]),
                "Cannot start ExecutionControl listener."
            );

            std::cout << "READY" << std::endl;

            auto* loop = wl_display_get_event_loop(display);

            // Keep dispatching the actual Wayland event loop
            // while Python performs execution registration.
            std::string endpoint;
            std::string application;
            std::string session;
            std::string sourceUri;
            std::string expectedUri;

            while (true) {
                require(
                    wl_event_loop_dispatch(loop, 50) == 0,
                    "Wayland event-loop dispatch failed."
                );

                pollfd input {
                    STDIN_FILENO,
                    POLLIN,
                    0
                };

                const int ready = poll(&input, 1, 0);

                require(ready >= 0, "Cannot poll bridge input.");

                if (ready == 0)
                    continue;

                require(
                    std::getline(std::cin, endpoint)
                    && std::getline(std::cin, application)
                    && std::getline(std::cin, session)
                    && std::getline(std::cin, sourceUri)
                    && std::getline(std::cin, expectedUri),
                    "Incomplete Python registration details."
                );

                break;
            }

            require(
                !endpoint.empty()
                && !application.empty()
                && !session.empty()
                && !sourceUri.empty()
                && !expectedUri.empty(),
                "Invalid registration details."
            );

            const ExecutionIdentity expected {
                application,
                session
            };

            // Connect a real Wayland client to the listener
            // transferred through the registration protocol.
            clientDescriptor = connectWaylandClient(endpoint);

            wl_client* client = nullptr;

            const auto deadline =
                std::chrono::steady_clock::now()
                + std::chrono::seconds(10);

            while (!client) {
                client = clientForIdentity(
                    display,
                    registry,
                    expected
                );

                if (client)
                    break;

                require(
                    std::chrono::steady_clock::now() < deadline,
                    "Registered Wayland client was not accepted."
                );

                require(
                    wl_event_loop_dispatch(loop, 20) == 0,
                    "Wayland client dispatch failed."
                );
            }

            std::cout << "Wayland execution identity established.\n";

            // Send the selected User Space file through the
            // actual compositor execution-control channel.
            sendPrepare(
                control,
                client,
                sourceUri
            );

            // Register a URI recipient before authorization.
            recipientDescriptor = sendRecipient(
                control,
                client
            );

            // Commit authorization through the actual
            // SCM_RIGHTS control protocol.
            acknowledgementDescriptor = sendAcknowledgement(
                control,
                client
            );

            const std::string acknowledgement = readPipe(
                acknowledgementDescriptor
            );

            require(
                acknowledgement == "1",
                "Python file-transfer authorization was rejected."
            );

            const std::string receivedUri = readPipe(
                recipientDescriptor
            );

            require(
                receivedUri == expectedUri + "\r\n",
                "Virtual User Space URI did not match the authorized target."
            );

            std::cout
                << "Python execution registration passed.\n"
                << "Wayland client identity association passed.\n"
                << "SCM_RIGHTS PREPARE delivery passed.\n"
                << "SCM_RIGHTS URI recipient delivery passed.\n"
                << "SCM_RIGHTS COMMIT authorization passed.\n"
                << "Virtual User Space URI delivery passed.\n"
                << "=== CROSS-PROCESS FILE TRANSFER PASSED ===\n";

            result = 0;

        } catch (const std::exception& error) {
            std::cerr << "Bridge integration failure: "
                      << error.what() << '\n';
        }

        if (acknowledgementDescriptor >= 0)
            close(acknowledgementDescriptor);

        if (recipientDescriptor >= 0)
            close(recipientDescriptor);

        if (clientDescriptor >= 0)
            close(clientDescriptor);

        control.shutdown();
        wl_display_destroy_clients(display);
    }

    wl_display_destroy(display);

    return result;
}
