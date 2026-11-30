#pragma once

#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pcwl {

// A tray icon of a container's app (pc_tray_item_v1). Everything comes from inside a container:
// the limits below keep a misbehaving app from flooding the compositor or Android's status bar.
namespace tray_limits {
constexpr size_t kTextBytes = 256;
constexpr size_t kLabelBytes = 128;
constexpr int kMenuEntries = 200;
constexpr int kMenuDepth = 4;
constexpr uint32_t kIconBytes = 512 * 1024;
constexpr uint32_t kIconPixels = 256;  // per side, for argb32
constexpr size_t kItemsPerClient = 32;
}  // namespace tray_limits

using TrayItemId = uint32_t;

enum class TrayStatus : uint32_t { Passive = 0, Active = 1, NeedsAttention = 2 };
enum class TrayIconFormat : uint32_t { None = 0, Png = 1, Svg = 2, Argb32 = 3 };

constexpr uint32_t kTrayMenuDisabled = 1;
constexpr uint32_t kTrayMenuSeparator = 2;
constexpr uint32_t kTrayMenuCheckbox = 4;
constexpr uint32_t kTrayMenuRadio = 8;
constexpr uint32_t kTrayMenuChecked = 16;
constexpr uint32_t kTrayMenuKnownFlags =
    kTrayMenuDisabled | kTrayMenuSeparator | kTrayMenuCheckbox | kTrayMenuRadio | kTrayMenuChecked;

struct TrayMenuEntry {
    int32_t id = 0;
    int32_t parent = 0;  // 0: the top level
    uint32_t flags = 0;
    std::string label;
};

struct TrayIcon {
    TrayIconFormat format = TrayIconFormat::None;
    uint32_t width = 0;  // argb32 only
    uint32_t height = 0;
    std::vector<uint8_t> bytes;
};

struct TrayItemState {
    std::string title;
    std::string tooltip;
    TrayStatus status = TrayStatus::Active;
    TrayIcon icon;
    bool isMenu = false;
    std::vector<TrayMenuEntry> menu;  // parents before children
};

// At most maxBytes, cut at a character boundary; control characters become spaces.
std::string clampTrayText(std::string_view text, size_t maxBytes);

TrayStatus toTrayStatus(uint32_t value);

bool isTrayIconAcceptable(TrayIconFormat format, uint32_t size, uint32_t width, uint32_t height);

// A menu built entry by entry: refuses what would break the tree or pass the limits.
class TrayMenuBuilder {
public:
    bool add(TrayMenuEntry entry);
    void clear();
    const std::vector<TrayMenuEntry>& entries() const { return entries_; }

private:
    int depthOf(int32_t id) const;

    std::vector<TrayMenuEntry> entries_;
    std::set<int32_t> ids_;
};

}  // namespace pcwl
