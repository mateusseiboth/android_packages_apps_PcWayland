#include <sys/mman.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <cstring>

#include "core/formats.h"
#include "tests/check.hh"
#include "tests/harness.hh"
#include "wl/buffer.h"

using namespace test;

namespace {

pcwl::ServerConfig gpuConfig() {
    pcwl::ServerConfig c;
    c.renderDevice = makedev(226, 128);
    c.eglFormats = {{pcwl::kDrmArgb8888, (uint64_t(0x02) << 56) | 0x5}};
    return c;
}

const zwp_linux_dmabuf_feedback_v1_listener kFeedback = {
    [](void*, zwp_linux_dmabuf_feedback_v1*) {},
    [](void* d, zwp_linux_dmabuf_feedback_v1*, int32_t fd, uint32_t size) {
        auto* e = static_cast<Events*>(d);
        e->tableSize = size;
        void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        for (uint32_t i = 0; i < size / 16; i++) {
            uint32_t format;
            uint64_t modifier;
            std::memcpy(&format, static_cast<char*>(map) + i * 16, 4);
            std::memcpy(&modifier, static_cast<char*>(map) + i * 16 + 8, 8);
            e->formats.push_back(uint64_t(format) << 32 ^ (modifier & 0xffffffff) ^ (modifier >> 56));
        }
        munmap(map, size);
        close(fd);
    },
    [](void* d, zwp_linux_dmabuf_feedback_v1*, wl_array* device) {
        std::memcpy(&static_cast<Events*>(d)->mainDevice, device->data, sizeof(dev_t));
    },
    [](void*, zwp_linux_dmabuf_feedback_v1*) {},
    [](void*, zwp_linux_dmabuf_feedback_v1*, wl_array*) {},
    [](void*, zwp_linux_dmabuf_feedback_v1*, wl_array*) {},
    [](void*, zwp_linux_dmabuf_feedback_v1*, uint32_t) {},
};

// A memfd stands in for a dmabuf: the compositor only checks sizes and passes the fd on.
int fakeDmabuf(size_t size) {
    int fd = memfd_create("fake-dmabuf", MFD_CLOEXEC);
    if (ftruncate(fd, off_t(size)) != 0) return -1;
    return fd;
}

zwp_linux_buffer_params_v1* paramsFor(TestClient& client, size_t size, uint32_t stride, uint64_t modifier) {
    zwp_linux_buffer_params_v1* params = zwp_linux_dmabuf_v1_create_params(client.dmabuf);
    int fd = fakeDmabuf(size);
    zwp_linux_buffer_params_v1_add(params, fd, 0, 0, stride, uint32_t(modifier >> 32), uint32_t(modifier));
    close(fd);
    return params;
}

}  // namespace

static void feedbackNamesTheRenderNodeAndTheTable() {
    FakeScene scene;
    pcwl::Server server(scene, gpuConfig());
    TestClient client(server);
    zwp_linux_dmabuf_feedback_v1* feedback = zwp_linux_dmabuf_v1_get_default_feedback(client.dmabuf);
    zwp_linux_dmabuf_feedback_v1_add_listener(feedback, &kFeedback, &client.events);
    client.roundtrip();
    CHECK_EQ(client.events.mainDevice, makedev(226, 128));
    size_t expected = pcwl::knownFormats().size() + 1;  // LINEAR for each, plus the AMD tiled one
    CHECK_EQ(client.events.tableSize, uint32_t(expected * 16));
}

static void aWellFormedDmabufBecomesABuffer() {
    FakeScene scene;
    pcwl::Server server(scene, gpuConfig());
    TestClient client(server);
    zwp_linux_buffer_params_v1* params = paramsFor(client, 64 * 4 * 32, 256, pcwl::kModLinear);
    wl_buffer* buffer = zwp_linux_buffer_params_v1_create_immed(params, 64, 32, pcwl::kDrmXrgb8888, 0);
    client.roundtrip();
    CHECK(buffer != nullptr);
    CHECK(!client.hasError());
}

static void aTooSmallDmabufIsAnError() {
    FakeScene scene;
    pcwl::Server server(scene, gpuConfig());
    TestClient client(server);
    zwp_linux_buffer_params_v1* params = paramsFor(client, 100, 256, pcwl::kModLinear);
    zwp_linux_buffer_params_v1_create_immed(params, 64, 32, pcwl::kDrmXrgb8888, 0);
    client.roundtrip();
    CHECK(client.hasError());
    CHECK_EQ(client.errorCode(), uint32_t(ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_OUT_OF_BOUNDS));
}

static void aCompressedModifierFailsWithoutKillingTheClient() {
    FakeScene scene;
    pcwl::Server server(scene, gpuConfig());
    TestClient client(server);
    uint64_t dcc = (uint64_t(0x02) << 56) | (uint64_t(1) << 13);
    zwp_linux_buffer_params_v1* params = paramsFor(client, 64 * 4 * 32, 256, dcc);
    static const zwp_linux_buffer_params_v1_listener kParams = {
        [](void* d, zwp_linux_buffer_params_v1*, wl_buffer* b) { static_cast<Events*>(d)->paramsCreated = b; },
        [](void* d, zwp_linux_buffer_params_v1*) { static_cast<Events*>(d)->paramsFailed = true; }};
    zwp_linux_buffer_params_v1_add_listener(params, &kParams, &client.events);
    zwp_linux_buffer_params_v1_create(params, 64, 32, pcwl::kDrmXrgb8888, 0);
    client.roundtrip();
    CHECK(client.events.paramsFailed);
    CHECK(!client.hasError());
}

static void aDmabufStaysLockedUntilSurfaceFlingerLetsGo() {
    FakeScene scene;
    pcwl::Server server(scene, gpuConfig());
    TestClient client(server);
    ClientWindow* w = client.createToplevel();
    zwp_linux_buffer_params_v1* params = paramsFor(client, 64 * 4 * 32, 256, pcwl::kModLinear);
    wl_buffer* first = zwp_linux_buffer_params_v1_create_immed(params, 64, 32, pcwl::kDrmXrgb8888, 0);
    static const wl_buffer_listener kRelease = {[](void* d, wl_buffer*) { static_cast<Events*>(d)->released++; }};
    wl_buffer_add_listener(first, &kRelease, &client.events);
    w->ackLast();
    wl_surface_attach(w->surface, first, 0, 0);
    wl_surface_commit(w->surface);
    client.roundtrip();
    server.attachWindow(lastWindow(scene), 64, 32);
    client.roundtrip();
    const pcwl::NodeState& node = scene.frames.back().nodes[0];
    CHECK(node.buffer->kind() == pcwl::Buffer::Kind::Dmabuf);
    CHECK_EQ(node.buffer->dmabuf().planes.size(), size_t(1));
    CHECK_EQ(node.buffer->dmabuf().planes[0].stride, 256u);
    wl_surface_attach(w->surface, client.createShmBuffer(64, 32), 0, 0);
    wl_surface_commit(w->surface);
    client.roundtrip();
    CHECK_EQ(client.events.released, 1);  // the shm buffer, copied at once
    scene.unlockAll();
    client.roundtrip();
    CHECK_EQ(client.events.released, 2);
}

int main() {
    RUN(feedbackNamesTheRenderNodeAndTheTable);
    RUN(aWellFormedDmabufBecomesABuffer);
    RUN(aTooSmallDmabufIsAnError);
    RUN(aCompressedModifierFailsWithoutKillingTheClient);
    RUN(aDmabufStaysLockedUntilSurfaceFlingerLetsGo);
    return CHECK_DONE();
}
