// The cast socket (packages/apps/PcWayland/BRIDGE.md, "The cast socket"): a SOCK_SEQPACKET socketpair Android
// made for one screen cast; pc-portal hands this end to pc-screencast. Each message is one Message, little
// endian; a buffer message carries its planes' dmabufs as SCM_RIGHTS. Android's side is native/android/
// screencast.cc: change both together.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pccast {

constexpr uint32_t kMessageBuffer = 1;   // Android: a buffer of its pool, once, before its first frame
constexpr uint32_t kMessageFrame = 2;    // Android: the slot holds a new frame, its GPU work done
constexpr uint32_t kMessageRelease = 3;  // pc-screencast: done with the slot, Android may draw in it again
constexpr uint32_t kMessageClear = 4;    // Android: every slot is gone (the size changed); new ones follow
constexpr uint32_t kMaxPlanes = 4;

struct Message {
    uint32_t type;
    uint32_t slot;  // never reused within a cast
    uint32_t width;
    uint32_t height;
    uint32_t format;  // DRM fourcc
    uint32_t planes;  // the fds of a buffer message, one per plane
    uint64_t modifier;
    uint32_t strides[kMaxPlanes];
    uint32_t offsets[kMaxPlanes];
    uint64_t sequence;  // frame: counts the frames sent
    uint64_t timeNs;    // frame: CLOCK_MONOTONIC of the frame
};
static_assert(sizeof(Message) == 80, "the cast socket's message is 80 bytes on both sides");

// One message and its fds (close-on-exec); 0 at the end of the cast, -1 with errno (EAGAIN: nothing yet).
// A message of another size is dropped with its fds, and the next one is read.
int receiveMessage(int socket, Message& message, std::vector<int>& fds);
bool sendRelease(int socket, uint32_t slot);

}  // namespace pccast
