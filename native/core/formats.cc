#include "core/formats.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <set>

namespace pcwl {
namespace {

constexpr uint64_t kVendorIntel = 0x01;
constexpr uint64_t kVendorAmd = 0x02;
constexpr uint64_t kAmdDccBit = 1ull << 13;

// Intel modifiers with a separate CCS (compression) plane: Y/Yf CCS, Gen12, DG2 and MTL variants.
const std::set<uint64_t> kIntelAuxPlaneCodes = {4, 5, 6, 7, 8, 10, 11, 12, 13, 14, 15};

const std::map<uint64_t, std::function<bool(uint64_t)>> kAuxPlaneRules = {
    {kVendorAmd, [](uint64_t m) { return (m & kAmdDccBit) != 0; }},
    {kVendorIntel,
     [](uint64_t m) { return kIntelAuxPlaneCodes.count(m & 0x00ffffffffffffffull) != 0; }},
};

// Wide-screen HD (1280x544) is HD as well.
bool isHd(int32_t width, int32_t height) { return width >= 1280 || height >= 720; }

}  // namespace

uint32_t drmFormatOfShm(uint32_t shmFormat) {
    static const std::map<uint32_t, uint32_t> kShmCodes = {{0, kDrmArgb8888}, {1, kDrmXrgb8888}};
    auto found = kShmCodes.find(shmFormat);
    return found == kShmCodes.end() ? shmFormat : found->second;
}

const std::vector<FormatInfo>& knownFormats() {
    static const std::vector<FormatInfo> kFormats = {
        {kDrmArgb8888, kHalBgra8888, false, 4, kDrmArgb8888},
        {kDrmXrgb8888, kHalBgra8888, true, 4, kDrmArgb8888},
        {kDrmAbgr8888, kHalRgba8888, false, 4, kDrmAbgr8888},
        {kDrmXbgr8888, kHalRgbx8888, true, 4, kDrmXbgr8888},
        {kDrmRgb565, kHalRgb565, true, 2, kDrmRgb565},
        {kDrmAbgr2101010, kHalRgba1010102, false, 4, kDrmAbgr2101010},
        {kDrmXbgr2101010, kHalRgba1010102, true, 4, kDrmAbgr2101010},
        {kDrmAbgr16161616f, kHalRgbaFp16, false, 8, kDrmAbgr16161616f},
        {kDrmNv12, kHalYcbcr420, true, 1, kDrmNv12, true},
        {kDrmP010, kHalYcbcrP010, true, 2, kDrmP010, true},
    };
    return kFormats;
}

std::optional<FormatInfo> findFormat(uint32_t drmFormat) {
    const auto& formats = knownFormats();
    auto found = std::find_if(formats.begin(), formats.end(),
                              [drmFormat](const FormatInfo& f) { return f.drmFormat == drmFormat; });
    if (found == formats.end()) return std::nullopt;
    return *found;
}

uint32_t planeCountOf(const FormatInfo& info) { return info.isYuv ? 2 : 1; }

int32_t dataSpaceOf(uint32_t drmFormat, int32_t width, int32_t height) {
    static const std::map<uint32_t, std::function<int32_t(int32_t, int32_t)>> kYuvSpaces = {
        {kDrmNv12, [](int32_t w, int32_t h) { return isHd(w, h) ? kDataSpaceBt709 : kDataSpaceBt601; }},
        {kDrmP010, [](int32_t, int32_t) { return kDataSpaceBt2020; }},
    };
    auto found = kYuvSpaces.find(drmFormat);
    if (found == kYuvSpaces.end()) return kDataSpaceUnknown;
    return found->second(width, height);
}

bool isSinglePlaneModifier(uint64_t modifier) {
    auto rule = kAuxPlaneRules.find(modifier >> 56);
    if (rule == kAuxPlaneRules.end()) return true;
    return !rule->second(modifier);
}

bool contains(const std::vector<FormatModifier>& list, FormatModifier wanted) {
    return std::find(list.begin(), list.end(), wanted) != list.end();
}

std::vector<FormatModifier> importableFormats(const std::vector<FormatModifier>& egl) {
    std::vector<FormatModifier> out;
    auto add = [&out](FormatModifier fm) {
        if (!contains(out, fm)) out.push_back(fm);
    };
    for (const FormatInfo& info : knownFormats()) {
        if (!info.isYuv) add({info.drmFormat, kModLinear});
    }
    for (const FormatModifier& fm : egl) {
        if (!findFormat(fm.format) || !isSinglePlaneModifier(fm.modifier)) continue;
        add(fm);
    }
    return out;
}

std::vector<uint8_t> buildFormatTable(const std::vector<FormatModifier>& list) {
    std::vector<uint8_t> table(list.size() * 16, 0);
    for (size_t i = 0; i < list.size(); i++) {
        std::memcpy(table.data() + i * 16, &list[i].format, 4);
        std::memcpy(table.data() + i * 16 + 8, &list[i].modifier, 8);
    }
    return table;
}

}  // namespace pcwl
