#include "wl/dmabuf.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstring>
#include <map>
#include <optional>

#include "core/dmabuf_check.h"
#include "linux-dmabuf-v1-server-protocol.h"
#include "wl/buffer.h"
#include "wl/server.h"

namespace pcwl {
namespace {

constexpr uint32_t kDmabufVersion = 4;
constexpr int kMaxPlanes = 4;

struct Params {
    std::optional<DmabufPlane> planes[kMaxPlanes];
    uint64_t modifier = kModInvalid;
    bool isUsed = false;

    ~Params() {
        for (auto& plane : planes) {
            if (plane) close(plane->fd);
        }
    }
};

Params* paramsOf(wl_resource* r) { return static_cast<Params*>(wl_resource_get_user_data(r)); }

void destroyRequest(wl_client*, wl_resource* r) { wl_resource_destroy(r); }

void paramsAdd(wl_client*, wl_resource* r, int32_t fd, uint32_t index, uint32_t offset, uint32_t stride,
               uint32_t modifierHi, uint32_t modifierLo) {
    Params* p = paramsOf(r);
    auto fail = [&](uint32_t code, const char* message) {
        close(fd);
        wl_resource_post_error(r, code, "%s", message);
    };
    if (p->isUsed) return fail(ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "params already used");
    if (index >= kMaxPlanes) return fail(ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX, "plane index too big");
    if (p->planes[index]) return fail(ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET, "plane already set");
    p->planes[index] = DmabufPlane{fd, offset, stride, 0};
    p->modifier = uint64_t(modifierHi) << 32 | modifierLo;
}

// Takes the planes out of the params (the Buffer owns the fds from now on).
std::optional<DmabufBuffer> takeBuffer(Params* p, int32_t width, int32_t height, uint32_t format) {
    DmabufBuffer buffer{width, height, format, p->modifier, {}};
    for (auto& plane : p->planes) {
        if (!plane) break;
        off_t size = lseek(plane->fd, 0, SEEK_END);
        plane->size = size > 0 ? uint64_t(size) : 0;
        struct stat st {};
        plane->inode = fstat(plane->fd, &st) == 0 ? uint64_t(st.st_ino) : 0;
        buffer.planes.push_back(*plane);
    }
    size_t count = buffer.planes.size();
    for (size_t i = count; i < kMaxPlanes; i++) {
        if (p->planes[i]) return std::nullopt;  // a hole between planes
    }
    for (auto& plane : p->planes) plane.reset();
    return buffer;
}

const std::map<DmabufProblem, uint32_t> kErrors = {
    {DmabufProblem::BadSize, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_DIMENSIONS},
    {DmabufProblem::BadFormat, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_FORMAT},
    {DmabufProblem::BadPlanes, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE},
    {DmabufProblem::OutOfBounds, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_OUT_OF_BOUNDS},
};

// Creates the wl_buffer, or reports why not: an error for malformed requests, `failed` otherwise.
void createBuffer(wl_client* client, wl_resource* r, uint32_t id, int32_t width, int32_t height,
                  uint32_t format, bool isImmediate) {
    Params* p = paramsOf(r);
    if (p->isUsed) {
        wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "params already used");
        return;
    }
    p->isUsed = true;
    std::optional<DmabufBuffer> buffer = takeBuffer(p, width, height, format);
    DmabufProblem problem = buffer ? checkDmabuf(*buffer) : DmabufProblem::BadPlanes;
    if (problem != DmabufProblem::None) {
        if (buffer) {
            for (const DmabufPlane& plane : buffer->planes) close(plane.fd);
        }
        auto error = kErrors.find(problem);
        if (error != kErrors.end()) {
            wl_resource_post_error(r, error->second, "the dmabuf cannot be used");
        } else if (isImmediate) {
            wl_resource_post_error(r, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER,
                                   "the dmabuf cannot be used");
        } else {
            zwp_linux_buffer_params_v1_send_failed(r);
        }
        return;
    }
    Buffer* created = Buffer::createDmabuf(client, id, std::move(*buffer));
    if (!created) {
        wl_client_post_no_memory(client);
        return;
    }
    if (!isImmediate) zwp_linux_buffer_params_v1_send_created(r, created->resource());
}

void paramsCreate(wl_client* client, wl_resource* r, int32_t width, int32_t height, uint32_t format,
                  uint32_t) {
    createBuffer(client, r, 0, width, height, format, false);
}

void paramsCreateImmed(wl_client* client, wl_resource* r, uint32_t id, int32_t width, int32_t height,
                       uint32_t format, uint32_t) {
    createBuffer(client, r, id, width, height, format, true);
}

const struct zwp_linux_buffer_params_v1_interface kParamsImpl = {destroyRequest, paramsAdd, paramsCreate,
                                                                 paramsCreateImmed};

const struct zwp_linux_dmabuf_feedback_v1_interface kFeedbackImpl = {destroyRequest};

Dmabuf& dmabufOf(wl_resource* r) { return *static_cast<Dmabuf*>(wl_resource_get_user_data(r)); }

void dmabufCreateParams(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource =
        wl_resource_create(client, &zwp_linux_buffer_params_v1_interface, wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kParamsImpl, new Params(),
                                   [](wl_resource* res) { delete paramsOf(res); });
}

void dmabufGetFeedback(wl_client* client, wl_resource* r, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &zwp_linux_dmabuf_feedback_v1_interface,
                                               wl_resource_get_version(r), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(resource, &kFeedbackImpl, nullptr, nullptr);
    dmabufOf(r).sendFeedback(resource);
}

void dmabufGetSurfaceFeedback(wl_client* client, wl_resource* r, uint32_t id, wl_resource*) {
    dmabufGetFeedback(client, r, id);
}

const struct zwp_linux_dmabuf_v1_interface kDmabufImpl = {destroyRequest, dmabufCreateParams,
                                                          dmabufGetFeedback, dmabufGetSurfaceFeedback};

void bindDmabuf(wl_client* client, void* data, uint32_t version, uint32_t id) {
    wl_resource* resource = wl_resource_create(client, &zwp_linux_dmabuf_v1_interface, int(version), id);
    if (!resource) {
        wl_client_post_no_memory(client);
        return;
    }
    auto* dmabuf = static_cast<Dmabuf*>(data);
    wl_resource_set_implementation(resource, &kDmabufImpl, dmabuf, nullptr);
    if (version >= ZWP_LINUX_DMABUF_V1_GET_DEFAULT_FEEDBACK_SINCE_VERSION) return;
    for (const FormatModifier& fm : dmabuf->formats()) {
        if (version >= ZWP_LINUX_DMABUF_V1_MODIFIER_SINCE_VERSION) {
            zwp_linux_dmabuf_v1_send_modifier(resource, fm.format, uint32_t(fm.modifier >> 32),
                                              uint32_t(fm.modifier));
        } else if (fm.modifier == kModLinear) {
            zwp_linux_dmabuf_v1_send_format(resource, fm.format);
        }
    }
}

int createTable(const std::vector<uint8_t>& table) {
    int fd = memfd_create("pc-wayland-dmabuf-formats", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) return -1;
    if (write(fd, table.data(), table.size()) != ssize_t(table.size())) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    return fd;
}

}  // namespace

Dmabuf::Dmabuf(Server& server) : server_(server) {
    formats_ = importableFormats(server.config().eglFormats);
    std::vector<uint8_t> table = buildFormatTable(formats_);
    tableFd_ = createTable(table);
    tableSize_ = table.size();
    wl_global_create(server.display(), &zwp_linux_dmabuf_v1_interface, kDmabufVersion, this, bindDmabuf);
}

Dmabuf::~Dmabuf() {
    if (tableFd_ >= 0) close(tableFd_);
}

void Dmabuf::sendFeedback(wl_resource* feedback) const {
    dev_t device = server_.config().renderDevice;
    wl_array deviceArray;
    wl_array_init(&deviceArray);
    std::memcpy(wl_array_add(&deviceArray, sizeof device), &device, sizeof device);
    wl_array indices;
    wl_array_init(&indices);
    for (size_t i = 0; i < formats_.size(); i++) {
        *static_cast<uint16_t*>(wl_array_add(&indices, sizeof(uint16_t))) = uint16_t(i);
    }
    zwp_linux_dmabuf_feedback_v1_send_format_table(feedback, tableFd_, uint32_t(tableSize_));
    zwp_linux_dmabuf_feedback_v1_send_main_device(feedback, &deviceArray);
    zwp_linux_dmabuf_feedback_v1_send_tranche_target_device(feedback, &deviceArray);
    zwp_linux_dmabuf_feedback_v1_send_tranche_formats(feedback, &indices);
    zwp_linux_dmabuf_feedback_v1_send_tranche_flags(feedback, 0);
    zwp_linux_dmabuf_feedback_v1_send_tranche_done(feedback);
    zwp_linux_dmabuf_feedback_v1_send_done(feedback);
    wl_array_release(&indices);
    wl_array_release(&deviceArray);
}

}  // namespace pcwl
