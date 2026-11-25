// A list of resources linked through their own wl_resource link, so a resource the client destroys
// (or loses with its connection) leaves the list by itself. Used for frame callbacks and
// presentation feedbacks; each such resource gets unlinkOnDestroy as its destructor.
#pragma once

#include <wayland-server-core.h>

namespace pcwl {

class ResourceList {
public:
    ResourceList() { wl_list_init(&list_); }
    ~ResourceList() { release(); }
    ResourceList(const ResourceList&) = delete;
    ResourceList& operator=(const ResourceList&) = delete;

    static void unlinkOnDestroy(wl_resource* resource) {
        wl_list_remove(wl_resource_get_link(resource));
    }

    void add(wl_resource* resource) { wl_list_insert(list_.prev, wl_resource_get_link(resource)); }

    void takeAll(ResourceList& other) {
        wl_list_insert_list(list_.prev, &other.list_);
        wl_list_init(&other.list_);
    }

    bool isEmpty() const { return wl_list_empty(&list_); }

    // Calls `use` with each resource, then destroys it (frame callbacks and feedbacks are one-shot).
    template <typename F>
    void consume(F use) {
        while (!wl_list_empty(&list_)) {
            wl_resource* resource = wl_resource_from_link(list_.next);
            use(resource);
            wl_resource_destroy(resource);
        }
    }

private:
    // Leaves the resources alive but unlinked: their destructor then removes nothing.
    void release() {
        while (!wl_list_empty(&list_)) {
            wl_list* link = list_.next;
            wl_list_remove(link);
            wl_list_init(link);
        }
    }

    wl_list list_;
};

}  // namespace pcwl
