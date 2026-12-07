// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <linux/input-event-codes.h>

#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

#include "clipboard_test_util.h"
#include "wayland/execution_clients.h"
#include "wayland/execution_control.h"
#include "cursor/cursor.h"
#include "fake_renderer.h"
#include "input/drag.h"
#include "input/input_manager.h"
#include "scene/surface_node.h"
#include "shm_test_util.h"
#include "wayland/privileged_client.h"
#include "wm/window_manager.h"

using namespace clipboard_test;


namespace {

using nord::wayland::ExecutionIdentity;

static sockaddr_un unixAddress(const std::string& path)
{
    sockaddr_un address {};

    address.sun_family = AF_UNIX;

    if (path.size() >= sizeof(address.sun_path))
        throw std::runtime_error("Unix socket path is too long.");

    std::memcpy(
        address.sun_path,
        path.c_str(),
        path.size() + 1
    );

    return address;
}

static int createUnixListener(const std::string& path)
{
    const int fd = socket(
        AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0
    );

    if (fd < 0)
        return -1;

    const auto address = unixAddress(path);

    if (bind(
            fd,
            reinterpret_cast<const sockaddr*>(&address),
            sizeof(address)
        ) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -1;
    }

    return fd;
}

static int connectUnix(const std::string& path, int type)
{
    const int fd = socket(
        AF_UNIX, type | SOCK_CLOEXEC, 0
    );

    if (fd < 0)
        return -1;

    const auto address = unixAddress(path);

    if (connect(
            fd,
            reinterpret_cast<const sockaddr*>(&address),
            sizeof(address)
        ) != 0) {
        close(fd);
        return -1;
    }

    return fd;
}

static bool sendExecutionRegistration(
    int fd,
    const ExecutionIdentity& identity,
    int listenerFd
)
{
    const std::string payload =
        "NORD-EXECUTION-1\n"
        + identity.application + "\n"
        + identity.session;

    iovec vector {
        const_cast<char*>(payload.data()),
        payload.size()
    };

    union {
        char bytes[CMSG_SPACE(sizeof(int))];
        cmsghdr alignment;
    } ancillary {};

    msghdr message {};

    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = ancillary.bytes;
    message.msg_controllen = sizeof(ancillary.bytes);

    auto* header = CMSG_FIRSTHDR(&message);

    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(int));

    std::memcpy(
        CMSG_DATA(header),
        &listenerFd,
        sizeof(listenerFd)
    );

    return sendmsg(
        fd, &message, MSG_NOSIGNAL
    ) == static_cast<ssize_t>(payload.size());
}

struct ControlPacket {
    std::string packet;
    std::vector<int> descriptors;
};

static bool tryReceiveControl(int fd, ControlPacket& result)
{
    char payload[256] {};

    union {
        char bytes[CMSG_SPACE(sizeof(int) * 4)];
        cmsghdr alignment;
    } ancillary {};

    iovec vector {
        payload, sizeof(payload)
    };

    msghdr message {};

    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    message.msg_control = ancillary.bytes;
    message.msg_controllen = sizeof(ancillary.bytes);

    const ssize_t received = recvmsg(
        fd,
        &message,
        MSG_DONTWAIT | MSG_CMSG_CLOEXEC
    );

    if (received <= 0 ||
        (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)))
        return false;

    result.packet.assign(
        payload, static_cast<size_t>(received)
    );

    for (auto* header = CMSG_FIRSTHDR(&message);
         header;
         header = CMSG_NXTHDR(&message, header)) {

        if (header->cmsg_level != SOL_SOCKET ||
            header->cmsg_type != SCM_RIGHTS ||
            header->cmsg_len < CMSG_LEN(0))
            continue;

        const size_t bytes =
            header->cmsg_len - CMSG_LEN(0);

        for (size_t offset = 0;
             offset + sizeof(int) <= bytes;
             offset += sizeof(int)) {
            int descriptor = -1;

            std::memcpy(
                &descriptor,
                CMSG_DATA(header) + offset,
                sizeof(descriptor)
            );

            result.descriptors.push_back(descriptor);
        }
    }

    return true;
}

static std::string readDescriptor(Harness& h, int fd)
{
    const int flags = fcntl(fd, F_GETFL);

    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        ADD_FAILURE() << "Could not make transferred descriptor nonblocking.";
        close(fd);
        return {};
    }

    std::string result;

    const bool completed = h.until([&] {
        char buffer[4096];

        const ssize_t count = read(fd, buffer, sizeof(buffer));

        if (count > 0) {
            result.append(buffer, static_cast<size_t>(count));
            return false;
        }

        if (count == 0)
            return true;

        if (errno == EINTR ||
            errno == EAGAIN ||
            errno == EWOULDBLOCK)
            return false;

        ADD_FAILURE() << "Transferred descriptor read failed: "
                      << strerror(errno);

        return true;
    });

    EXPECT_TRUE(completed);
    close(fd);

    return result;
}

static bool writeDescriptor(int fd, const std::string& payload)
{
    size_t offset = 0;

    while (offset < payload.size()) {
        const ssize_t count = write(
            fd,
            payload.data() + offset,
            payload.size() - offset
        );

        if (count < 0 && errno == EINTR)
            continue;

        if (count <= 0)
            return false;

        offset += static_cast<size_t>(count);
    }

    return true;
}

static wl_client* findExecutionClient(
    Harness& h,
    const ExecutionIdentity& identity
)
{
    wl_client* client = nullptr;

    wl_client_for_each(
        client,
        wl_display_get_client_list(h.server.display())
    ) {
        const auto current =
            h.server.executionClients()->identity(client);

        if (current && *current == identity)
            return client;
    }

    return nullptr;
}

static Client* addExecutionClient(
    Harness& h,
    const std::string& path,
    const ExecutionIdentity& identity
)
{
    const int fd = connectUnix(path, SOCK_STREAM);

    if (fd < 0)
        return nullptr;

    wl_client* serverClient = nullptr;

    const bool accepted = h.until([&] {
        serverClient = findExecutionClient(h, identity);
        return serverClient != nullptr;
    });

    if (!accepted) {
        close(fd);
        return nullptr;
    }

    return &h.addRegisteredClient(fd, serverClient);
}

static wl_data_source* startFileDrag(
    Harness& h,
    Client& source,
    const std::string& uri
)
{
    h.focus(source);
    h.seat.onPointerMotion({}, {10, 10});
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    h.sync(source);

    auto* dataSource = source.source({
        {"text/uri-list", uri}
    });

    if (source.version >= 3)
        wl_data_source_set_actions(dataSource, 1);

    wl_data_device_start_drag(
        source.devices.front(),
        dataSource,
        source.surface,
        nullptr,
        source.buttonSerial
    );

    h.sync(source);

    EXPECT_TRUE(h.seat.drag()->active());

    return dataSource;
}

compositor::Surface *map(Harness &h, Client &c, int x)
{
    auto *resource = wl_client_get_object(c.serverClient,
                                          wl_proxy_get_id(reinterpret_cast<wl_proxy *>(c.surface)));
    auto *surface = wayland::surfaceFromResource(resource);
    auto pool = testsupport::makePool(100 * 100 * 4);
    auto buffer =
            pool->createBuffer(base::Size(100, 100), 0, 400, render::PixelFormat::Bgra8888,
                               nullptr);
    surface->attach(buffer, {});
    surface->commit();
    surface->reparentNode(h.compositor.surfaceContainer());
    surface->setPosition({x, 0});
    return surface;
}

wl_data_source *start(Harness &h, Client &a, uint32_t actions = 3, bool nullSource = false)
{
    h.focus(a);
    h.seat.onPointerMotion({}, {10, 10});
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    h.sync(a);
    auto *source = nullSource ? nullptr
                              : a.source({{"text/plain", "drag bytes"},
                                          {"application/x-test", std::string(131072, 'x')}});
    if (source && a.version >= 3)
        wl_data_source_set_actions(source, actions);
    wl_data_device_start_drag(a.devices.front(), source, a.surface, nullptr, a.buttonSerial);
    h.sync(a);
    EXPECT_TRUE(h.seat.drag()->active());
    return source;
}

void accept(Harness &h, Client &b, uint32_t actions = 3, uint32_t preferred = 2)
{
    ASSERT_NE(nullptr, b.dragOffer);
    wl_data_offer_accept(b.dragOffer, b.dragSerial, "text/plain");
    if (b.version >= 3)
        wl_data_offer_set_actions(b.dragOffer, actions, preferred);
    h.sync(b);
}

} // namespace

TEST(DndProtocol, CrossClientDropRetainsOfferUntilFinishAndDoesNotChangeClipboard)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    h.publish(a, {{"text/plain", "clipboard"}});
    const auto generation = h.seat.selection()->generation();
    start(h, a);
    auto *old = a.dragOffer;
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    EXPECT_EQ("", h.receive(a, old, "text/plain"));
    accept(h, b);
    h.sync(a);
    EXPECT_EQ(2u, b.dragAction);
    EXPECT_EQ(2u, a.sourceAction);
    EXPECT_EQ("drag bytes", h.receive(b, b.dragOffer, "text/plain"));
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
    h.sync(b);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
    EXPECT_EQ(1u, b.drops);
    EXPECT_EQ(1u, a.performed);
    EXPECT_EQ(0u, a.finished);
    EXPECT_EQ(std::string(131072, 'x'), h.receive(b, b.dragOffer, "application/x-test"));
    wl_data_offer_finish(b.dragOffer);
    h.sync(b);
    h.sync(a);
    EXPECT_EQ(1u, a.finished);
    EXPECT_EQ(0u, a.cancelled);
    EXPECT_EQ(generation, h.seat.selection()->generation());
}


TEST(DndProtocol, ExecutionRegisteredFileDropWaitsForAuthorization)
{
    Harness h;

    char directory[] = "/tmp/nord-mediated-dnd-XXXXXX";
    ASSERT_NE(nullptr, mkdtemp(directory));

    const std::string root(directory);
    const std::string controlPath = root + "/control";
    const std::string appPath = root + "/application";

    struct Cleanup {
        nord::wayland::Server& server;
        std::string appPath;
        std::string root;

        int controlFd = -1;
        int listenerFd = -1;
        int preparedFd = -1;
        int uriFd = -1;
        int acknowledgementFd = -1;
        int recipientReadFd = -1;

        ~Cleanup()
        {
            auto closeDescriptor = [](int& fd) {
                if (fd >= 0) {
                    close(fd);
                    fd = -1;
                }
            };

            closeDescriptor(recipientReadFd);
            closeDescriptor(acknowledgementFd);
            closeDescriptor(uriFd);
            closeDescriptor(preparedFd);
            closeDescriptor(listenerFd);
            closeDescriptor(controlFd);

            if (server.executionControl())
                server.executionControl()->shutdown();

            unlink(appPath.c_str());
            rmdir(root.c_str());
        }
    } cleanup {h.server, appPath, root};

    ASSERT_NE(nullptr, h.server.executionControl());
    ASSERT_TRUE(
        h.server.executionControl()->listen(controlPath)
    );

    cleanup.controlFd = connectUnix(
        controlPath, SOCK_SEQPACKET
    );

    ASSERT_GE(cleanup.controlFd, 0);

    cleanup.listenerFd = createUnixListener(appPath);

    ASSERT_GE(cleanup.listenerFd, 0);

    const ExecutionIdentity identity {
        "nord-file-drop-test",
        std::string(32, 'a')
    };

    ASSERT_TRUE(sendExecutionRegistration(
        cleanup.controlFd,
        identity,
        cleanup.listenerFd
    ));

    close(cleanup.listenerFd);
    cleanup.listenerFd = -1;

    char acknowledgement = 0;

    ASSERT_TRUE(h.until([&] {
        return recv(
            cleanup.controlFd,
            &acknowledgement,
            1,
            MSG_DONTWAIT
        ) == 1;
    }));

    ASSERT_EQ('1', acknowledgement);

    auto& sourceClient = h.addClient();

    Client* destination = addExecutionClient(
        h, appPath, identity
    );

    ASSERT_NE(nullptr, destination);

    map(h, sourceClient, 0);
    map(h, *destination, 150);

    const std::string sourceUri =
        "file:///home/nord/Documents/report.txt\r\n";

    ASSERT_NE(nullptr, startFileDrag(
        h, sourceClient, sourceUri
    ));

    // Entering the registered execution prepares the
    // transfer but must not authorize it.
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(*destination);

    ControlPacket prepare;

    ASSERT_TRUE(h.until([&] {
        return tryReceiveControl(
            cleanup.controlFd, prepare
        );
    }));

    const std::string preparePrefix =
        "NORD-FILE-PREPARE-1 ";

    ASSERT_TRUE(prepare.packet.starts_with(preparePrefix));

    const std::string token =
        prepare.packet.substr(preparePrefix.size());

    ASSERT_FALSE(token.empty());
    ASSERT_EQ(1u, prepare.descriptors.size());

    cleanup.preparedFd = prepare.descriptors.front();

    EXPECT_EQ(
        sourceUri,
        readDescriptor(h, cleanup.preparedFd)
    );

    cleanup.preparedFd = -1;

    ASSERT_NE(nullptr, destination->dragOffer);

    wl_data_offer_accept(
        destination->dragOffer,
        destination->dragSerial,
        "text/uri-list"
    );

    wl_data_offer_set_actions(
        destination->dragOffer, 1, 1
    );

    h.sync(*destination);

    // Requesting the URI during hover must not expose
    // the authorized User Space resource yet.
    int recipient[2];

    ASSERT_EQ(
        0,
        pipe2(
            recipient,
            O_CLOEXEC | O_NONBLOCK
        )
    );

    cleanup.recipientReadFd = recipient[0];

    wl_data_offer_receive(
        destination->dragOffer,
        "text/uri-list",
        recipient[1]
    );

    close(recipient[1]);

    h.sync(*destination);

    ControlPacket uriRequest;

    ASSERT_TRUE(h.until([&] {
        return tryReceiveControl(
            cleanup.controlFd, uriRequest
        );
    }));

    EXPECT_EQ(
        "NORD-FILE-URI-1 " + token,
        uriRequest.packet
    );

    ASSERT_EQ(1u, uriRequest.descriptors.size());

    cleanup.uriFd = uriRequest.descriptors.front();

    char unexpected = 0;
    errno = 0;

    EXPECT_EQ(
        -1,
        read(cleanup.recipientReadFd, &unexpected, 1)
    );

    EXPECT_TRUE(
        errno == EAGAIN || errno == EWOULDBLOCK
    );

    // A real drop initiates the authorization commit.
    h.seat.onPointerButton(
        {}, {160, 10}, BTN_LEFT, false
    );

    ControlPacket commit;

    ASSERT_TRUE(h.until([&] {
        return tryReceiveControl(
            cleanup.controlFd, commit
        );
    }));

    EXPECT_EQ(
        "NORD-FILE-COMMIT-1 " + token,
        commit.packet
    );

    ASSERT_EQ(1u, commit.descriptors.size());

    cleanup.acknowledgementFd =
        commit.descriptors.front();

    // Simulate the User API worker completing authorization,
    // publishing the resource, and acknowledging the commit.
    const std::string authorizedUri =
        "file:///run/nord/user-space/Session/"
        "0123456789abcdef0123456789abcdef/report.txt\r\n";

    ASSERT_TRUE(writeDescriptor(
        cleanup.uriFd, authorizedUri
    ));

    close(cleanup.uriFd);
    cleanup.uriFd = -1;

    ASSERT_TRUE(writeDescriptor(
        cleanup.acknowledgementFd, "1"
    ));

    close(cleanup.acknowledgementFd);
    cleanup.acknowledgementFd = -1;

    EXPECT_EQ(
        authorizedUri,
        readDescriptor(h, cleanup.recipientReadFd)
    );

    cleanup.recipientReadFd = -1;

    // The compositor must not notify the destination of
    // the drop until the authorization acknowledgement.
    ASSERT_TRUE(h.until([&] {
        return destination->drops == 1;
    }));

    EXPECT_FALSE(h.seat.drag()->active());

    wl_data_offer_finish(destination->dragOffer);

    h.sync(*destination);
    h.sync(sourceClient);

    EXPECT_EQ(1u, sourceClient.performed);
    EXPECT_EQ(1u, sourceClient.finished);
    EXPECT_EQ(0u, sourceClient.cancelled);
}

TEST(DndProtocol, ViewportDestinationKeepsDragCoordinatesSurfaceLocal)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    auto *target = map(h, b, 150);
    target->setCrop(base::RectF(25, 10, 50, 50));
    target->setViewport(base::Size(200, 100));
    target->commit();
    start(h, a);
    h.seat.onPointerMotion({}, {250, 50});
    h.sync(b);
    EXPECT_EQ(b.dragEnterPosition, nord::base::PointF(100, 50));
    h.seat.onPointerMotion({}, {275.5, 60.25});
    h.sync(b);
    EXPECT_EQ(b.dragMotionPosition, nord::base::PointF(125.5, 60.25));
    h.seat.onKey({}, KEY_ESC, true);
}

TEST(DndProtocol, LegacyClientsFinishOnOfferDestruction)
{
    for (uint32_t version : {1u, 2u}) {
        Harness h;
        auto &a = h.addClient();
        auto &b = h.addClient(true, version);
        map(h, a, 0);
        map(h, b, 150);
        start(h, a);
        h.seat.onPointerMotion({}, {160, 10});
        h.sync(b);
        accept(h, b);
        h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
        h.sync(b);
        EXPECT_EQ(1u, b.drops);
        EXPECT_EQ("drag bytes", h.receive(b, b.dragOffer, "text/plain"));
        wl_data_offer_destroy(b.dragOffer);
        std::erase(b.offers, b.dragOffer);
        h.sync(b);
        h.sync(a);
        EXPECT_EQ(1u, a.finished);
        EXPECT_EQ(0u, a.cancelled);
    }
}

TEST(DndProtocol, EscapeRejectedActionsAndDestroyedOfferCancel)
{
    for (int kind = 0; kind < 4; ++kind) {
        Harness h;
        auto &a = h.addClient();
        auto &b = h.addClient();
        map(h, a, 0);
        map(h, b, 150);
        start(h, a, 1);
        h.seat.onPointerMotion({}, {160, 10});
        h.sync(b);
        accept(h, b, kind == 1 ? 2 : 1, kind == 1 ? 2 : 1);
        if (kind == 0) {
            h.seat.onKey({}, KEY_ESC, true);
            h.seat.onKey({}, KEY_ESC, false);
        } else if (kind == 2) {
            wl_data_offer_destroy(b.dragOffer);
            std::erase(b.offers, b.dragOffer);
            h.sync(b);
        } else if (kind == 3) {
            wl_surface_destroy(b.surface);
            b.surface = nullptr;
            h.sync(b);
        }
        h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
        h.sync(a);
        h.sync(b);
        EXPECT_FALSE(h.seat.drag()->active());
        EXPECT_EQ(1u, a.cancelled);
        EXPECT_EQ(0u, b.drops);
        EXPECT_EQ(input::NoButton, h.seat.pressedButtons());
    }
}

TEST(DndProtocol, NullSourceIsRestrictedToOriginClient)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    start(h, a, 0, true);
    EXPECT_NE(a.events.end(), std::find(a.events.begin(), a.events.end(), "drag-enter"));
    EXPECT_EQ(nullptr, a.dragOffer);
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    EXPECT_EQ(b.events.end(), std::find(b.events.begin(), b.events.end(), "drag-enter"));
    h.seat.onPointerMotion({}, {10, 10});
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, false);
    h.sync(a);
    EXPECT_EQ(1u, a.drops);
    EXPECT_EQ(0u, b.drops);
}

TEST(DndProtocol, ReleasedAndOtherClientsSerialsCannotStartDrag)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    start(h, a);
    const auto oldSerial = a.buttonSerial;
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, false);
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, true);
    h.sync(b);
    auto *source = a.source({{"text/plain", "invalid"}});
    wl_data_device_start_drag(a.devices.front(), source, a.surface, nullptr, b.buttonSerial);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    source = a.source({{"text/plain", "stale"}});
    wl_data_device_start_drag(a.devices.front(), source, a.surface, nullptr, oldSerial);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
}

TEST(DndProtocol, AskResolvesAfterDropAndModifiersSelectAmongSharedActions)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    start(h, a, 7);
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    accept(h, b, 7, 2);
    h.seat.onKey({}, KEY_LEFTCTRL, true);
    h.sync(b);
    EXPECT_EQ(1u, b.dragAction);
    h.seat.onKey({}, KEY_LEFTCTRL, false);
    h.sync(b);
    EXPECT_EQ(2u, b.dragAction);
    wl_data_offer_set_actions(b.dragOffer, 7, 4);
    h.sync(b);
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
    h.sync(b);
    EXPECT_EQ(1u, b.drops);
    EXPECT_EQ(4u, b.dragAction);
    wl_data_offer_set_actions(b.dragOffer, 3, 2);
    wl_data_offer_finish(b.dragOffer);
    h.sync(b);
    h.sync(a);
    EXPECT_EQ(2u, a.sourceAction);
    EXPECT_EQ(1u, a.finished);
    EXPECT_EQ(0u, a.cancelled);
}

TEST(DndProtocol, ModifiersPickAmongTheDestinationsActionsUnderBothConventions)
{
    for (const auto convention : {input::ShortcutConvention::Pc, input::ShortcutConvention::Command}) {
        const bool command = convention == input::ShortcutConvention::Command;
        const uint32_t copyKey = command ? KEY_LEFTALT : KEY_LEFTCTRL;
        const uint32_t moveKey = command ? KEY_LEFTMETA : KEY_LEFTSHIFT;
        Harness h;
        h.seat.setShortcutConvention(convention);
        auto &a = h.addClient();
        auto &b = h.addClient();
        map(h, a, 0);
        map(h, b, 150);
        start(h, a, 7);
        h.seat.onPointerMotion({}, {160, 10});
        h.sync(b);

        accept(h, b, 3, 1);
        EXPECT_EQ(1u, b.dragAction);
        h.seat.onKey({}, moveKey, true);
        h.sync(b);
        EXPECT_EQ(2u, b.dragAction);
        h.seat.onKey({}, moveKey, false);
        h.sync(b);
        EXPECT_EQ(1u, b.dragAction);

        accept(h, b, 3, 2);
        EXPECT_EQ(2u, b.dragAction);
        h.seat.onKey({}, copyKey, true);
        h.sync(b);
        EXPECT_EQ(1u, b.dragAction);
        h.sync(a);
        EXPECT_EQ(1u, a.sourceAction);

        accept(h, b, 2, 2);
        EXPECT_EQ(2u, b.dragAction);
        h.seat.onKey({}, copyKey, false);
        h.seat.onKey({}, KEY_ESC, true);
        h.seat.onKey({}, KEY_ESC, false);
        h.sync(a);
        EXPECT_EQ(1u, a.cancelled);
    }
}

TEST(DndProtocol, SourceOriginAndDestinationDeviceDestructionUnwindTransfers)
{
    for (int kind = 0; kind < 4; ++kind) {
        Harness h;
        auto &a = h.addClient();
        auto &b = h.addClient();
        map(h, a, 0);
        map(h, b, 150);
        auto *source = start(h, a);
        h.seat.onPointerMotion({}, {160, 10});
        h.sync(b);
        accept(h, b);
        if (kind == 3)
            h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
        if (kind == 0) {
            wl_data_source_destroy(source);
            std::erase(a.sources, source);
            h.sync(a);
        } else if (kind == 1) {
            wl_surface_destroy(a.surface);
            a.surface = nullptr;
            h.sync(a);
        } else {
            wl_data_device_release(b.devices.back());
            b.devices.pop_back();
            h.sync(b);
        }
        h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
        h.sync(a);
        EXPECT_FALSE(h.seat.drag()->active());
        EXPECT_EQ(kind == 0 ? 0u : 1u, a.cancelled);
        EXPECT_EQ("", h.receive(b, b.dragOffer, "text/plain"));
        EXPECT_FALSE(h.seat.cursorOverride());
    }
}

TEST(DndProtocol, DragIconTracksCommittedOffsetAndDetachesOnCancellation)
{
    Harness h;
    scene::Node icons("icons");
    h.seat.setDragIconContainer(&icons);
    scene::Node cursors("cursors");
    auto *clientCursors =
            cursors.addChild(std::make_unique<scene::Node>("client-cursors"));
    h.seat.setCursorContainer(clientCursors);
    cursor::Cursor cursor(h.seat, cursors);
    auto &a = h.addClient();
    map(h, a, 0);
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    h.sync(a);
    auto *icon = wl_compositor_create_surface(a.compositor);
    auto *source = a.source({{"text/plain", "icon"}});
    wl_data_source_set_actions(source, 1);
    wl_data_device_start_drag(a.devices.front(), source, a.surface, icon, a.buttonSerial);
    h.sync(a);
    auto *surface = wayland::surfaceFromResource(wl_client_get_object(
            a.serverClient, wl_proxy_get_id(reinterpret_cast<wl_proxy *>(icon))));
    ASSERT_TRUE(surface->hasRole());
    EXPECT_EQ(&icons, surface->node()->parent());
    auto pool = testsupport::makePool(32 * 32 * 4);
    auto buffer = pool->createBuffer({32, 32}, 0, 128, render::PixelFormat::Bgra8888, nullptr);
    surface->attach(buffer, {-7, -9});
    surface->commit();
    EXPECT_FALSE(clientCursors->isEffectivelyVisible());
    EXPECT_TRUE(surface->node()->isEffectivelyVisible());
    EXPECT_EQ(base::Point(3, 1), surface->position());
    h.seat.onPointerMotion({}, {70, 60});
    EXPECT_EQ(base::Point(63, 51), surface->position());
    EXPECT_EQ(h.seat.drag()->origin(), h.seat.drag()->target());
    h.seat.onKey({}, KEY_ESC, true);
    EXPECT_EQ(nullptr, surface->node()->parent());
    EXPECT_FALSE(surface->hasRole());
    EXPECT_FALSE(h.seat.cursorOverride());
    wl_surface_destroy(icon);
    h.seat.setDragIconContainer(nullptr);
    h.seat.setCursorContainer(nullptr);
}

TEST(DndProtocol, ADragIconLetGoShrinksAndFadesOutWhereItWas)
{
    Harness h;
    scene::Node icons("icons");
    h.seat.setDragIconContainer(&icons);
    auto &a = h.addClient();
    map(h, a, 0);
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    h.sync(a);
    auto *icon = wl_compositor_create_surface(a.compositor);
    auto *source = a.source({{"text/plain", "icon"}});
    wl_data_source_set_actions(source, 1);
    wl_data_device_start_drag(a.devices.front(), source, a.surface, icon, a.buttonSerial);
    h.sync(a);
    auto *surface = wayland::surfaceFromResource(wl_client_get_object(
            a.serverClient, wl_proxy_get_id(reinterpret_cast<wl_proxy *>(icon))));
    auto pool = testsupport::makePool(40 * 40 * 4);
    auto buffer = pool->createBuffer({40, 40}, 0, 160, render::PixelFormat::Bgra8888, nullptr);
    surface->attach(buffer, {-20, -20});
    surface->commit();
    const std::vector<uint8_t> pixels(40 * 40 * 4, 0xff);
    auto texture = std::make_shared<testsupport::FakeTexture>(base::Size(40, 40), pixels.data(), 160,
                                                              render::PixelFormat::Bgra8888);
    surface->node()->setTexture(texture);
    h.seat.onPointerMotion({}, {60, 60});
    EXPECT_EQ(base::Rect(40, 40, 40, 40), surface->node()->geometry());

    input::DragController *drag = h.seat.drag();
    h.seat.onPointerMotion({}, {70, 60});

    drag->setVanishesOnDrop(true);
    h.seat.onPointerButton({}, {70, 60}, BTN_LEFT, false);
    EXPECT_FALSE(drag->active());
    ASSERT_TRUE(drag->isVanishing());
    ASSERT_EQ(1u, icons.children().size());
    scene::Node *vanishing = icons.children().front();
    EXPECT_EQ(base::Rect(50, 40, 40, 40), vanishing->geometry());
    h.compositor.frameStarted(1000);
    h.compositor.frameStarted(1050);
    const base::Rect shrinking = vanishing->geometry();
    EXPECT_LT(shrinking.width(), 40);
    EXPECT_EQ(base::Point(70, 60), shrinking.center());
    EXPECT_LT(static_cast<scene::SurfaceNode *>(vanishing)->alpha(), 1.0f);
    h.compositor.frameStarted(1200);
    EXPECT_FALSE(drag->isVanishing());
    EXPECT_TRUE(icons.children().empty());
    wl_surface_destroy(icon);
    h.seat.setDragIconContainer(nullptr);
}

TEST(DndProtocol, ViewportDragIconPreservesOffsetsAndSampling)
{
    Harness h;
    scene::Node icons("icons");
    h.seat.setDragIconContainer(&icons);
    scene::Node cursors("cursors");
    auto *clientCursors =
            cursors.addChild(std::make_unique<scene::Node>("client-cursors"));
    h.seat.setCursorContainer(clientCursors);
    cursor::Cursor cursor(h.seat, cursors);
    auto &a = h.addClient();
    map(h, a, 0);
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    h.sync(a);
    auto *icon = wl_compositor_create_surface(a.compositor);
    auto *source = a.source({{"text/plain", "icon"}});
    wl_data_source_set_actions(source, 1);
    wl_data_device_start_drag(a.devices.front(), source, a.surface, icon, a.buttonSerial);
    h.sync(a);
    auto *surface = wayland::surfaceFromResource(wl_client_get_object(
            a.serverClient, wl_proxy_get_id(reinterpret_cast<wl_proxy *>(icon))));
    ASSERT_TRUE(surface->hasRole());
    EXPECT_EQ(&icons, surface->node()->parent());
    auto pool = testsupport::makePool(32 * 32 * 4);
    auto buffer = pool->createBuffer({32, 32}, 0, 128, render::PixelFormat::Bgra8888, nullptr);
    surface->attach(buffer, {-7, -9});
    surface->setCrop(base::RectF(4, 8, 16, 16));
    surface->setViewport(base::Size(48, 24));
    surface->commit();
    EXPECT_EQ(surface->contentSize(), base::Size(48, 24));
    EXPECT_EQ(surface->surfaceToBuffer().map(base::PointF()), base::PointF(4, 8));
    EXPECT_FALSE(clientCursors->isEffectivelyVisible());
    EXPECT_TRUE(surface->node()->isEffectivelyVisible());
    EXPECT_EQ(base::Point(3, 1), surface->position());
    h.seat.onPointerMotion({}, {70, 60});
    EXPECT_EQ(base::Point(63, 51), surface->position());
    EXPECT_EQ(h.seat.drag()->origin(), h.seat.drag()->target());
    h.seat.onKey({}, KEY_ESC, true);
    EXPECT_EQ(nullptr, surface->node()->parent());
    EXPECT_FALSE(surface->hasRole());
    EXPECT_FALSE(h.seat.cursorOverride());
    wl_surface_destroy(icon);
    h.seat.setDragIconContainer(nullptr);
    h.seat.setCursorContainer(nullptr);
}

TEST(DndProtocol, FinishBeforeDropAndRequestsAfterFinishAreErrors)
{
    for (bool before : {true, false}) {
        Harness h;
        auto &a = h.addClient();
        auto &b = h.addClient();
        map(h, a, 0);
        map(h, b, 150);
        start(h, a);
        h.seat.onPointerMotion({}, {160, 10});
        h.sync(b);
        accept(h, b);
        if (!before) {
            h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
            h.sync(b);
            wl_data_offer_finish(b.dragOffer);
            h.sync(b);
            wl_data_offer_accept(b.dragOffer, b.dragSerial, "text/plain");
        } else {
            wl_data_offer_finish(b.dragOffer);
        }
        b.expectError = true;
        ASSERT_TRUE(h.until([&] {
            return wl_display_get_error(b.display) != 0;
        }));
        const wl_interface *interface = nullptr;
        uint32_t id;
        EXPECT_EQ(before ? WL_DATA_OFFER_ERROR_INVALID_FINISH : WL_DATA_OFFER_ERROR_INVALID_OFFER,
                  wl_display_get_protocol_error(b.display, &interface, &id));
    }
}

TEST(DndProtocol, KeysHeldBeforeDragReceiveTheirReleaseButDragKeysStaySuppressed)
{
    for (bool throughManager : {true, false}) {
        Harness h;
        auto &a = h.addClient();
        map(h, a, 0);
        h.focus(a);
        input::InputManager manager(&h.seat);
        const auto key = [&](uint32_t code, bool pressed) {
            if (throughManager)
                manager.onKey({}, code, pressed);
            else
                h.seat.onKey({}, code, pressed);
        };
        key(KEY_LEFTSHIFT, true);
        h.sync(a);
        start(h, a);
        key(KEY_LEFTSHIFT, false);
        key(KEY_LEFTALT, true);
        key(KEY_LEFTALT, false);
        key(KEY_ESC, true);
        key(KEY_ESC, false);
        h.sync(a);
        EXPECT_EQ((std::vector<std::pair<uint32_t, bool>> {{KEY_LEFTSHIFT, true},
                                                           {KEY_LEFTSHIFT, false}}),
                  a.keyEvents);
        EXPECT_FALSE(h.seat.drag()->active());
    }
}

TEST(DndProtocol, InertSecondDeviceDoesNotOverrideAcceptedOfferOnModifierChange)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    b.addDevice();
    h.sync(b);
    map(h, a, 0);
    map(h, b, 150);
    start(h, a);
    const auto before = b.offers.size();
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    ASSERT_EQ(before + 2, b.offers.size());
    auto *first = b.offers[before];
    wl_data_offer_accept(first, b.dragSerial, "text/plain");
    wl_data_offer_set_actions(first, 3, 2);
    h.sync(b);
    h.seat.onKey({}, KEY_LEFTCTRL, true);
    h.sync(a);
    EXPECT_EQ(1u, a.sourceAction);
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
    h.sync(b);
    EXPECT_EQ(1u, b.drops);
    EXPECT_EQ("drag bytes", h.receive(b, first, "text/plain"));
    wl_data_offer_finish(first);
    h.sync(b);
    h.sync(a);
    EXPECT_EQ(1u, a.finished);
}

TEST(DndProtocol, ATouchDragFollowsTheFingerAndDropsWhereItIsLifted)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    a.getTouch();
    h.sync(a);
    h.seat.onTouchDown({}, 1, {10, 10});
    h.seat.onTouchFrame();
    h.sync(a);
    ASSERT_NE(0u, a.touchSerial);

    auto *source = a.source({{"text/plain", "drag bytes"}});
    wl_data_source_set_actions(source, 3);
    wl_data_device_start_drag(a.devices.front(), source, a.surface, nullptr, a.touchSerial);
    h.sync(a);
    ASSERT_TRUE(h.seat.drag()->active());
    EXPECT_EQ(std::optional<int32_t>(1), h.seat.drag()->touchId());
    EXPECT_EQ(1u, a.touchCancels);

    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    EXPECT_EQ(nullptr, b.dragOffer);

    h.seat.onTouchMotion({}, 1, {160, 10});
    h.sync(b);
    accept(h, b);
    h.sync(a);
    h.seat.onTouchUp({}, 1);
    h.sync(b);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
    EXPECT_EQ(1u, b.drops);
    EXPECT_EQ(1u, a.performed);
    wl_data_offer_finish(b.dragOffer);
    h.sync(b);
    h.sync(a);
    EXPECT_EQ(1u, a.finished);
}

TEST(DndProtocol, ALiftedFingerCannotStartADrag)
{
    Harness h;
    auto &a = h.addClient();
    map(h, a, 0);
    a.getTouch();
    h.sync(a);
    h.seat.onTouchDown({}, 1, {10, 10});
    h.seat.onTouchUp({}, 1);
    h.seat.onTouchFrame();
    h.sync(a);
    ASSERT_NE(0u, a.touchSerial);

    a.source({{"text/plain", "drag bytes"}});
    wl_data_device_start_drag(a.devices.front(), a.sources.back(), a.surface, nullptr,
                              a.touchSerial);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
    EXPECT_EQ(1u, a.cancelled);
}

TEST(DndProtocol, AnIconThatAlreadyHasARoleIsAProtocolError)
{
    Harness h;
    auto &a = h.addClient();
    map(h, a, 0);
    h.focus(a);
    h.seat.onPointerMotion({}, {10, 10});
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    h.sync(a);
    auto *icon = wl_compositor_create_surface(a.compositor);
    h.sync(a);
    wayland::surfaceFromResource(
            wl_client_get_object(a.serverClient, wl_proxy_get_id(reinterpret_cast<wl_proxy *>(icon))))
            ->setHasRole(true);
    auto *source = a.source({{"text/plain", "icon"}});
    wl_data_device_start_drag(a.devices.front(), source, a.surface, icon, a.buttonSerial);
    a.expectError = true;
    ASSERT_TRUE(h.until([&] {
        return wl_display_get_error(a.display) != 0;
    }));
    const wl_interface *interface = nullptr;
    uint32_t id = 0;
    EXPECT_EQ(uint32_t(WL_DATA_DEVICE_ERROR_ROLE),
              wl_display_get_protocol_error(a.display, &interface, &id));
    ASSERT_NE(nullptr, interface);
    EXPECT_STREQ("wl_data_device", interface->name);
    EXPECT_FALSE(h.seat.drag()->active());
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, false);
    wl_surface_destroy(icon);
}

TEST(DndProtocol, AnUnmappedOriginCancelsTheDrag)
{
    Harness h;
    auto &a = h.addClient();
    map(h, a, 0);
    h.focus(a);
    h.seat.onPointerMotion({}, {10, 10});
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, true);
    h.sync(a);
    auto *origin = wl_compositor_create_surface(a.compositor);
    auto *source = a.source({{"text/plain", "origin"}});
    wl_data_device_start_drag(a.devices.front(), source, origin, nullptr, a.buttonSerial);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
    EXPECT_EQ(1u, a.cancelled);
    EXPECT_FALSE(h.seat.cursorOverride());

    source = a.source({{"text/plain", "window"}});
    wl_data_device_start_drag(a.devices.front(), source, a.surface, nullptr, a.buttonSerial);
    h.sync(a);
    EXPECT_TRUE(h.seat.drag()->active());
    h.seat.onKey({}, KEY_ESC, true);
    h.seat.onKey({}, KEY_ESC, false);
    h.seat.onPointerButton({}, {10, 10}, BTN_LEFT, false);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
    wl_surface_destroy(origin);
}

TEST(DndProtocol, AnOfferDestroyedAfterTheDropWithoutFinishCancelsTheSource)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    start(h, a);
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    accept(h, b);
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
    h.sync(b);
    ASSERT_EQ(1u, b.drops);
    wl_data_offer_destroy(b.dragOffer);
    std::erase(b.offers, b.dragOffer);
    b.dragOffer = nullptr;
    h.sync(b);
    h.sync(a);
    EXPECT_EQ(0u, a.finished);
    EXPECT_EQ(1u, a.cancelled);
    EXPECT_FALSE(h.seat.drag()->active());
    EXPECT_FALSE(h.seat.cursorOverride());
}

TEST(DndProtocol, FinishingAfterTheSourceWentAwayIsNoError)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    auto *source = start(h, a);
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    accept(h, b);
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
    h.sync(b);
    h.sync(a);
    ASSERT_EQ(1u, b.drops);
    ASSERT_EQ(1u, a.performed);
    wl_data_source_destroy(source);
    std::erase(a.sources, source);
    h.sync(a);
    EXPECT_EQ("", h.receive(b, b.dragOffer, "text/plain"));
    wl_data_offer_finish(b.dragOffer);
    h.sync(b);
    EXPECT_EQ(0, wl_display_get_error(b.display));
}

TEST(DndProtocol, ADestinationFinishingAsTheDropArrivesLetsTheSourceHearTheDropFirst)
{
    Harness h;
    auto &a = h.addClient();
    auto &b = h.addClient();
    map(h, a, 0);
    map(h, b, 150);
    start(h, a);
    h.seat.onPointerMotion({}, {160, 10});
    h.sync(b);
    accept(h, b);
    const auto finishOnDrop =
            h.seat.drag()->dropped.connect([](input::DragOffer *offer) { EXPECT_TRUE(offer->finish()); });
    a.events.clear();
    h.seat.onPointerButton({}, {160, 10}, BTN_LEFT, false);
    h.sync(a);
    std::erase_if(a.events, [](const std::string &event) { return !event.starts_with("dnd-"); });
    EXPECT_EQ((std::vector<std::string> {"dnd-drop-performed", "dnd-finished"}), a.events);
    EXPECT_EQ(0u, a.cancelled);
    EXPECT_FALSE(h.seat.drag()->active());
}

TEST(DndProtocol, PointerFocusLeavesForTheDragAndReturnsAfterTheDrop)
{
    Harness h;
    auto &a = h.addClient();
    map(h, a, 0);
    start(h, a);
    h.sync(a);
    ASSERT_EQ(1u, a.pointerEnters);
    EXPECT_EQ(1u, a.pointerLeaves);
    const size_t buttons = a.pointerButtons;

    h.seat.onPointerMotion({}, {11, 11});
    h.sync(a);
    EXPECT_EQ(1u, a.pointerEnters);
    EXPECT_EQ(1u, a.pointerLeaves);
    h.seat.onPointerButton({}, {11, 11}, BTN_LEFT, false);
    h.sync(a);
    EXPECT_FALSE(h.seat.drag()->active());
    EXPECT_EQ(2u, a.pointerEnters);
    EXPECT_EQ(buttons, a.pointerButtons);

    h.seat.onPointerMotion({}, {12, 12});
    h.seat.onPointerButton({}, {12, 12}, BTN_LEFT, true);
    h.seat.onPointerButton({}, {12, 12}, BTN_LEFT, false);
    h.sync(a);
    EXPECT_EQ(2u, a.pointerEnters);
    EXPECT_EQ(1u, a.pointerLeaves);
    EXPECT_EQ(buttons + 2, a.pointerButtons);
}
